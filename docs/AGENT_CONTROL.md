# Local control for SynthiaRender

Each process starts with one Init patch. In `--control` mode, send one JSON object per line on stdin and read one reply per request on stdout. For [MCP](#mcp-over-stdio), use JSON-RPC. Keep the process alive to edit and render the same patch. Closing stdin ends the session. The renderer uses the existing JUCE parameter layout, preset manager and SynthEngine. It opens no editor, audio device or network listener and has no connection to a running host.

## Build and try it

Run from the repository root with Git, CMake 3.24+, Ninja, a C++20 compiler and Python 3 for tests. On macOS install Xcode Command Line Tools. Linux still needs the [JUCE development packages](BUILD_RELEASE.md#experimental-linux-vst3) even when building just the renderer. File operations and the control CTest are implemented for macOS and Linux.

Default configuration fetches pinned JUCE and [nlohmann/json 3.12.0](https://github.com/nlohmann/json/releases/tag/v3.12.0) for strict JSON parsing. For an offline configure, supply both `-DSYNTHIA_JUCE_PATH=/absolute/path/to/JUCE` and `-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/absolute/path/to/json` using the respective source trees. Only SynthiaRender links the [MIT-licensed JSON library](third-party/nlohmann-json-license.txt).

Install `jsonschema>=4` in the test interpreter to validate real replies against every advertised output schema. Without it, that check is skipped.

If CMake reports a stale JUCE pin or source override, use a fresh build directory or reconfigure the affected directory with `-U SYNTHIA_JUCE_GIT_TAG -U FETCHCONTENT_SOURCE_DIR_JUCE -U FETCHCONTENT_FULLY_DISCONNECTED` to restore the default fetch settings.

```sh
cmake -S . -B build/headless -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DSYNTHIA_ENABLE_TESTS=ON \
  -DSYNTHIA_ENABLE_COPY_AFTER_BUILD=OFF
cmake --build build/headless --target SynthiaRender -j 3
ctest --test-dir build/headless -R '^SynthiaAgentControl$' --no-tests=error --output-on-failure
```

Put `--control` or `--mcp` first. Try a session without file access. The first reply lists tool schemas and permissions. The next two show the applied and stored level in dB.

```sh
./build/headless/SynthiaRender --control <<'JSON'
{"version":1,"op":"capabilities"}
{"version":1,"op":"apply_batch","values":{"master.level_db":-12}}
{"version":1,"op":"read","id":"master.level_db"}
JSON
```

Now give a new session its own empty directory. This renders one synthetic note with release, saves the sound, resets to Init and reloads it. Expect a 32,192-frame stereo WAV, a preset and a final level of −12 dB. Metrics come back in the render reply.

```sh
out=$(mktemp -d "$PWD/build/control.XXXXXX")
./build/headless/SynthiaRender --control --root "$out" <<'JSON'
{"version":1,"op":"init"}
{"version":1,"op":"apply_batch","values":{"master.level_db":-12}}
{"version":1,"op":"read","id":"master.level_db"}
{"version":1,"op":"render","path":"note.wav","sample_rate":48000,"block_size":512,"frames":8192,"tail":24000,"events":[{"type":"note_on","note":60,"velocity":88,"sample":317},{"type":"note_off","note":60,"sample":4401}]}
{"version":1,"op":"save_preset","path":"Example.SynthiaPreset"}
{"version":1,"op":"init"}
{"version":1,"op":"validate_preset","path":"Example.SynthiaPreset"}
{"version":1,"op":"load_preset","path":"Example.SynthiaPreset"}
{"version":1,"op":"read","id":"master.level_db"}
JSON
```

## Control v1

Include `"version":1` in every call. For the CLI, put the operation name in `op`. Unknown operations, extra fields, duplicate object keys and unsupported versions fail. A failed request leaves the session available for subsequent requests. Successful edits persist until the patch changes or the process exits.

| Operation | Arguments besides version | Result |
| --- | --- | --- |
| `capabilities` | None | Product and preset versions, limits, file permissions and tool input and output schemas |
| `describe_parameters` | Optional `group` | Registry IDs, names, groups, types, physical bounds, interval, units, choices, defaults, automation and preset flags, current values |
| `read` | `id` | Current value keyed by ID |
| `apply_batch` | Nonempty `values` map keyed by ID | Applied values after JUCE interval snapping and float conversion. The whole map must pass before any edit takes effect. Use JSON booleans, exact choice strings and physical numbers. Bounds are checked at the registry’s float precision, as in preset loading. |
| `init` | None | Restore registry defaults |
| `randomize` | Integer `seed` from 0 to 2147483647 | Replace the patch with a seeded native randomized state |
| `validate_preset`, `load_preset` | `path` | Validate the [owned preset](PRESET_SCHEMA.md) envelope v1 and payload schema 2. Only load replaces the sound, starting from defaults. |
| `capture_preset` | None | Owned patch document in memory |
| `restore_preset` | `document` | Validate the captured object and replace the patch over Init. Returns the patch name. |
| `save_preset` | `path`, optional `overwrite` | Write the captured sound with user metadata. Browser metadata from imported files is not preserved. |
| `render` | `path`, `frames`, `events`, optional `tail`, `block_size`, `sample_rate`, `overwrite` | Relative artifact path, total frames, sample rate, block size, channel count, final active voice count, pre-PCM peak and RMS |

Use `describe_parameters` to look up exact IDs and choice strings. For example, this batch combines a physical value, a waveform choice and an [engine switch](ENGINE_OPTIONS.md).

```json
{"version":1,"op":"apply_batch","values":{"master.level_db":-12,"layer.1.osc.1.waveform":"Saw","engine.curved_envelopes":true}}
```

Use [`restore_preset`](#undo-a-patch-edit-without-files) to recall a captured object in memory. For files, keep using `save_preset` and `load_preset` with a filename. Banks, DAW state and browser favorites stay outside this API.

### Reading a reply

CLI `capabilities` and MCP `tools/list` publish the same `inputSchema` and `outputSchema` for each tool. Validate the **entire CLI reply** or **MCP `result.structuredContent`** against `outputSchema`. Each schema distinguishes a successful `result` from an `error` with a code, message and field. The field can be empty for an error that concerns the whole request.

For example, send these edits in order.

```jsonl
{"version":1,"op":"apply_batch","values":{"master.level_db":-12}}
{"version":1,"op":"apply_batch","values":{"master.level_db":13}}
```

The CLI replies are also the two MCP `structuredContent` objects. The example rounds the level to −12 dB. Floating-point conversion can return a value such as `-12.000000953674316`. The second call leaves that value unchanged.

```jsonl
{"version":1,"ok":true,"result":{"master.level_db":-12.0}}
{"version":1,"ok":false,"error":{"code":"range","field":"master.level_db","message":"outside parameter range"}}
```

In MCP, send each edit as a `tools/call` for `apply_batch` as shown [below](#mcp-over-stdio). The first JSON-RPC result has `isError: false`, the second has `isError: true`. Both include the same reply as serialized text in `content[0].text`. A protocol failure such as an unknown tool instead produces a top-level JSON-RPC `error` (code `-32602`) with no tool result.

CLI exit codes are 0 for success, 2 for usage, input, state or audio errors, 3 for file errors and 130 for an interrupted session. Ordinary request errors accumulate the highest status until EOF. A line over 1 MiB ends the session with status 2. JSON nesting is limited to 24 levels.

## Find parameters by group

Find `describe_parameters` in the CLI `capabilities` result or MCP `tools/list`. Its `inputSchema.properties.group.enum` lists the registry groups without downloading every parameter. For the nine engine switches, send this CLI request.

```json
{"version":1,"op":"describe_parameters","group":"engine"}
```

For MCP use `describe_parameters` with arguments `{"version":1,"group":"engine"}`. Both clients get the matching entries in registry order, with their current values. Use the returned IDs verbatim for edits. Omit `group` for the full array. An unknown or differently capitalized group returns `unknown_group` with field `group`.

## Undo a patch edit without files

Start either transport without `--root`. Pass the entire `capture_preset` result object as `document`, including its envelope. This Python example uses one CLI process.

```python
import json, subprocess

with subprocess.Popen(["./build/headless/SynthiaRender", "--control"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as session:
    def call(op, **args):
        print(json.dumps({"version": 1, "op": op, **args}), file=session.stdin, flush=True)
        return json.loads(session.stdout.readline())["result"]

    call("apply_batch", values={"master.level_db": -12})
    saved = call("capture_preset")
    call("apply_batch", values={"master.level_db": -6, "engine.tracking_filter": True})
    call("restore_preset", document=saved)
    print(call("read", id="master.level_db"))          # -12 dB
    print(call("read", id="engine.tracking_filter"))  # False
```

For MCP, take `result.structuredContent.result` from the capture and pass it as `params.arguments.document` alongside `version: 1`. Restore uses the same envelope v1 and payload schema 2 validation as `load_preset`. Invalid documents leave the patch unchanged. Missing parameters return to Init, including disabled engine switches omitted from the capture. This affects one offline patch only, independent of banks and DAW projects.

The **whole request** must fit in 1 MiB (1,048,576 bytes) and 24 levels of nesting, including any JSON-RPC wrapper. A capture near the 1 MiB document limit may be too large to send back. Use `save_preset` and `load_preset` with a filename in a session with file access in that case.

## Note and controller timeline

Every render starts with a freshly prepared engine and the current patch. The default sample rate is 48000 Hz (22050–96000), block size 512 (1–8192) and tail zero. Use integers for those settings and for frame counts. Total frames including the tail must be 1–2880000. An empty event array is valid. At most 4096 events may occur in nondecreasing integer `sample` order from zero through `frames - 1`. They take effect before that sample. Ties follow input order. Tail frames extend processing without injecting note-offs.

| Event type | Additional fields |
| --- | --- |
| `note_on` | Integer `note` 0–127 and integer `velocity` 1–127 |
| `note_off` | Integer `note` 0–127 |
| `sustain` | Boolean `down` |
| `pitch` | Bipolar bend `value` from −1 to 1 |
| `modulation` | Wheel `value` from 0 to 1 |
| `all_notes_off` | None. Release notes. |
| `panic` | None. Clear voices, held notes and effect state immediately. |

Panic belongs in the event array. No live voice survives a render. The seed controls patch randomization only. Compare repeated fixed-patch renders on one build byte for byte. For cross-platform qualification of the Init example, require matching lengths and compare decoded PCM16 samples with a tolerance of one quantization step per channel. Use the [paired capture procedure](#compare-two-control-renders) to measure a specific pair of builds.

### Compare two control renders

On macOS and Linux, start with clean checkouts of the same commit. Use the
[Linux development packages](BUILD_RELEASE.md#experimental-linux-vst3) where
needed. Run these commands in each checkout with a fresh build directory.
The [versioned requests](../fixtures/control/init-note-v1.jsonl) are the first
four requests of the file-enabled example, from Init through rendering at −12 dB.
CTest sends them through both the CLI and MCP and requires identical replies
and WAV bytes.

```sh
cmake -S . -B build/pair -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DSYNTHIA_ENABLE_TESTS=ON -DSYNTHIA_ENABLE_COPY_AFTER_BUILD=OFF
cmake --build build/pair --target SynthiaRender -j 2
ctest --test-dir build/pair -R '^SynthiaAgentControl$' --no-tests=error --output-on-failure
python3 tests/tools/control_render.py capture build/pair "build/$(uname -s)"
```

Capture checks the build directory against the checkout, updates the renderer
with CMake and runs the CLI in a new private directory. Keep `note.wav` and `run.json`
together. The report records checkout HEAD, OS and architecture, configured
compiler, CMake and dependency versions, requests and render metrics. Use the
binary built in that checkout. Copy the other machine's capture directory under
`build/` without committing it, then run

```sh
python3 tests/tools/control_render.py compare build/Darwin build/Linux
```

Both runs must match the fixture, revision, configuration and dependency
versions. Each needs finite positive peak and RMS, 32,192 stereo PCM16 frames
at 48 kHz (512-frame blocks) and signal in both channels. The limit is zero
on the same OS and architecture and one step otherwise. Comparison prints the
maximum absolute delta overall and per channel. A mismatch exits nonzero and
reports the first failing frame and channel (zero-based, left 0, right 1).
Record the command output and environments with the tested commit. A passing
pair covers only this offline note on those builds.

## File permissions and cancellation

Without `--root`, no request can read or write files. Choose an existing, private, trusted local directory dedicated to the session. Every tool call has access to eligible files directly in that directory. Avoid shared or network-mounted locations. Paths are relative leaf names of 1–200 ASCII letters, digits, spaces, dots, underscores or hyphens. Leading dots, directory separators, links and nonregular files are rejected. Use exact `.SynthiaPreset` and `.wav` suffixes. Preset inputs and serialized captures are limited to 1 MiB each. If the expanded capture exceeds this limit, capture and save return a `limit` error and leave existing files untouched.

For replacement, both launch with `--allow-overwrite` and send `"overwrite":true` on that request. Publication stages a private file in the selected directory and uses a same-directory hard link for exclusive creation or rename for replacement. The filesystem must support these operations. SIGINT or SIGTERM stops processing. An interrupted render before publication leaves the destination alone. Once published, a complete file can survive a lost response. Check before retrying. A hard kill can leave a hidden staging file.

## MCP over stdio

For a client that uses `mcpServers`, replace both paths with the absolute executable and an existing dedicated directory. Start with just `["--mcp"]` for in-memory edits. Add `--root` and its path only when you need files, including WAV output.

```json
{
  "mcpServers": {
    "synthia": {
      "command": "/absolute/path/to/build/headless/SynthiaRender",
      "args": ["--mcp", "--root", "/absolute/path/to/chosen-directory"]
    }
  }
}
```

The adapter supports MCP 2025-11-25 and 2025-06-18. Initialize, send `notifications/initialized`, then use `tools/list` and `tools/call`. Calls run serially. The adapter exposes no command execution, host integration or background jobs. Use process signals for interruption.

Use the operation name as `params.name` and put `version` and the other inputs in `params.arguments`. Omit the CLI’s `op`. To check the connection without a client or file access, run this from the repo root. Expect two replies, one for initialization and one for the edit. The notification has no reply.

```sh
./build/headless/SynthiaRender --mcp <<'JSON'
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"local-check","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"apply_batch","arguments":{"version":1,"values":{"master.level_db":-12}}}}
JSON
```

The CLI reply appears verbatim as `structuredContent` and as serialized text. Failed tool executions set `isError`. Protocol errors use JSON-RPC errors. Stdout carries only protocol traffic. See [validation](VALIDATION.md#local-control) for the executable checks.
