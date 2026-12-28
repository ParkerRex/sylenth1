#include "Control.h"
#include "ControlFiles.h"
#include "../dsp/SynthEngine.h"
#include "../plugin/ParameterRegistry.h"
#include "../presets/PresetManager.h"
#include "../presets/PresetValidator.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>

namespace synth::control
{
volatile std::sig_atomic_t interrupted = 0;

namespace
{
using Json = nlohmann::json;
using State = juce::AudioProcessorValueTreeState;
constexpr int maxFrames = 2880000;
constexpr int maxEvents = 4096;

Json failure(const std::string& code, const std::string& message, const std::string& field = {})
{
    return { { "version", 1 }, { "ok", false },
             { "error", { { "code", code }, { "message", message }, { "field", field } } } };
}

Json success(const Json& result)
{
    return { { "version", 1 }, { "ok", true }, { "result", result } };
}

Json parse(const std::string& line)
{
    // Object parsers often silently keep the last duplicate, including an
    // overwrite flag. Reject ambiguous keys and NUL before JUCE conversion.
    // Bound nesting before constructing the JSON tree.
    int nesting = 0;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i)
    {
        if (quoted && line[i] == '\\')
            ++i;
        else if (line[i] == '"')
            quoted = !quoted;
        else if (!quoted && (line[i] == '[' || line[i] == '{') && ++nesting > 24)
            return nullptr;
        else if (!quoted && (line[i] == ']' || line[i] == '}'))
            --nesting;
    }
    std::vector<std::set<std::string>> keys;
    bool valid = line.find('\0') == std::string::npos;
    auto result = Json::parse(line, [&](int, Json::parse_event_t event, Json& value) {
        using Event = Json::parse_event_t;
        if (event == Event::object_start)
            keys.emplace_back();
        if (event == Event::key && !keys.back().insert(value.get<std::string>()).second)
            valid = false;
        if (event == Event::object_end)
            keys.pop_back();
        if (value.is_string() && value.get_ref<const std::string&>().find('\0') != std::string::npos)
            valid = false;
        return true;
    }, false);
    return valid && !result.is_discarded() ? result : Json(nullptr);
}

Json integer(int low, int high)
{
    return { { "type", "integer" }, { "minimum", low }, { "maximum", high } };
}

Json shape(const Json& fields, const std::vector<std::string>& required)
{
    return { { "type", "object" }, { "additionalProperties", false },
             { "properties", fields }, { "required", required } };
}

Json record(const Json& fields)
{
    std::vector<std::string> required;
    for (const auto& item : fields.items())
        required.push_back(item.key());
    return shape(fields, required);
}

Json arrayOf(const Json& items)
{
    return { { "type", "array" }, { "items", items } };
}

const Json& eventTypes()
{
    static const auto types = [] {
        Json result = Json::array();
        auto add = [&](const char* type, Json fields = Json::object()) {
            fields["type"] = { { "const", type }, { "type", "string" } };
            fields["sample"] = integer(0, maxFrames - 1);
            result.push_back(record(fields));
        };
        add("note_on", { { "note", integer(0, 127) }, { "velocity", integer(1, 127) } });
        add("note_off", { { "note", integer(0, 127) } });
        add("sustain", { { "down", { { "type", "boolean" } } } });
        add("pitch", { { "value", { { "type", "number" }, { "minimum", -1 }, { "maximum", 1 } } } });
        add("modulation", { { "value", { { "type", "number" }, { "minimum", 0 }, { "maximum", 1 } } } });
        add("all_notes_off");
        add("panic");
        return result;
    }();
    return types;
}

Json capturedPresetSchema(const Json& values)
{
    const Json text = { { "type", "string" } };
    const Json number = { { "type", "number" } };
    const auto slot = record({ { "slot_id", { { "type", "integer" } } }, { "enabled", { { "type", "boolean" } } },
                               { "source", text }, { "scaler", text }, { "depth_domain", text },
                               { "depths", { { "type", "object" }, { "additionalProperties", number } } } });
    const auto assignment = record({ { "target_id", text }, { "curve", text }, { "min", number }, { "max", number } });
    const auto macro = record({ { "id", text }, { "display_name", text }, { "value", number },
                                { "assignments", arrayOf(assignment) } });
    const auto browser = record({ { "bank", text }, { "category", text }, { "source", text } });
    const auto payload = record({
        { "schema_version", integer(2, 2) }, { "plugin_min_version", text }, { "id", text },
        { "display_name", text }, { "author", text }, { "description", text }, { "tags", arrayOf(text) },
        { "parameters", values }, { "mod_slots", arrayOf(slot) }, { "macros", arrayOf(macro) },
        { "metadata", record({ { "program", text }, { "browser", browser } }) }
    });
    return record({
        { "fileType", { { "const", "SynthiaPreset" } } }, { "version", integer(1, 1) },
        { "presetName", text }, { "presetAuthor", text }, { "presetDescription", text },
        { "product", { { "const", "Synthia" } } }, { "productVersion", text }, { "vendor", text },
        { "url", text }, { "bank", text }, { "category", text }, { "tags", arrayOf(text) },
        { "preview", record({ { "type", text }, { "fixture", text }, { "render_mode", text } }) },
        { "preset", payload }
    });
}

const Json& operations()
{
    static const auto list = [] {
        Json result = Json::array();
        const Json text = { { "type", "string" } };
        const Json flag = { { "type", "boolean" } };
        const Json number = { { "type", "number" } };
        const Json object = { { "type", "object" } };
        const Json physicalValue = { { "type", { "number", "boolean", "string" } } };
        const Json values = { { "type", "object" }, { "minProperties", 1 }, { "additionalProperties", physicalValue } };
        const auto named = record({ { "name", text } });
        const auto error = record({ { "code", text }, { "message", text }, { "field", text } });
        const auto failed = record({ { "version", integer(1, 1) }, { "ok", { { "const", false } } }, { "error", error } });
        auto add = [&](const char* name, const char* description, const Json& output,
                       Json fields = Json::object(), std::vector<std::string> required = {}) {
            fields["version"] = integer(1, 1);
            required.push_back("version");
            const auto ok = record({ { "version", integer(1, 1) }, { "ok", { { "const", true } } }, { "result", output } });
            result.push_back({ { "name", name }, { "description", description },
                               { "inputSchema", shape(fields, required) },
                               { "outputSchema", { { "type", "object" }, { "oneOf", { ok, failed } } } } });
        };

        const auto tool = record({ { "name", text }, { "description", text },
                                   { "inputSchema", object }, { "outputSchema", object } });
        add("capabilities", "Discover Synthia control v1 operations and session limits.",
            record({ { "product", text }, { "product_version", text }, { "preset_schema", integer(2, 2) },
                     { "max_bytes", integer(maxBytes, maxBytes) }, { "max_frames", integer(maxFrames, maxFrames) },
                     { "files", flag }, { "overwrite", flag }, { "tools", arrayOf(tool) } }));

        std::set<std::string> groups;
        for (const auto& spec : getParameterSpecs())
            groups.insert(spec.group);
        const Json group = { { "type", "string" }, { "enum", groups } };
        const auto parameter = record({
            { "id", text }, { "name", text }, { "group", group }, { "type", { { "enum", { "float", "bool", "choice" } } } },
            { "unit", text }, { "minimum", number }, { "maximum", number }, { "interval", number },
            { "choices", arrayOf(text) }, { "default", physicalValue }, { "automatable", flag },
            { "preset", flag }, { "value", physicalValue }
        });
        add("describe_parameters", "List registry IDs, physical domains and current values, optionally by exact group.",
            arrayOf(parameter), { { "group", group } });
        add("init", "Restore registry defaults.", named);
        add("randomize", "Prepare a randomized patch from an explicit seed.", named,
            { { "seed", integer(0, 2147483647) } }, { "seed" });
        auto single = values;
        single["maxProperties"] = 1;
        add("read", "Read one parameter by ID.", single, { { "id", text } }, { "id" });
        add("apply_batch", "Atomically set one or more IDs to physical numbers, switches or exact choice strings.",
            values, { { "values", values } }, { "values" });
        add("validate_preset", "Validate a local owned preset without applying it.", named, { { "path", text } }, { "path" });
        add("load_preset", "Load a local owned preset over Init.", named, { { "path", text } }, { "path" });
        add("capture_preset", "Return the current owned preset document.", capturedPresetSchema(values));
        add("restore_preset", "Restore a captured SynthiaPreset document over Init without file access.",
            named, { { "document", object } }, { "document" });
        add("save_preset", "Save the current owned preset to a .SynthiaPreset file.", record({ { "path", text } }),
            { { "path", text }, { "overwrite", flag } }, { "path" });

        const auto frames = integer(1, maxFrames);
        const auto rate = integer(22050, 96000);
        const auto block = integer(1, 8192);
        add("render", "Render ordered sample events to a stereo .wav file. The tail follows the requested frames.",
            record({ { "path", text }, { "frames", frames }, { "channels", integer(2, 2) }, { "sample_rate", rate },
                     { "block_size", block }, { "peak", number }, { "rms", number },
                     { "active_voices", { { "type", "integer" } } } }),
            { { "path", text }, { "overwrite", flag }, { "frames", frames }, { "tail", integer(0, maxFrames) },
              { "sample_rate", rate }, { "block_size", block },
              { "events", { { "type", "array" }, { "maxItems", maxEvents }, { "items", { { "oneOf", eventTypes() } } } } } },
            { "path", "frames", "events" });
        return result;
    }();
    return list;
}

// Validate the field primitives used in the operation and event tables.
// Domain checks on parameter IDs and event order follow separately.
Json checkFields(const Json& args, const Json& schema, const std::string& prefix = {})
{
    if (!args.is_object())
        return failure("invalid_request", "expected an object", prefix);
    for (const auto& key : schema.at("required"))
        if (!args.contains(key.get<std::string>()))
            return failure("missing_field", "required field", prefix + key.get<std::string>());

    const auto& properties = schema.at("properties");
    for (const auto& [key, value] : args.items())
    {
        if (!properties.contains(key))
            return failure("unknown_field", "unexpected field", prefix + key);
        const auto& rule = properties.at(key);
        const auto& type = rule.at("type");
        if ((type == "integer" && !value.is_number_integer()) || (type == "number" && !value.is_number())
            || (type == "boolean" && !value.is_boolean()) || (type == "string" && !value.is_string())
            || (type == "object" && !value.is_object()) || (type == "array" && !value.is_array()))
            return failure("type", "expected " + type.get<std::string>(), prefix + key);
        if ((rule.contains("minimum") && (value.get<double>() < rule.at("minimum").get<double>()
                                        || value.get<double>() > rule.at("maximum").get<double>()))
            || (rule.contains("maxItems") && value.size() > rule.at("maxItems").get<size_t>())
            || (rule.contains("minProperties") && value.empty()))
            return failure("range", "outside supported domain", prefix + key);
    }
    return nullptr;
}

Json physical(const ParameterSpec& spec, float value)
{
    if (spec.kind == ParameterKind::Bool)
        return value >= 0.5f;
    if (spec.kind == ParameterKind::Choice)
        return spec.choices.at(static_cast<size_t>(std::lround(value)));
    return value;
}

Json read(const State& state, const ParameterSpec& spec)
{
    return physical(spec, state.getRawParameterValue(spec.id)->load());
}

Json describe(const State& state, const Json& args)
{
    const auto group = args.find("group");
    Json entries = Json::array();
    for (const auto& spec : getParameterSpecs())
    {
        if (group != args.end() && spec.group != group->get_ref<const std::string&>())
            continue;
        entries.push_back({ { "id", spec.id }, { "name", spec.name }, { "group", spec.group },
                            { "type", toString(spec.kind) }, { "unit", spec.unit },
                            { "minimum", spec.minimum }, { "maximum", spec.maximum }, { "interval", spec.interval },
                            { "choices", spec.choices }, { "default", physical(spec, spec.defaultValue) },
                            { "automatable", spec.automatable }, { "preset", spec.presetSerialized },
                            { "value", read(state, spec) } });
    }
    if (group != args.end() && entries.empty())
        return failure("unknown_group", "unknown parameter group", "group");
    return success(entries);
}

Json applyBatch(State& state, const Json& values)
{
    struct Change
    {
        const ParameterSpec* spec;
        juce::RangedAudioParameter* parameter;
        float normalized;
    };

    std::vector<Change> changes;
    for (const auto& [id, value] : values.items())
    {
        const auto* spec = findParameterSpec(id);
        if (spec == nullptr)
            return failure("unknown_id", "unknown parameter ID", id);
        float number = 0;
        if (spec->kind == ParameterKind::Choice)
        {
            if (!value.is_string())
                return failure("type", "expected a choice string", id);
            const auto it = std::find(spec->choices.begin(), spec->choices.end(), value.get<std::string>());
            if (it == spec->choices.end())
                return failure("choice", "unknown choice", id);
            number = static_cast<float>(it - spec->choices.begin());
        }
        else if (spec->kind == ParameterKind::Bool)
        {
            if (!value.is_boolean())
                return failure("type", "expected boolean", id);
            number = value.get<bool>() ? 1.0f : 0.0f;
        }
        else
        {
            if (!value.is_number())
                return failure("type", "expected physical number", id);
            // Captured JSON decimals can straddle a float endpoint. Compare
            // at the registry's precision, just like native preset validation.
            const double input = value.get<double>();
            if (!std::isfinite(input) || std::abs(input) > std::numeric_limits<float>::max())
                return failure("range", "outside parameter range", id);
            number = static_cast<float>(input);
            if (number < spec->minimum || number > spec->maximum)
                return failure("range", "outside parameter range", id);
        }
        auto* parameter = state.getParameter(id);
        changes.push_back({ spec, parameter, parameter->convertTo0to1(number) });
    }

    Json applied = Json::object();
    for (const auto& change : changes)
    {
        change.parameter->setValueNotifyingHost(change.normalized);
        applied[change.spec->id] = read(state, *change.spec);
    }
    return success(applied);
}

struct Event
{
    enum Kind { on, off, sustain, pitch, modulation, allOff, panic };
    int sample;
    Kind kind;
    int note = 0;
    float value = 0;

    void apply(SynthEngine& engine) const noexcept
    {
        switch (kind)
        {
            case on: engine.noteOn(note, value); break;
            case off: engine.noteOff(note); break;
            case sustain: engine.setSustainPedal(value > 0); break;
            case pitch: engine.setPitchBend(value); break;
            case modulation: engine.setModWheel(value); break;
            case allOff: engine.allNotesOff(); break;
            case panic: engine.panic(); break;
        }
    }
};

Json timeline(const Json& input, int frames, std::vector<Event>& events)
{
    for (const auto& item : input)
    {
        const auto prefix = "events." + std::to_string(events.size()) + ".";
        const auto& types = eventTypes();
        const auto schema = std::find_if(types.begin(), types.end(), [&](const auto& rule) {
            return item.contains("type") && item.at("type") == rule.at("properties").at("type").at("const");
        });
        if (schema == types.end())
            return failure("event", "unknown event type", prefix + "type");
        if (auto error = checkFields(item, *schema, prefix); !error.is_null())
            return error;

        const auto sample = item.at("sample").get<int>();
        if (sample >= frames || (!events.empty() && sample < events.back().sample))
            return failure("event", "expected ordered offset within frames", prefix + "sample");

        const auto& type = item.at("type");
        if (type == "note_on")
            events.push_back({ sample, Event::on, item.at("note").get<int>(), item.at("velocity").get<float>() / 127.0f });
        else if (type == "note_off")
            events.push_back({ sample, Event::off, item.at("note").get<int>() });
        else if (type == "sustain")
            events.push_back({ sample, Event::sustain, 0, item.at("down").get<bool>() ? 1.0f : 0.0f });
        else if (type == "pitch" || type == "modulation")
            events.push_back({ sample, type == "pitch" ? Event::pitch : Event::modulation, 0, item.at("value").get<float>() });
        else
            events.push_back({ sample, type == "panic" ? Event::panic : Event::allOff });
    }
    return nullptr;
}

Json render(State& state, const Files& files, const Json& args)
{
    const int frames = args.at("frames").get<int>();
    const int total = frames + args.value("tail", 0);
    const int rate = args.value("sample_rate", 48000);
    const int block = args.value("block_size", 512);
    const auto path = args.at("path").get<std::string>();
    const auto overwrite = args.value("overwrite", false);
    if (total > maxFrames)
        return failure("range", "frames plus tail exceeds limit", "tail");
    if (!path.ends_with(".wav"))
        return failure("path", "expected .wav", "path");
    if (auto error = files.checkOutput(path, overwrite); !error.empty())
        return failure("io", error, path);

    std::vector<Event> events;
    if (auto error = timeline(args.at("events"), frames, events); !error.is_null())
        return error;

    SynthParameters snapshot;
    std::string message;
    if (!applyPreparedStateParameters(state.copyState(), snapshot, message))
        return failure("state", message);

    SynthEngine engine;
    engine.prepare(rate, block);
    engine.setParameters(snapshot);
    std::vector<float> left(static_cast<size_t>(total)), right(left.size());
    auto next = events.begin();
    double energy = 0;
    float peak = 0;
    for (int position = 0; position < total;)
    {
        if (interrupted)
            return failure("interrupted", "render interrupted");
        while (next != events.end() && next->sample == position)
            (next++)->apply(engine);
        const int end = std::min(position + block, next == events.end() ? total : next->sample);
        const auto stats = engine.process(left.data() + position, right.data() + position, end - position);
        if (stats.invalidSamples != 0)
            return failure("audio", "engine reported invalid samples");
        for (; position < end; ++position)
        {
            const auto i = static_cast<size_t>(position);
            peak = std::max({ peak, std::abs(left[i]), std::abs(right[i]) });
            energy += static_cast<double>(left[i]) * left[i] + static_cast<double>(right[i]) * right[i];
        }
    }

    if (!std::isfinite(energy))
        return failure("audio", "non-finite output");
    std::ostringstream wav;
    encodeWav16(wav, left, right, rate);
    const auto data = wav.str();
    if (!wav || data.size() != 44 + 4 * left.size())
        return failure("audio", "WAV encoding failed");
    if (auto error = files.publish(path, data, overwrite); !error.empty())
        return failure("io", error, path);
    return success({ { "path", path }, { "frames", total }, { "channels", 2 }, { "sample_rate", rate },
                     { "block_size", block }, { "peak", peak }, { "rms", std::sqrt(energy / (2.0 * total)) },
                     { "active_voices", engine.getActiveVoiceCount() } });
}

Json execute(State& state, const Files& files, const std::string& name, const Json& args)
{
    const auto& tools = operations();
    auto op = std::find_if(tools.begin(), tools.end(), [&](const auto& tool) { return tool.at("name") == name; });
    if (op == tools.end())
        return failure("operation", "unknown operation", name);
    if (auto error = checkFields(args, op->at("inputSchema")); !error.is_null())
        return error;

    if (name == "capabilities")
        return success({ { "product", "Synthia" }, { "product_version", SYNTHIA_PROJECT_VERSION },
                         { "preset_schema", 2 }, { "max_bytes", maxBytes }, { "max_frames", maxFrames },
                         { "files", files.enabled() }, { "overwrite", files.allowOverwrite }, { "tools", tools } });
    if (name == "describe_parameters")
        return describe(state, args);
    if (name == "read")
    {
        const auto id = args.at("id").get<std::string>();
        if (const auto* spec = findParameterSpec(id))
            return success({ { id, read(state, *spec) } });
        return failure("unknown_id", "unknown parameter ID", id);
    }
    if (name == "apply_batch")
        return applyBatch(state, args.at("values"));
    if (name == "render")
        return render(state, files, args);

    if (name == "save_preset" || name == "capture_preset")
    {
        PresetWriteMetadata info;
        info.displayName = state.state.getProperty("current_preset", "Init").toString().toStdString();
        info.description = "Saved from SynthiaRender";
        const auto document = capturePresetDocument(state, info);
        const auto validation = validatePresetDocument(document);
        if (!validation.passed())
            return failure("state", validation.errors.front());

        const auto data = juce::JSON::toString(document, true).toStdString();
        if (data.size() > maxBytes)
            return failure("limit", "captured preset exceeds byte limit");
        if (name == "capture_preset")
            return success(parse(data));
        const auto path = args.at("path").get<std::string>();
        if (!path.ends_with(".SynthiaPreset"))
            return failure("path", "expected .SynthiaPreset", "path");
        if (auto error = files.publish(path, data, args.value("overwrite", false)); !error.empty())
            return failure("io", error, path);
        return success({ { "path", path } });
    }

    PresetLoadResult prepared;
    if (name == "init")
        prepared = prepareInitPresetState(state);
    else if (name == "randomize")
        prepared = prepareRandomizedPresetState(state, args.at("seed").get<std::uint32_t>());
    else
    {
        std::string field = "document";
        Json doc;
        if (name == "restore_preset")
            doc = args.at("document");
        else
        {
            field = args.at("path").get<std::string>();
            std::string data;
            if (auto error = files.readPreset(field, data); !error.empty())
                return failure("io", error, field);
            doc = parse(data);
        }
        if (!doc.contains("version") || !doc.at("version").is_number_integer() || doc.at("version") != 1
            || !doc.contains("preset") || !doc.at("preset").contains("schema_version")
            || !doc.at("preset").at("schema_version").is_number_integer() || doc.at("preset").at("schema_version") != 2)
            return failure("preset", "expected envelope v1 with preset schema 2", field);
        prepared = preparePresetDocument(state, juce::JSON::parse(juce::String(doc.dump())));
    }
    if (!prepared.loaded)
        return failure("preset", prepared.message);
    if (name != "validate_preset")
        state.replaceState(prepared.state);
    return success({ { "name", prepared.displayName } });
}

Json rpcError(const Json& id, int code, const std::string& message)
{
    return { { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } };
}

enum class Phase { initial, negotiated, ready };

Json mcp(State& state, const Files& files, Phase& phase, const Json& request)
{
    if (request.is_null())
        return rpcError(nullptr, -32700, "Invalid JSON");
    if (!request.contains("jsonrpc") || request.at("jsonrpc") != "2.0"
        || !request.contains("method") || !request.at("method").is_string())
        return rpcError(nullptr, -32600, "Invalid request");

    const auto& method = request.at("method");
    if (!request.contains("id"))
    {
        if (method == "notifications/initialized" && phase == Phase::negotiated)
            phase = Phase::ready;
        return nullptr; // Notifications never execute tools or receive replies.
    }
    const auto& id = request.at("id");
    if (!id.is_string() && !id.is_number_integer())
        return rpcError(nullptr, -32600, "Expected a string or integer id");
    const auto params = request.value("params", Json::object());
    if (!params.is_object())
        return rpcError(id, -32602, "Expected object params");

    Json result = Json::object();
    if (method == "initialize" && phase == Phase::initial)
    {
        if (!params.contains("protocolVersion") || !params.at("protocolVersion").is_string())
            return rpcError(id, -32602, "Expected protocolVersion");
        const auto version = params.at("protocolVersion") == "2025-06-18" ? "2025-06-18" : "2025-11-25";
        result = { { "protocolVersion", version }, { "capabilities", { { "tools", Json::object() } } },
                   { "serverInfo", { { "name", "SynthiaRender" }, { "version", SYNTHIA_PROJECT_VERSION } } } };
        phase = Phase::negotiated;
    }
    else if (method == "ping")
        result = Json::object();
    else if (phase != Phase::ready)
        return rpcError(id, -32002, "Initialize the session first");
    else if (method == "tools/list")
        result["tools"] = operations();
    else if (method == "tools/call")
    {
        if (!params.contains("name") || !params.at("name").is_string())
            return rpcError(id, -32602, "Expected a tool name");
        const auto name = params.at("name").get<std::string>();
        const auto reply = execute(state, files, name, params.value("arguments", Json::object()));
        if (reply.contains("error") && reply.at("error").at("code") == "operation")
            return rpcError(id, -32602, "Unknown tool");
        result["isError"] = !reply.at("ok").get<bool>();
        result["structuredContent"] = reply;
        result["content"] = Json::array({ { { "type", "text" }, { "text", reply.dump() } } });
    }
    else
        return rpcError(id, -32601, "Method not found");
    return { { "jsonrpc", "2.0" }, { "id", id }, { "result", result } };
}

void signalStop(int)
{
    interrupted = 1;
}

int report(const Json& response)
{
    std::cout << response.dump() << std::endl;
    if (response.at("ok") == true)
        return 0;
    return response.at("error").at("code") == "io" ? 3 : 2;
}
} // namespace

int run(int argc, char* argv[], State& state)
{
    const bool server = std::string_view(argv[1]) == "--mcp";
    Phase phase = Phase::initial;
    Files files;
    auto startupError = [server](const Json& error) {
        if (!server)
            return report(error);
        std::cerr << error.dump() << std::endl;
        return 2;
    };
    for (int i = 2; i < argc; ++i)
    {
        const std::string_view option(argv[i]);
        if (option == "--root" && !files.enabled() && i + 1 < argc)
        {
            if (!files.select(argv[++i]))
                return startupError(failure("io", "cannot open --root directory"));
        }
        else if (option == "--allow-overwrite")
            files.allowOverwrite = true;
        else
            return startupError(failure("usage", "expected [--root DIRECTORY] [--allow-overwrite]"));
    }
#if JUCE_MAC || JUCE_LINUX
    struct sigaction handler {};
    handler.sa_handler = signalStop;
    sigemptyset(&handler.sa_mask);
    sigaction(SIGINT, &handler, nullptr);
    sigaction(SIGTERM, &handler, nullptr);
#else
    std::signal(SIGINT, signalStop);
    std::signal(SIGTERM, signalStop);
#endif
    state.replaceState(prepareInitPresetState(state).state);
    int status = 0;
    std::string line;
    while (!interrupted)
    {
        line.clear();
        char c = 0;
        while (std::cin.get(c) && c != '\n' && !interrupted)
        {
            if (line.size() == maxBytes)
            {
                if (!server)
                    return report(failure("limit", "request exceeds byte limit"));
                std::cout << rpcError(nullptr, -32600, "Request exceeds byte limit").dump() << std::endl;
                return 2;
            }
            line.push_back(c);
        }
        if (interrupted || (!std::cin && line.empty()))
            break;
        auto request = parse(line);
        if (server)
        {
            auto reply = mcp(state, files, phase, request);
            if (!reply.is_null())
                std::cout << reply.dump() << std::endl;
            continue;
        }
        Json response;
        if (!request.contains("op") || !request.at("op").is_string())
            response = failure("invalid_request", "expected a JSON object with op");
        else
        {
            const auto op = request.at("op").get<std::string>();
            request.erase("op");
            response = execute(state, files, op, request);
        }
        if (interrupted)
            break;
        status = std::max(status, report(response));
    }
    if (interrupted)
    {
        if (!server)
            report(failure("interrupted", "session interrupted"));
        return 130;
    }
    return status;
}
} // namespace synth::control
