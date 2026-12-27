#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>
#include <iostream>
#include <map>

namespace
{
constexpr double rate = 48000;
constexpr int block = 256;

void require(bool ok, const juce::String& error)
{
    if (!ok)
        throw std::runtime_error(error.toStdString());
}

void dispatch(int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);
}

float process(juce::AudioPluginInstance& plugin, int blocks, const juce::MidiMessage* event = nullptr)
{
    juce::AudioBuffer<float> audio(2, block);
    juce::MidiBuffer midi;
    float peak = 0;
    if (event != nullptr)
        midi.addEvent(*event, 0);
    for (int i = 0; i < blocks; ++i)
    {
        audio.clear();
        plugin.processBlock(audio, midi);
        midi.clear();
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < block; ++n)
            {
                const float sample = audio.getSample(c, n);
                if (!std::isfinite(sample))
                    throw std::runtime_error("Non-finite audio");
                peak = std::max(peak, std::abs(sample));
            }
    }
    return peak;
}

// Read the processor's saved state, not a potentially stale host parameter cache.
using Parameters = std::map<juce::String, float>;
Parameters snapshot(juce::AudioPluginInstance& plugin, const juce::String& name, juce::MemoryBlock& state)
{
    plugin.getStateInformation(state);
    auto wrapper = juce::AudioProcessor::getXmlFromBinary(state.getData(), (int) state.getSize());
    auto* component = wrapper ? wrapper->getChildByName("IComponent") : nullptr;
    juce::MemoryBlock data;
    require(component && data.fromBase64Encoding(component->getAllSubText()), "Missing component state");
    auto xml = juce::AudioProcessor::getXmlFromBinary(data.getData(), (int) data.getSize());
    require(xml && xml->getStringAttribute("current_preset") == name, "Unexpected active preset, expected " + name);
    Parameters values;
    for (auto* param : xml->getChildWithTagNameIterator("PARAM"))
        values[param->getStringAttribute("id")] = (float) param->getDoubleAttribute("value");
    return values;
}
}

int main(int argc, char** argv)
try
{
    juce::ScopedJuceInitialiser_GUI init;
    require(argc == 3, "Usage: SynthiaVst3Host /absolute/path/to/Synthia.vst3 expected-count");
    const juce::File bundle(argv[1]);
    auto files = bundle.getChildFile("Contents/Resources/factory")
                     .findChildFiles(juce::File::findFiles, true, "*.SynthiaPreset");
    require(files.size() > 0 && files.size() == juce::String(argv[2]).getIntValue(), "Incorrect factory file count");

    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> types;
    format.findAllTypesForFile(types, bundle.getFullPathName());
    require(types.size() == 1 && types[0]->isInstrument && types[0]->name == "Synthia", "Scan failed");
    auto load = [&] {
        juce::String error;
        auto plugin = format.createInstanceFromDescription(*types[0], rate, block, error);
        require(plugin != nullptr, "Insert failed " + error);
        require(plugin->getTotalNumInputChannels() == 0 && plugin->getTotalNumOutputChannels() == 2, "Expected stereo synth");
        plugin->prepareToPlay(rate, block);
        return plugin;
    };

    const auto on = juce::MidiMessage::noteOn(1, 60, 0.8f);
    const auto off = juce::MidiMessage::noteOff(1, 60);
    const auto panic = juce::MidiMessage::allSoundOff(1);
    int tested = 0;
    for (const auto& file : files)
    {
        const auto name = juce::JSON::parse(file)["preset"]["display_name"].toString();
        std::cout << "Testing " << name << std::endl;
        auto plugin = load();
        if (tested == 0)
        {
            juce::Component window;
            std::unique_ptr<juce::AudioProcessorEditor> editor(plugin->createEditorAndMakeActive());
            require(editor != nullptr, "No editor");
            window.setSize(editor->getWidth(), editor->getHeight());
            window.addToDesktop(0);
            window.addAndMakeVisible(*editor);
            window.setVisible(true);
            dispatch(300);
            require(editor->isShowing() && editor->getWidth() > 0 && editor->getHeight() > 0, "Editor failed to open");
            std::cout << "Opened editor " << editor->getWidth() << "x" << editor->getHeight() << std::endl;
            editor.reset();
            dispatch(100);
        }
        int slot = 0;
        while (slot < plugin->getNumPrograms() && plugin->getProgramName(slot) != name)
            ++slot;
        require(name.isNotEmpty() && slot < plugin->getNumPrograms(), "Missing factory program " + name);
        plugin->setCurrentProgram(slot);
        process(*plugin, 2);
        dispatch(150);
        juce::MemoryBlock state;
        const auto original = snapshot(*plugin, name, state);
        const float peak = process(*plugin, 128, &on);
        require(peak > 1.0e-5f, "Silent note");
        process(*plugin, 1, &off);
        int windows = 0;
        while (windows < 32 && process(*plugin, 94) > 1.0e-5f)
            ++windows;
        require(windows < 32 && process(*plugin, 94) < 1.0e-5f, "Note did not release");
        require(process(*plugin, 128, &on) > 1.0e-5f, "Silent retrigger");
        process(*plugin, 1, &panic);
        require(process(*plugin, 128) < 1.0e-6f, "CC120 did not silence held note");

        for (auto* param : plugin->getParameters())
            if (param->getName(100) == "Master Volume")
                param->setValueNotifyingHost(0.5f);
        process(*plugin, 2);
        dispatch(50);
        const auto edited = snapshot(*plugin, name, state);
        require(std::abs(edited.at("master.level_db") + 18) < 0.01f && edited != original, "Master edit failed");
        plugin->releaseResources();
        plugin.reset();
        auto reopened = load();
        reopened->setStateInformation(state.getData(), (int) state.getSize());
        process(*reopened, 2);
        dispatch(100);
        require(snapshot(*reopened, name, state) == edited, "Edited parameters changed on restore");
        require(process(*reopened, 128, &on) > 1.0e-5f, "Silent after restore");
        reopened->releaseResources();
        std::cout << "PASS slot=" << slot << " peak=" << peak << " release_windows=" << windows
                  << " restored=" << edited.size() << std::endl;
        ++tested;
    }
    std::cout << tested << "/" << files.size() << " factory programs passed" << std::endl;
}
catch (const std::exception& error)
{
    std::cerr << error.what() << std::endl;
    return 1;
}
