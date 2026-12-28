#include "../../src/dsp/ExactComparison.h"
#include "../../src/plugin/PluginProcessor.h"
#include "../../src/plugin/ProgramBrowser.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <memory>

namespace
{
bool writeParameter(SynthAudioProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.getValueTreeState().getParameter(id);
    if (parameter == nullptr)
    {
        std::cerr << "Processor parameter absent: " << id << "\n";
        return false;
    }
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    return true;
}

bool parameterMatches(SynthAudioProcessor& processor, const char* id, float value)
{
    const auto* parameter = processor.getValueTreeState().getRawParameterValue(id);
    const auto matches = parameter != nullptr && std::abs(parameter->load() - value) < 0.001f;
    if (!matches)
        std::cerr << "Processor parameter mismatch: " << id << " expected " << value << " actual "
                  << (parameter != nullptr ? parameter->load() : -9999.0f) << " program " << processor.getCurrentProgram() << "\n";
    return matches;
}

juce::AccessibilityHandler* findAccessibleControl(juce::Component& component, const juce::String& title)
{
    if (component.getTitle() == title)
        return component.getAccessibilityHandler();
    for (auto* child : component.getChildren())
        if (auto* handler = findAccessibleControl(*child, title))
            return handler;
    return nullptr;
}

class AccessibilityGestureRecorder final : private juce::AudioProcessorParameter::Listener
{
public:
    explicit AccessibilityGestureRecorder(juce::AudioProcessorParameter& observed) : parameter(observed)
    {
        parameter.addListener(this);
    }
    ~AccessibilityGestureRecorder() override { parameter.removeListener(this); }
    bool completed(int count) const { return valid && !active && starts == count && ends == count && changes >= count; }

private:
    void parameterValueChanged(int, float) override
    {
        valid = valid && active;
        ++changes;
    }
    void parameterGestureChanged(int, bool beginning) override
    {
        valid = valid && (beginning != active);
        active = beginning;
        if (beginning) ++starts;
        else ++ends;
    }
    juce::AudioProcessorParameter& parameter;
    int starts = 0, ends = 0, changes = 0;
    bool active = false, valid = true;
};

bool waitForPreview(SynthAudioProcessor& processor)
{
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    for (int step = 0; step < 2000 && processor.isAuditioning(); ++step)
    {
        processor.processBlock(buffer, midi);
        if (buffer.getMagnitude(0, 256) > 1.0e-5f) return true;
        juce::Thread::sleep(2);
    }
    return false;
}

bool editorRestartsAudition()
{
    SynthAudioProcessor processor;
    processor.prepareToPlay(48000.0, 256);
    auto open = [&]() {
        auto editor = std::unique_ptr<juce::AudioProcessorEditor>(processor.createEditor());
        if (editor)
        {
            editor->setVisible(false);
            editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);
        }
        return editor;
    };
    auto editor = open();
    auto show = [&]() -> ProgramBrowser* {
        if (!editor) return nullptr;
        auto* action = findAccessibleControl(*editor, "Preset browser");
        auto* browser = findAccessibleControl(*editor, "Bank programs");
        if (!action || !browser) return nullptr;
        auto* trigger = &action->getComponent();
        const auto time = juce::Time::getCurrentTime();
        const juce::Point<float> point { 10.0f, 10.0f };
        trigger->mouseDown({ juce::Desktop::getInstance().getMainMouseSource(), point, juce::ModifierKeys::leftButtonModifier,
                             0, 0, 0, 0, 0, trigger, trigger, time, point, time, 1, false });
        return dynamic_cast<ProgramBrowser*>(&browser->getComponent());
    };
    auto* bank = show();
    auto press = [&](const char* name) {
        if (!bank || !bank->isVisible()) return false;
        for (auto* child : bank->getChildren())
            if (child->isVisible() && child->isEnabled() && child->getTitle() == name)
                if (auto* button = dynamic_cast<juce::TextButton*>(child))
                {
                    button->onClick();
                    return true;
                }
        return false;
    };
    if (!press("Audition") || !waitForPreview(processor) || !press("Stop") || processor.isAuditioning())
        return false;

    // No sleep or audio block between cancelling a render and requesting its replacement.
    if (!press("Audition") || !press("Stop") || !press("Audition") || !waitForPreview(processor))
        return false;
    if (!press("Stop") || !press("Audition")) return false;
    processor.reset();
    bank->refresh();
    if (!press("Audition") || !waitForPreview(processor) || !press("Close") || processor.isAuditioning())
        return false;
    bank = show();
    if (!press("Audition") || !processor.isAuditioning()) return false;
    editor.reset();
    if (processor.isAuditioning()) return false;
    editor = open();
    bank = show();
    return press("Audition") && waitForPreview(processor) && press("Stop") && !processor.isAuditioning()
        && processor.getDiagnosticsSnapshot().midiEvents == 0;
}

bool auditionLifecycle()
{
    struct Head final : juce::AudioPlayHead
    {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    } head;
    SynthAudioProcessor processor;
    if (processor.startAudition()) return false;
    processor.setPlayHead(&head);
    processor.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
    auto play = [&] { return processor.startAudition() && waitForPreview(processor); };
    auto silent = [&] {
        processor.processBlock(audio, midi);
        return !processor.isAuditioning() && audio.getMagnitude(0, 256) <= 0.0f;
    };

    if (!play() || processor.getDiagnosticsSnapshot().activeVoices != 0) return false;
    processor.stopAudition();
    if (!silent() || !play()) return false;
    processor.reset();
    if (!silent() || !play()) return false;
    processor.setNonRealtime(true);
    if (!silent() || processor.startAudition()) return false;
    processor.setNonRealtime(false);
    head.position.setIsPlaying(true);
    if (!play()) return false;
    head.position.setIsPlaying(false);
    if (!silent() || !play()) return false;
    midi.addEvent(juce::MidiMessage::allSoundOff(1), 0);
    if (!silent() || !play()) return false;
    processor.releaseResources();
    if (processor.isAuditioning() || processor.startAudition()) return false;

    processor.prepareToPlay(44100.0, 256);
    if (!writeParameter(processor, "arp.enabled", 1.0f) || !writeParameter(processor, "arp.hold", 1.0f)
        || !play())
        return false;
    for (int block = 0; block < 140; ++block)
    {
        processor.processBlock(audio, midi);
        if (!(audio.getMagnitude(0, 256) <= 0.35001f)) return false;
    }
    if (!silent() || processor.getDiagnosticsSnapshot().midiEvents != 1) return false;

    processor.prepareToPlay(96000.0, 256);
    if (!writeParameter(processor, "arp.enabled", 0.0f)) return false;
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
        if (!play()) return false;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        processor.processBlock(audio, midi);
    }
    for (int block = 0; block < 20; ++block)
        processor.processBlock(audio, midi);
    if (processor.isAuditioning() || processor.getDiagnosticsSnapshot().activeVoices != 1
        || audio.getMagnitude(0, 256) <= 1.0e-5f)
        return false;
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    for (int block = 0; block < 512; ++block)
        processor.processBlock(audio, midi);
    if (processor.getDiagnosticsSnapshot().activeVoices != 0 || !processor.startAudition()) return false;
    // Cancel while the worker may still be preparing audio.
    processor.requestPanic();
    juce::Thread::sleep(50);
    return silent();
}

bool browseOwnedFiles()
{
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("SynthiaLibrary", "", true);
    if (!root.createDirectory().wasOk()) return false;
    struct Cleanup
    {
        juce::File directory;
        ~Cleanup() { directory.deleteRecursively(); }
    } cleanup { root };

    const auto user = root.getChildFile("User");
    const auto extra = root.getChildFile("More");
    const auto file = extra.getChildFile("Nested/Own.SynthiaPreset");
    const auto favorites = root.getChildFile("Favorites.json");
    const auto folder = root.getChildFile("ExtraPresetFolder.txt");
    SynthAudioProcessor source;
    juce::String message;
    if (!user.createDirectory().wasOk() || !file.getParentDirectory().createDirectory().wasOk()
        || !folder.replaceWithText(extra.getFullPathName())
        || !writeParameter(source, "layer.1.osc.1.octave", 2.0f)
        || !source.savePresetFile(file, "Owned test", message))
        return false;

    SynthAudioProcessor target;
    PresetLibrary::Paths paths { synth::factoryPresetDirectory(), user.getFullPathName().toStdString(),
                                 favorites.getFullPathName().toStdString() };
    ProgramBrowser bank(target, paths);
    const auto bankPress = [&](const juce::String& title) {
        for (auto* control : bank.getChildren())
            if (control->getTitle() == title)
                if (auto* key = dynamic_cast<juce::TextButton*>(control))
                {
                    key->onClick();
                    return true;
                }
        return false;
    };
    bank.open();
    if (!bankPress("Favorite program") || !target.selectProgram(1, message)) return false;
    bank.open();
    if (!bankPress("Next favorite") || target.getCurrentProgram() != 0 || !bankPress("Unfavorite program"))
        return false;
    PresetLibrary library(target, paths);
    const auto button = [&library](const juce::String& name) -> juce::TextButton* {
        for (auto* c : library.getChildren())
            if (c->isVisible() && c->isEnabled() && c->getTitle() == name)
                return dynamic_cast<juce::TextButton*>(c);
        return nullptr;
    };
    const auto press = [&button](const juce::String& name) {
        auto* control = button(name);
        if (control == nullptr) return false;
        control->onClick();
        return true;
    };
    const auto ready = [&] {
        for (int i = 0; i < 1000; ++i)
        {
            library.refresh();
            if (button("Refresh") != nullptr) return true;
            juce::Thread::sleep(5);
        }
        return false;
    };
    library.open();
    if (!ready() || !press("My sounds") || !press("Favorite Owned test") || !press("Refresh")
        || !ready() || !press("Favorites") || !press("Owned test") || target.getCurrentPresetName() != "Init"
        || !parameterMatches(target, "layer.1.osc.1.octave", 0.0f))
        return false;

    target.prepareToPlay(48000.0, 256);
    if (!press("Audition") || !waitForPreview(target) || target.getCurrentPresetName() != "Init"
        || !parameterMatches(target, "layer.1.osc.1.octave", 0.0f) || !press("Stop") || target.isAuditioning())
        return false;
    const auto content = file.loadFileAsString();
    if (!file.replaceWithText("{}") || !press("Load into 001") || target.getCurrentPresetName() != "Init"
        || !file.replaceWithText(content) || !target.selectProgram(1, message)
        || target.loadPresetFile(file, message, 0) || !target.selectProgram(0, message)
        || !press("Load into 001") || target.getCurrentPresetName() != "Owned test"
        || !press("Unfavorite Owned test") || button("Owned test") != nullptr
        || !press("Forget") || !ready() || !press("My sounds") || button("Owned test") != nullptr
        || file.loadFileAsString() != content)
        return false;
    juce::MemoryBlock state;
    target.getStateInformation(state);
    if (!file.deleteFile()) return false;
    SynthAudioProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    return restored.getCurrentPresetName() == "Owned test"
        && parameterMatches(restored, "layer.1.osc.1.octave", 2.0f);
}

bool browseBank(SynthAudioProcessor& processor, juce::Component& editor)
{
    auto* handler = findAccessibleControl(editor, "Bank programs");
    if (handler == nullptr || !handler->getComponent().isVisible()) return false;
    auto& browser = handler->getComponent();
    const auto press = [&browser](int key) { return browser.keyPressed(juce::KeyPress(key)); };
    processor.changeProgramName(511, "Last slot");
    if (!press(juce::KeyPress::pageUpKey) || processor.getCurrentProgram() != 0
        || findAccessibleControl(browser, "512   Last slot") == nullptr)
        return false;
    if (!press(juce::KeyPress::upKey) || processor.getCurrentProgram() != 511
        || !press(juce::KeyPress::rightKey) || processor.getCurrentProgram() != 0)
        return false;
    return parameterMatches(processor, "layer.2.osc.1.octave", 1.0f)
        && press(juce::KeyPress::escapeKey) && !browser.isVisible();
}

bool editorAccessibilityOperatesNativeControls()
{
    SynthAudioProcessor processor;
    const auto* masterSpec = synth::findParameterSpec("master.level_db");
    const auto* waveformSpec = synth::findParameterSpec("layer.1.osc.1.waveform");
    const auto* retriggerSpec = synth::findParameterSpec("layer.1.osc.1.retrigger");
    const auto* octaveBSpec = synth::findParameterSpec("layer.2.osc.1.octave");
    if (masterSpec == nullptr || waveformSpec == nullptr || retriggerSpec == nullptr || octaveBSpec == nullptr)
        return false;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    if (editor == nullptr)
        return false;
    editor->setVisible(false);
    // JUCE accessibility handlers require a native peer; no visible window is needed.
    editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    auto* master = findAccessibleControl(*editor, masterSpec->name);
    auto* parameter = processor.getValueTreeState().getParameter(masterSpec->id);
    if (master == nullptr || parameter == nullptr || master->getRole() != juce::AccessibilityRole::slider)
        return false;
    auto* value = master->getValueInterface();
    if (value == nullptr || value->isReadOnly())
        return false;
    const auto range = value->getRange();
    if (!range.isValid() || std::abs(range.getMinimumValue() - masterSpec->minimum) > 0.0
        || std::abs(range.getMaximumValue() - masterSpec->maximum) > 0.0)
        return false;
    {
        AccessibilityGestureRecorder gestures(*parameter);
        value->setValue(-18.0);
        if (!parameterMatches(processor, "master.level_db", -18.0f) || !gestures.completed(1))
            return false;
        value->setValue(range.getMaximumValue() + 10.0);
        if (!parameterMatches(processor, "master.level_db", masterSpec->maximum) || !gestures.completed(2))
            return false;
        value->setValue(range.getMinimumValue() - 10.0);
        if (!parameterMatches(processor, "master.level_db", masterSpec->minimum) || !gestures.completed(3))
            return false;
        value->setValue(std::numeric_limits<double>::quiet_NaN());
        value->setValue(std::numeric_limits<double>::infinity());
        value->setValueAsString("invalid numeric value");
        if (!parameterMatches(processor, "master.level_db", masterSpec->minimum) || !gestures.completed(3))
            return false;
    }
    if (!writeParameter(processor, "master.level_db", -9.0f) || std::abs(value->getCurrentValue() + 9.0) > 0.001)
        return false;
    auto* waveform = findAccessibleControl(*editor, waveformSpec->name);
    if (waveform == nullptr || waveform->getRole() != juce::AccessibilityRole::comboBox
        || waveform->getValueInterface() == nullptr)
        return false;
    auto* waveformValue = waveform->getValueInterface();
    auto* waveformParameter = processor.getValueTreeState().getParameter(waveformSpec->id);
    if (waveformValue->isReadOnly() || waveformParameter == nullptr)
        return false;
    {
        AccessibilityGestureRecorder gestures(*waveformParameter);
        waveformValue->setValueAsString("Sine");
        if (!parameterMatches(processor, "layer.1.osc.1.waveform", static_cast<float>(synth::OscillatorSlotWaveform::Sine))
            || !gestures.completed(1))
            return false;
        waveformValue->setValueAsString("invalid waveform");
        if (!parameterMatches(processor, "layer.1.osc.1.waveform", static_cast<float>(synth::OscillatorSlotWaveform::Sine))
            || !gestures.completed(1))
            return false;
    }
    auto* retrigger = findAccessibleControl(*editor, retriggerSpec->name);
    if (retrigger == nullptr || retrigger->getRole() != juce::AccessibilityRole::toggleButton
        || !retrigger->getActions().invoke(juce::AccessibilityActionType::toggle)
        || !parameterMatches(processor, "layer.1.osc.1.retrigger", 0.0f))
        return false;
    auto* partB = findAccessibleControl(*editor, "Part B");
    if (partB == nullptr || partB->getRole() != juce::AccessibilityRole::radioButton
        || !partB->getActions().invoke(juce::AccessibilityActionType::press))
        return false;
    auto passed = false;
    if (!juce::MessageManager::callAsync([&] {
            auto* octave = findAccessibleControl(*editor, octaveBSpec->name);
            auto* selected = findAccessibleControl(*editor, "Part B");
            if (processor.getSelectedPart() == 1 && octave != nullptr && octave->getValueInterface() != nullptr
                && selected != nullptr && selected->getCurrentState().isChecked())
            {
                octave->getValueInterface()->setValue(1.0);
                passed = parameterMatches(processor, "layer.2.osc.1.octave", 1.0f)
                    && parameterMatches(processor, "layer.1.osc.1.octave", 0.0f)
                    && findAccessibleControl(*editor, waveformSpec->name) == nullptr;
            }
            auto* presets = findAccessibleControl(*editor, "Preset browser");
            if (passed && presets != nullptr && presets->getActions().invoke(juce::AccessibilityActionType::press)
                && juce::MessageManager::callAsync([&] {
                    passed = browseBank(processor, *editor);
                    juce::MessageManager::getInstance()->stopDispatchLoop();
                }))
                return;
            passed = false;
            juce::MessageManager::getInstance()->stopDispatchLoop();
        }))
        return false;
    // This is the final test: one dispatch loop applies the deferred Part B and browser actions.
    juce::MessageManager::getInstance()->runDispatchLoop();
    return passed;
}

bool programPersistence()
{
    SynthAudioProcessor source;
    juce::String message;
    const auto verify = [&message](bool success, const char* operation) {
        if (!success)
            std::cerr << "Program operation failed: " << operation << ": " << message << "\n";
        return success;
    };
    if (!verify(source.getNumPrograms() == 512, "program count")
        || !verify(source.selectProgram(127, message), "select 127")
        || !verify(writeParameter(source, "layer.1.osc.1.octave", 2.0f), "write octave"))
        return false;
    source.changeProgramName(127, "Octave Persistence");
    if (!verify(source.nextProgram(message) && source.getCurrentProgram() == 128, "advance across sub-bank boundary")
        || !verify(writeParameter(source, "layer.2.amp_env.attack_ms", 500.0f), "write B attack"))
        return false;
    source.changeProgramName(128, "Envelope Persistence");
    if (!verify(source.previousProgram(message) && source.getCurrentProgram() == 127, "return across sub-bank boundary")
        || !verify(parameterMatches(source, "layer.1.osc.1.octave", 2.0f), "recall octave"))
        return false;
    if (!verify(source.copyCurrentProgram(message), "copy 127")
        || !verify(source.selectProgram(511, message), "select 511")
        || !verify(source.pasteCurrentProgram(message), "paste 511")
        || !verify(parameterMatches(source, "layer.1.osc.1.octave", 2.0f), "pasted octave")
        || !verify(!source.selectProgram(-1, message) && !source.selectProgram(512, message) && source.getCurrentProgram() == 511, "reject invalid indices"))
        return false;

    juce::MemoryBlock state;
    source.getStateInformation(state);
    SynthAudioProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    if (!verify(restored.getCurrentProgram() == 511, "restore selected program")
        || !verify(parameterMatches(restored, "layer.1.osc.1.octave", 2.0f), "restore selected values")
        || !verify(restored.selectProgram(128, message), "restore select 128")
        || !verify(restored.getProgramName(128) == "Envelope Persistence", "restore program 128 name")
        || !verify(parameterMatches(restored, "layer.2.amp_env.attack_ms", 500.0f), "restore program 128 values")
        || !verify(restored.selectProgram(127, message), "restore select 127")
        || !verify(restored.getProgramName(127) == "Octave Persistence", "restore program 127 name")
        || !verify(parameterMatches(restored, "layer.1.osc.1.octave", 2.0f), "restore program 127 values"))
        return false;
    if (!verify(restored.selectProgram(126, message), "select insert neighbor")
        || !verify(writeParameter(restored, "layer.1.osc.1.octave", -1.0f), "write insert neighbor"))
        return false;
    restored.changeProgramName(126, "Previous Program");
    if (!verify(restored.selectProgram(127, message) && restored.copyCurrentProgram(message), "copy insert source")
        || !verify(restored.selectProgram(126, message) && restored.insertCurrentProgram(message), "insert clipboard at 126")
        || !verify(restored.getProgramName(126) == "Octave Persistence" && parameterMatches(restored, "layer.1.osc.1.octave", 2.0f), "inserted clipboard values")
        || !verify(restored.selectProgram(127, message) && restored.getProgramName(127) == "Previous Program", "insert shifts neighbor within sub-bank")
        || !verify(parameterMatches(restored, "layer.1.osc.1.octave", -1.0f), "insert retains neighbor values")
        || !verify(restored.selectProgram(128, message) && restored.getProgramName(128) == "Envelope Persistence", "insert preserves next sub-bank")
        || !verify(restored.selectProgram(126, message) && restored.deleteCurrentProgram(message), "delete inserted program")
        || !verify(restored.getProgramName(126) == "Previous Program" && parameterMatches(restored, "layer.1.osc.1.octave", -1.0f), "delete restores neighbor")
        || !verify(restored.selectProgram(128, message) && restored.getProgramName(128) == "Envelope Persistence", "delete preserves next sub-bank"))
        return false;

    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("synthia-native-program-test", ".SynthiaBank");
    if (!verify(source.saveProgramBank(file, false, message), "save bank")
        || !verify(!source.saveProgramBank(file, false, message), "no-clobber bank"))
    {
        file.deleteFile();
        return false;
    }
    SynthAudioProcessor loaded;
    const auto loadedBank = verify(loaded.loadProgramBank(file, message), "load bank");
    file.deleteFile();
    const auto malformed = file.replaceWithText("{\"fileType\":\"SynthiaBank\",\"programs\":[false]}");
    const auto currentBeforeInvalid = loaded.getCurrentProgram();
    const auto nameBeforeInvalid = loaded.getProgramName(currentBeforeInvalid);
    const auto malformedRejected = verify(!loaded.loadProgramBank(file, message), "reject malformed bank");
    const auto unchangedAfterInvalid = verify(loaded.getCurrentProgram() == currentBeforeInvalid
                                                  && loaded.getProgramName(currentBeforeInvalid) == nameBeforeInvalid,
                                              "malformed bank preserves selection");
    file.deleteFile();
    return malformed && malformedRejected && unchangedAfterInvalid && loadedBank
        && verify(loaded.selectProgram(128, message) && loaded.getProgramName(128) == "Envelope Persistence", "loaded bank program name")
        && verify(parameterMatches(loaded, "layer.2.amp_env.attack_ms", 500.0f), "loaded bank program values");
}

bool rejectedOverwritePreservesPreset()
{
    SynthAudioProcessor processor;
    juce::TemporaryFile preset(".SynthiaPreset");
    const auto file = preset.getFile();
    juce::String message;
    if (!writeParameter(processor, "transmod.5.enabled", 1.0f)
        || !writeParameter(processor, "transmod.5.source", static_cast<float>(synth::ModSource::Velocity))
        || !writeParameter(processor, "transmod.5.osc_pitch_semitones", 12.0f)
        || !processor.savePresetFile(file, "Velocity", message)
        || !processor.loadPresetFile(file, message))
        return false;

    juce::MemoryBlock original, after;
    return file.loadFileAsData(original) && writeParameter(processor, "transmod.5.source", 0.0f)
        && !processor.savePresetFile(file, "Invalid", message)
        && file.loadFileAsData(after) && after == original
        && processor.loadPresetFile(file, message)
        && parameterMatches(processor, "transmod.5.source", static_cast<float>(synth::ModSource::Velocity));
}

bool engineModeStateRecall()
{
    juce::TemporaryFile map(".json");
    SynthAudioProcessor processor(map.getFile().getFullPathName().toStdString());
    if (!writeParameter(processor, "master.level_db", -17.0f))
        return false;

    // Model the original 742-parameter session without any new engine keys.
    auto legacy = processor.getValueTreeState().copyState();
    int modeCount = 0;
    for (const auto& spec : synth::getParameterSpecs())
    {
        if (spec.group != "engine")
            continue;
        ++modeCount;
        auto node = legacy.getChildWithProperty("id", juce::String(spec.id));
        if (!node.isValid() || !writeParameter(processor, spec.id.c_str(), 1.0f))
            return false;
        legacy.removeChild(node, nullptr);
    }
    auto xml = legacy.createXml();
    if (!xml || modeCount == 0 || legacy.getNumChildren() != 742)
        return false;
    juce::MemoryBlock oldState, enabled;
    juce::AudioProcessor::copyXmlToBinary(*xml, oldState);
    processor.getStateInformation(enabled);

    auto checkModes = [&](float expected) {
        for (const auto& spec : synth::getParameterSpecs())
            if (spec.group == "engine" && !parameterMatches(processor, spec.id.c_str(), expected))
                return false;
        return parameterMatches(processor, "master.level_db", -17.0f);
    };
    if (!writeParameter(processor, "master.level_db", -6.0f))
        return false;
    processor.setStateInformation(oldState.getData(), static_cast<int>(oldState.getSize()));
    if (!checkModes(0.0f))
        return false;

    // Host state keeps every switch, including explicit false values.
    juce::MemoryBlock disabled;
    processor.getStateInformation(disabled);
    auto saved = juce::AudioProcessor::getXmlFromBinary(disabled.getData(), static_cast<int>(disabled.getSize()));
    if (!saved)
        return false;
    const auto tree = juce::ValueTree::fromXml(*saved);
    for (const auto& spec : synth::getParameterSpecs())
        if (!tree.getChildWithProperty("id", juce::String(spec.id)).isValid())
            return false;
    processor.setStateInformation(enabled.getData(), static_cast<int>(enabled.getSize()));
    if (!checkModes(1.0f))
        return false;
    processor.setStateInformation(disabled.getData(), static_cast<int>(disabled.getSize()));
    return checkModes(0.0f);
}

bool restoreDiscardsOldMappedControllers()
{
    juce::TemporaryFile map(".json"), preset(".SynthiaPreset");
    SynthAudioProcessor processor(map.getFile().getFullPathName().toStdString());
    processor.prepareToPlay(48000.0, 128);
    juce::String message;
    constexpr auto level = "master.level_db";
    if (!processor.assignMidiController(23, level, message)
        || !writeParameter(processor, level, -24.0f)
        || !processor.savePresetFile(preset.getFile(), "Quiet", message)
        || !processor.loadPresetFile(preset.getFile(), message))
        return false;

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    juce::AudioBuffer<float> buffer(2, 128);
    auto send = [&] {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 23, 127), 0);
        processor.processBlock(buffer, midi);
    };
    auto tick = [] {
        juce::Thread::sleep(35);
        juce::Timer::callPendingTimersSynchronously();
    };
    send();
    processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    tick();
    if (!parameterMatches(processor, level, -24.0f) || processor.getPresetWorkflowSnapshot().dirty)
        return false;
    send();
    tick();
    return parameterMatches(processor, level, 12.0f) && processor.getPresetWorkflowSnapshot().dirty;
}

bool queuedControllerKeepsOriginalTarget()
{
    juce::TemporaryFile map(".json");
    const auto path = map.getFile().getFullPathName().toStdString();
    SynthAudioProcessor first(path), second(path);
    first.prepareToPlay(48000.0, 128);
    juce::String message;
    constexpr auto level = "master.level_db";
    constexpr auto octave = "layer.1.osc.1.octave";
    if (!writeParameter(first, level, -24.0f)
        || !first.assignMidiController(23, octave, message)
        || !first.assignMidiController(24, "macro.motion", message))
        return false;

    juce::AudioBuffer<float> buffer(2, 128);
    auto send = [&] {
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 23, 127), 0);
        first.processBlock(buffer, midi);
    };
    auto tick = [] {
        juce::Thread::sleep(35);
        juce::Timer::callPendingTimersSynchronously();
    };

    send();
    if (!second.assignMidiController(23, level, message)
        || !first.forgetMidiControllerForParameter("macro.motion", message)
        || first.getLearnedMidiController(level) != 23)
        return false;
    tick();
    if (!parameterMatches(first, level, -24.0f) || !parameterMatches(first, octave, 0.0f))
        return false;

    send();
    tick();
    if (!parameterMatches(first, level, 12.0f))
        return false;

    // A local reassignment must also discard the pending event.
    send();
    if (!first.assignMidiController(23, octave, message))
        return false;
    tick();
    if (!parameterMatches(first, octave, 0.0f))
        return false;

    // An unrelated edit must preserve input for a mapping that did not change.
    send();
    if (!first.assignMidiController(24, "macro.motion", message))
        return false;
    tick();
    return parameterMatches(first, octave, 4.0f);
}

bool sharedMidiMapPreservesOtherInstances()
{
    juce::TemporaryFile map(".json");
    const auto path = map.getFile().getFullPathName().toStdString();
    SynthAudioProcessor first(path), second(path);
    juce::String message;
    constexpr auto level = "master.level_db";
    constexpr auto octave = "layer.1.osc.1.octave";
    if (!first.assignMidiController(23, level, message) || !second.assignMidiController(24, octave, message))
        return false;
    {
        SynthAudioProcessor reopened(path);
        if (reopened.getLearnedMidiController(level) != 23 || reopened.getLearnedMidiController(octave) != 24)
            return false;
    }
    if (!first.forgetMidiControllerForParameter(level, message)
        || !second.forgetMidiControllerForParameter(level, message)
        || second.getLearnedMidiController(level) || second.getLearnedMidiController(octave) != 24)
        return false;
    SynthAudioProcessor reopened(path);
    return !reopened.getLearnedMidiController(level) && reopened.getLearnedMidiController(octave) == 24;
}

bool overwriteUpdatesStoredBaseline()
{
    SynthAudioProcessor processor;
    juce::TemporaryFile preset(".SynthiaPreset");
    const auto file = preset.getFile();
    juce::String message;
    constexpr auto octave = "layer.1.osc.1.octave";
    if (!writeParameter(processor, octave, 1.0f)
        || !processor.savePresetFile(file, "Baseline", message)
        || !processor.loadPresetFile(file, message)
        || !writeParameter(processor, octave, 2.0f)
        || !processor.savePresetFile(file, "Baseline", message)
        || processor.getPresetWorkflowSnapshot().dirty
        || !processor.nextProgram(message) || !processor.previousProgram(message)
        || processor.getPresetWorkflowSnapshot().dirty)
        return false;

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    file.deleteFile();
    SynthAudioProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    return parameterMatches(restored, octave, 2.0f) && !restored.getPresetWorkflowSnapshot().dirty
        && writeParameter(restored, octave, 3.0f) && restored.resetCurrentPreset(message)
        && parameterMatches(restored, octave, 2.0f) && !restored.getPresetWorkflowSnapshot().dirty;
}

bool engineSwitchesFollowHost()
{
    SynthAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    if (!editor) return false;
    editor->setVisible(false);
    editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    auto* action = findAccessibleControl(*editor, "Engine modes");
    auto* panel = findAccessibleControl(*editor, "Engine options");
    if (!action || !panel || panel->getComponent().isVisible()) return false;
    auto* trigger = &action->getComponent();
    const auto now = juce::Time::getCurrentTime();
    const juce::Point<float> point { 12.0f, 10.0f };
    trigger->mouseDown({ juce::Desktop::getInstance().getMainMouseSource(), point, juce::ModifierKeys::leftButtonModifier,
                         0, 0, 0, 0, 0, trigger, trigger, now, point, now, 1, false });
    if (!panel->getComponent().isVisible() || trigger->isVisible()) return false;
    int count = 0;
    for (const auto& spec : synth::getParameterSpecs())
    {
        if (!spec.id.starts_with("engine.")) continue;
        auto* handler = findAccessibleControl(panel->getComponent(), spec.name);
        auto* parameter = processor.getValueTreeState().getParameter(spec.id);
        if (!handler || !parameter || handler->getRole() != juce::AccessibilityRole::toggleButton)
            return false;
        auto* button = dynamic_cast<juce::ToggleButton*>(&handler->getComponent());
        if (!button || button->getToggleState() || !parameterMatches(processor, spec.id.c_str(), 0.0f))
            return false;
        AccessibilityGestureRecorder gestures(*parameter);
        button->setToggleState(true, juce::sendNotificationSync);
        if (!gestures.completed(1) || !parameterMatches(processor, spec.id.c_str(), 1.0f)) return false;
        parameter->setValueNotifyingHost(0.0f);
        if (button->getToggleState()) return false;
        ++count;
    }
    return count == 9 && panel->getComponent().keyPressed(juce::KeyPress(juce::KeyPress::escapeKey))
        && !panel->getComponent().isVisible() && trigger->isVisible();
}

bool compactHostBankRoundTrip()
{
    SynthAudioProcessor source;
    juce::String message;
    if (!source.selectProgram(123, message)
        || !writeParameter(source, "master.level_db", -18.0f)
        || !source.selectProgram(124, message)
        || !writeParameter(source, "engine.tracking_filter", 1.0f))
        return false;
    source.changeProgramName(123, "Quiet");
    juce::MemoryBlock state;
    source.getStateInformation(state);
    for (int pass = 0; pass < 2; ++pass)
    {
        SynthAudioProcessor restored;
        restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        if (restored.getCurrentProgram() != 124 || restored.getProgramName(123) != "Quiet"
            || !parameterMatches(restored, "engine.tracking_filter", 1.0f))
            return false;
        restored.getStateInformation(state);
        const auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
        if (xml == nullptr)
            return false;
        const auto entry = juce::ValueTree::fromXml(*xml).getChildWithName("PROGRAM_BANK").getChild(123);
        const auto baseline = entry.getChildWithName("BASELINE").getChild(0);
        if (!baseline.isValid() || entry.getChild(0).getNumChildren() > 50 || baseline.getNumChildren() > 50
            || !restored.selectProgram(123, message)
            || !parameterMatches(restored, "engine.tracking_filter", 0.0f)
            || !parameterMatches(restored, "master.level_db", -18.0f)
            || !restored.resetCurrentPreset(message) || !parameterMatches(restored, "master.level_db", 0.0f))
            return false;
    }
    return true;
}

bool invalidBankBaselinePreservesLiveState()
{
    juce::TemporaryFile bank(".SynthiaBank");
    const auto file = bank.getFile();
    juce::String message;
    constexpr auto level = "master.level_db";
    SynthAudioProcessor processor;
    if (!processor.selectProgram(123, message) || !writeParameter(processor, level, -18.0f)
        || !processor.saveProgramBank(file, true, message))
        return false;

    auto root = juce::JSON::parse(file);
    const auto xml = juce::parseXML(root.getProperty("program_state_xml", {}).toString());
    if (xml == nullptr)
        return false;
    auto tree = juce::ValueTree::fromXml(*xml);
    auto baseline = tree.getChild(123).getChildWithName("BASELINE").getChild(0);
    auto parameter = baseline.getChildWithProperty("id", level);
    if (!parameter.isValid())
        return false;
    parameter.setProperty("value", 999, nullptr);
    root.getDynamicObject()->setProperty("program_state_xml", tree.toXmlString());
    if (!file.replaceWithText(juce::JSON::toString(root))
        || !processor.selectProgram(44, message) || !writeParameter(processor, level, -30.0f))
        return false;
    return !processor.loadProgramBank(file, message) && processor.getCurrentProgram() == 44
        && parameterMatches(processor, level, -30.0f)
        && processor.resetCurrentPreset(message) && parameterMatches(processor, level, 0.0f);
}

bool presetResetPreservesStoredBaseline()
{
    SynthAudioProcessor source;
    juce::String message;
    juce::TemporaryFile temporary(".SynthiaPreset");
    const auto file = temporary.getFile();
    if (!writeParameter(source, "layer.1.osc.1.octave", 2.0f)
        || !source.savePresetFile(file, "Reset Baseline", message)
        || !source.loadPresetFile(file, message)
        || !writeParameter(source, "layer.1.osc.1.octave", 3.0f))
    {
        std::cerr << "Reset fixture preparation failed: " << message << "\n";
        return false;
    }
    auto payload = juce::JSON::parse(file);
    auto* preset = payload.getProperty("preset", {}).getDynamicObject();
    auto* values = preset != nullptr ? preset->getProperty("parameters").getDynamicObject() : nullptr;
    if (values == nullptr)
        return false;
    values->setProperty("layer.1.osc.1.octave", 4.0f);
    if (!file.replaceWithText(juce::JSON::toString(payload))
        || !source.resetCurrentPreset(message) || !parameterMatches(source, "layer.1.osc.1.octave", 2.0f))
    {
        std::cerr << "Reset reread modified preset instead of its stored baseline: " << message << "\n";
        return false;
    }
    if (!writeParameter(source, "layer.1.osc.1.octave", 3.0f) || !source.getPresetWorkflowSnapshot().dirty)
        return false;
    juce::MemoryBlock state;
    source.getStateInformation(state);
    file.deleteFile();
    SynthAudioProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    if (!parameterMatches(restored, "layer.1.osc.1.octave", 3.0f) || !restored.getPresetWorkflowSnapshot().dirty)
    {
        std::cerr << "Host restore lost the edited preset or its dirty baseline.\n";
        return false;
    }
    if (!restored.resetCurrentPreset(message) || !parameterMatches(restored, "layer.1.osc.1.octave", 2.0f)
        || restored.getPresetWorkflowSnapshot().dirty)
    {
        std::cerr << "Reset failed after the preset file was removed: " << message << "\n";
        return false;
    }
    return true;
}

bool longPresetNameRoundTrip()
{
    SynthAudioProcessor source;
    juce::TemporaryFile preset(".SynthiaPreset");
    juce::String message;
    const auto name = juce::String::repeatedString("Long name ", 16) + "End";
    if (!source.selectProgram(275, message)
        || !writeParameter(source, "layer.1.osc.1.octave", 2.0f)
        || !source.savePresetFile(preset.getFile(), name, message)
        || !source.loadPresetFile(preset.getFile(), message))
        return false;
    juce::MemoryBlock state;
    source.getStateInformation(state);
    SynthAudioProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    return restored.getCurrentProgram() == 275 && restored.getCurrentPresetName() == name
        && restored.getProgramName(275) == name.substring(0, 128).trimEnd()
        && parameterMatches(restored, "layer.1.osc.1.octave", 2.0f);
}

bool hostTailCoversRetrigger(double sampleRate)
{
    SynthAudioProcessor processor;
    if (!writeParameter(processor, "voice.mode", 0.0f)
        || !writeParameter(processor, "layer.1.osc.1.waveform", 3.0f)
        || !writeParameter(processor, "layer.1.amp_env.sustain", 1.0f))
        return false;
    processor.prepareToPlay(sampleRate, 512);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    const auto on = juce::MidiMessage::noteOn(1, 60, 0.8f);
    const auto off = juce::MidiMessage::noteOff(1, 60);
    for (const auto releaseMs : { 0.0f, 0.25f, 1.0f, 4.0f })
    {
        for (const auto* id : { "mod_env.release_ms", "mod_env.2.release_ms",
                                "layer.1.amp_env.release_ms", "layer.2.amp_env.release_ms" })
            if (!writeParameter(processor, id, releaseMs))
                return false;

        // Hosts may query before any MIDI. Release the reused voice just one sample into its blend.
        const auto tail = processor.getTailLengthSeconds();
        midi.addEvent(on, 0);
        for (int block = 0; block < 30; ++block)
            processor.processBlock(buffer, midi);
        midi.addEvent(off, 0);
        midi.addEvent(on, 0);
        midi.addEvent(off, 1);
        processor.processBlock(buffer, midi);

        const auto expected = std::max(0.002, static_cast<double>(releaseMs) * 0.001);
        if (!std::isfinite(tail) || std::abs(tail - expected) > 1.0 / sampleRate)
        {
            std::cerr << "Retrigger tail at " << sampleRate << " Hz: " << tail << " s, expected " << expected << " s.\n";
            return false;
        }
        const auto end = 1 + static_cast<int>(std::ceil(tail * sampleRate));
        if (!(buffer.getMagnitude(1, end - 1) > 1.0e-5f
              && buffer.getMagnitude(end, buffer.getNumSamples() - end) <= 1.0e-6f))
            return false;
    }
    return true;
}

bool hostTailIncludesDelayedRelease()
{
    SynthAudioProcessor processor;
    if (!writeParameter(processor, "layer.1.amp_env.release_ms", 500.0f)
        || !writeParameter(processor, "fx.delay_enabled", 1.0f)
        || !writeParameter(processor, "fx.delay_mix", 1.0f)
        || !writeParameter(processor, "fx.delay_feedback", 0.0f)
        || !writeParameter(processor, "fx.delay_time_left_ms", 500.0f)
        || !writeParameter(processor, "fx.delay_time_right_ms", 500.0f)
        || !writeParameter(processor, "global.sync", 0.0f))
        return false;
    processor.prepareToPlay(48000.0, 480);
    juce::AudioBuffer<float> buffer(2, 480);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    for (int block = 0; block < 10; ++block)
        processor.processBlock(buffer, midi);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    auto latePeak = 0.0f;
    for (int block = 0; block < 80; ++block)
    {
        processor.processBlock(buffer, midi);
        if (block >= 60)
            latePeak = std::max(latePeak, buffer.getMagnitude(0, 480));
    }
    const auto tail = processor.getTailLengthSeconds();
    if (!std::isfinite(tail) || tail < 0.999 || !std::isfinite(latePeak) || latePeak <= 1.0e-5f)
    {
        std::cerr << "Delayed release peak after 600 ms: " << latePeak << ", host tail: " << tail << " s.\n";
        return false;
    }
    return true;
}

bool overlappingKeyboardNotes(bool hostFirst, bool overflow)
{
    SynthAudioProcessor processor;
    processor.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    auto process = [&](int blocks) {
        for (int i = 0; i < blocks; ++i)
            processor.processBlock(buffer, midi);
        return processor.getDiagnosticsSnapshot().activeVoices;
    };
    auto send = [&](bool host, bool down) {
        const auto event = down ? juce::MidiMessage::noteOn(1, 60, 0.8f) : juce::MidiMessage::noteOff(1, 60);
        return host ? midi.addEvent(event, 0) : processor.submitUiMidiMessage(event);
    };
    if (!send(hostFirst, true) || process(4) != 1 || !send(!hostFirst, true) || process(4) != 1)
        return false;
    if (overflow)
        for (int i = 0; i < 512; ++i)
            processor.submitUiMidiMessage(juce::MidiMessage::controllerEvent(1, 2, 0));

    // Release the newer source first, then wait past the release envelope.
    if (send(!hostFirst, false) == overflow || process(128) == 0 || buffer.getMagnitude(0, 256) < 1.0e-5f)
        return false;
    if (!send(hostFirst, false) || process(128) != 0)
        return false;

    // A panic must not leave a phantom owner that suppresses the other source.
    if (!send(hostFirst, true) || process(4) == 0)
        return false;
    processor.reset();
    if (process(1) != 0)
        return false;
    return send(!hostFirst, true) && process(4) > 0 && send(!hostFirst, false) && process(128) == 0;
}

bool sharedMonoPriority(int mode, bool hostFirst, bool chord = false)
{
    SynthAudioProcessor processor;
    if (!writeParameter(processor, "voice.mode", static_cast<float>(mode))
        || !writeParameter(processor, "layer.1.osc.1.waveform", 3.0f) // Sine
        || !writeParameter(processor, "layer.1.amp_env.release_ms", 1.0f)
        || !writeParameter(processor, "layer.2.amp_env.release_ms", 1.0f))
        return false;
    // The last output plays the input pitch. D4's first output also owns C4.
    if (chord && (!writeParameter(processor, "chord.enabled", 1.0f)
                  || !writeParameter(processor, "chord.voice_count", 2.0f)
                  || !writeParameter(processor, "chord.voice.1.pitch_semitones", -2.0f)
                  || !writeParameter(processor, "chord.voice.2.enabled", 1.0f)
                  || !writeParameter(processor, "chord.voice.2.pitch_semitones", 0.0f)))
        return false;
    processor.prepareToPlay(48000.0, 480);
    juce::AudioBuffer<float> buffer(2, 480);
    juce::MidiBuffer midi;
    auto step = [&](bool host, int note, bool down, int expected) {
        const auto event = down ? juce::MidiMessage::noteOn(1, note, 0.8f) : juce::MidiMessage::noteOff(1, note);
        if (!(host ? midi.addEvent(event, 0) : processor.submitUiMidiMessage(event)))
            return false;
        // Count positive cycles during 100 ms after the attack settles.
        int cycles = 0;
        float previous = 0.0f;
        for (int block = 0; block < 12; ++block)
        {
            processor.processBlock(buffer, midi);
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const auto value = buffer.getSample(0, i);
                if (block >= 2 && previous <= 0.0f && value > 0.0f)
                    ++cycles;
                previous = value;
            }
        }
        if (expected == 0)
            return cycles == 0 && processor.getDiagnosticsSnapshot().activeVoices == 0;
        const auto frequency = juce::MidiMessage::getMidiNoteInHertz(expected);
        if (std::abs(cycles - frequency / 10.0) > 1.0)
        {
            std::cerr << "Expected MIDI note " << expected << ", heard " << cycles << " cycles in 100 ms.\n";
            return false;
        }
        return true;
    };

    for (bool newestFirst : { true, false })
    {
        if (!step(hostFirst, 60, true, 60) || !step(true, 62, true, 62)
            || !step(!hostFirst, 60, true, 60))
            return false;
        // Removing the newest C4 exposes D4, then the older C4. Removing the
        // older C4 first leaves the newer C4 ahead of D4.
        if (newestFirst)
        {
            if (!step(!hostFirst, 60, false, 62) || !step(true, 62, false, 60) || !step(hostFirst, 60, false, 0))
                return false;
        }
        else if (!step(hostFirst, 60, false, 60) || !step(!hostFirst, 60, false, 62) || !step(true, 62, false, 0))
            return false;
    }
    return true;
}

enum class ChordFixture { off, unison, overlapping };

bool sharedNoteAfterSteal(bool hostFirst, ChordFixture chord)
{
    SynthAudioProcessor processor;
    const auto overlapping = chord == ChordFixture::overlapping;
    const auto voiceCount = overlapping ? 2 : 1;
    const auto stealingKey = overlapping ? 67 : 62;
    if (!writeParameter(processor, "voice.mode", 2.0f)
        || !writeParameter(processor, "voice.polyphony", static_cast<float>(voiceCount))
        || !writeParameter(processor, "chord.enabled", chord == ChordFixture::off ? 0.0f : 1.0f))
        return false;
    if (overlapping && (!writeParameter(processor, "chord.voice_count", 2.0f)
                        || !writeParameter(processor, "chord.voice.1.pitch_semitones", 5.0f)
                        || !writeParameter(processor, "chord.voice.2.enabled", 1.0f)
                        || !writeParameter(processor, "chord.voice.2.pitch_semitones", 12.0f)))
        return false;
    processor.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    auto send = [&](bool host, int note, bool down) {
        const auto event = down ? juce::MidiMessage::noteOn(1, note, 0.8f) : juce::MidiMessage::noteOff(1, note);
        return host ? midi.addEvent(event, 0) : processor.submitUiMidiMessage(event);
    };
    auto voices = [&](int blocks) {
        for (int i = 0; i < blocks; ++i)
            processor.processBlock(buffer, midi);
        return processor.getDiagnosticsSnapshot().activeVoices;
    };

    // D4 steals the only voice. With the transposed chord, C4 plays F4/C5 and
    // G4 plays C5/G5, stealing F4 while the common C5 remains owned by C4.
    if (!send(hostFirst, 60, true) || voices(4) != voiceCount
        || !send(!hostFirst, stealingKey, true) || voices(4) != voiceCount
        || !send(!hostFirst, stealingKey, false) || voices(128) != voiceCount - 1)
        return false;
    if (!send(!hostFirst, 60, true) || voices(4) != voiceCount || buffer.getMagnitude(0, 256) < 1.0e-5f)
    {
        std::cerr << "Second owner failed to sound the stolen C4.\n";
        return false;
    }
    return send(hostFirst, 60, false) && voices(128) == voiceCount && send(!hostFirst, 60, false) && voices(128) == 0;
}

bool recoverKeyboardArpLatch(bool overflow)
{
    SynthAudioProcessor processor;
    if (!writeParameter(processor, "arp.enabled", 1.0f)
        || !writeParameter(processor, "arp.hold", 1.0f)
        || !writeParameter(processor, "arp.mode", 9.0f) // StepChord sounds every latched pitch together.
        || !writeParameter(processor, "arp.time_ms", 50.0f)
        || !writeParameter(processor, "arp.gate", 0.5f)
        || !writeParameter(processor, "global.sync", 0.0f)
        || !writeParameter(processor, "layer.1.amp_env.release_ms", 1.0f)
        || !writeParameter(processor, "layer.2.amp_env.release_ms", 1.0f))
        return false;
    processor.prepareToPlay(48000.0, 240);
    juce::AudioBuffer<float> buffer(2, 240);
    juce::MidiBuffer midi;
    auto peakVoices = [&] {
        int peak = 0;
        for (int block = 0; block < 30; ++block)
        {
            processor.processBlock(buffer, midi);
            if (block >= 10)
                peak = std::max(peak, processor.getDiagnosticsSnapshot().activeVoices);
        }
        return peak;
    };

    auto recover = [&](int note) {
        if (!overflow)
            return processor.submitUiMidiMessage(juce::MidiMessage::allSoundOff(1));
        for (int i = 0; i < 512; ++i)
            processor.submitUiMidiMessage(juce::MidiMessage::controllerEvent(1, 2, 0));
        return !processor.submitUiMidiMessage(juce::MidiMessage::noteOff(1, note));
    };

    // Recover a released keyboard C4 and a held G4 while host D4 is held and E4 latched.
    midi.addEvent(juce::MidiMessage::noteOn(1, 62, 0.8f), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 64, 0.8f), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 64), 120);
    if (!processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 60, 0.8f))
        || !processor.submitUiMidiMessage(juce::MidiMessage::noteOff(1, 60))
        || !processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 67, 0.8f))
        || peakVoices() != 4 || !recover(67))
        return false;
    const auto remaining = peakVoices();
    if (remaining != 2)
    {
        std::cerr << "Expected only the two host pitches after keyboard recovery, got " << remaining << "\n";
        return false;
    }
    // Sharing E4 must neither add a third pitch nor let recovery erase the host latch.
    if (!processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 64, 0.8f))
        || peakVoices() != 2 || !recover(64) || peakVoices() != 2
        || !writeParameter(processor, "arp.hold", 0.0f) || peakVoices() != 1)
        return false;
    midi.addEvent(juce::MidiMessage::noteOff(1, 62), 0);
    // Cycling Hold must discard the old host latch before the keyboard reuses E4.
    if (peakVoices() != 0 || !writeParameter(processor, "arp.hold", 1.0f)
        || !processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 64, 0.8f))
        || peakVoices() != 1 || !recover(64) || peakVoices() != 0)
        return false;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 120);
    if (peakVoices() != 1)
        return false;
    processor.reset();
    return peakVoices() == 0 && processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 60, 0.8f))
        && peakVoices() == 1 && recover(60) && peakVoices() == 0;
}

bool transportReleasesLatchedArp(bool stop)
{
    struct PlayHead final : juce::AudioPlayHead
    {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    } head;
    SynthAudioProcessor processor;
    processor.setPlayHead(&head);
    if (!writeParameter(processor, "arp.enabled", 1.0f)
        || !writeParameter(processor, "arp.hold", 1.0f)
        || !writeParameter(processor, "arp.time_ms", 50.0f)
        || !writeParameter(processor, "global.sync", 0.0f))
        return false;
    processor.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    int sample = 0;
    auto render = [&] {
        head.position.setTimeInSamples(sample);
        processor.processBlock(buffer, midi);
        if (head.position.getIsPlaying())
            sample += buffer.getNumSamples();
        return buffer.getMagnitude(0, buffer.getNumSamples());
    };
    auto latch = [&] {
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        midi.addEvent(juce::MidiMessage::noteOff(1, 60), 128);
        for (int i = 0; i < 128; ++i)
            render();
        return render() > 1.0e-5f;
    };
    head.position.setIsPlaying(true);
    if (!processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 67, 0.8f))
        || !processor.submitUiMidiMessage(juce::MidiMessage::noteOff(1, 67)) || !latch())
        return false;
    if (stop)
        head.position.setIsPlaying(false);
    else
        sample += 48000;
    for (int i = 0; i < 128; ++i)
        render();
    for (int i = 0; i < 24; ++i)
        if (render() > 1.0e-6f)
            return false;
    return latch(); // Auditions still work with the transport parked.
}

bool editorClosePreservesHostAudio()
{
    SynthAudioProcessor processor;
    processor.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> buffer(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    processor.processBlock(buffer, midi);
    midi.clear();
    for (int block = 0; block < 8; ++block)
        processor.processBlock(buffer, midi);
    const auto eventsBefore = processor.getDiagnosticsSnapshot().midiEvents;
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
        if (editor == nullptr)
            return false;
        // Press the same C4 as the host and close without a mouse-up.
        auto* surface = editor->getChildComponent(0);
        if (surface == nullptr)
            return false;
        const juce::Point<float> key { 449.0f, 574.0f };
        const auto now = juce::Time::getCurrentTime();
        surface->mouseDown({ juce::Desktop::getInstance().getMainMouseSource(), key, juce::ModifierKeys::leftButtonModifier,
                             0, 0, 0, 0, 0, surface, surface, now, key, now, 1, false });
        processor.processBlock(buffer, midi);
    }
    for (int block = 0; block < 256; ++block)
        processor.processBlock(buffer, midi);
    if (processor.getDiagnosticsSnapshot().midiEvents != eventsBefore + 2
        || processor.getDiagnosticsSnapshot().activeVoices == 0 || buffer.getMagnitude(0, buffer.getNumSamples()) <= 1.0e-4f)
        return false;
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    for (int block = 0; block < 256; ++block)
        processor.processBlock(buffer, midi);
    return processor.getDiagnosticsSnapshot().activeVoices == 0;
}

bool idlePeriodsPreserveArpScheduler()
{
    SynthAudioProcessor processor;
    if (!writeParameter(processor, "arp.enabled", 1.0f)
        || !writeParameter(processor, "global.sync", 0.0f)
        || !writeParameter(processor, "arp.time_ms", 6000.0f)
        || !writeParameter(processor, "arp.gate", 0.05f)
        || !writeParameter(processor, "layer.1.amp_env.release_ms", 1.0f))
        return false;
    processor.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> buffer(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    processor.processBlock(buffer, midi);
    midi.clear();
    auto observedSilence = false;
    auto restarted = false;
    for (int block = 1; block < 2500; ++block)
    {
        processor.processBlock(buffer, midi);
        const auto active = processor.getDiagnosticsSnapshot().activeVoices;
        if (block > 200 && active == 0)
            observedSilence = true;
        if (observedSilence && block >= 2250 && active > 0 && buffer.getMagnitude(0, buffer.getNumSamples()) > 1.0e-4f)
            restarted = true;
    }
    processor.releaseResources();
    return observedSilence && restarted;
}

bool wheelCoalescingPreservesTerminalValues()
{
    SynthAudioProcessor processor;
    processor.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> buffer(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 0);
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, 127), 0);
    processor.processBlock(buffer, midi);
    midi.clear();
    for (int event = 0; event < 2048; ++event)
        processor.submitUiMidiMessage(juce::MidiMessage::controllerEvent(1, 2, event % 128));
    if (processor.submitUiMidiMessage(juce::MidiMessage::controllerEvent(1, 2, 0)))
        return false;
    for (int event = 0; event < 2048; ++event)
        if (!processor.submitUiMidiMessage(juce::MidiMessage::pitchWheel(1, event % 16384))
            || !processor.submitUiMidiMessage(juce::MidiMessage::controllerEvent(1, 1, event % 128)))
            return false;
    if (!processor.submitUiMidiMessage(juce::MidiMessage::pitchWheel(1, 8192))
        || !processor.submitUiMidiMessage(juce::MidiMessage::controllerEvent(1, 1, 0)))
        return false;
    processor.processBlock(buffer, midi);
    const auto snapshot = processor.getUiVisualSnapshot();
    processor.releaseResources();
    return synth::exactlyEqual(snapshot.pitchBend, 0.0f) && synth::exactlyEqual(snapshot.modWheel, 0.0f);
}

bool freeLfoAdvancesAcrossSilentCallbacks()
{
    const auto& destinations = synth::modulationDestinationCatalog();
    const auto pitch = std::find_if(destinations.begin(), destinations.end(), [](const auto& destination) {
        return destination.id == "layer.1.osc.1.note";
    });
    if (pitch == destinations.end())
        return false;
    const auto selection = static_cast<float>(std::distance(destinations.begin(), pitch) + 1);
    const auto configure = [selection](SynthAudioProcessor& processor, bool free, bool second) {
        const std::string lfoPrefix = second ? "lfo.2." : "lfo.";
        const std::string routePrefix = second ? "transmod.4.route.1." : "transmod.3.route.1.";
        return writeParameter(processor, (lfoPrefix + "free").c_str(), free ? 1.0f : 0.0f)
            && writeParameter(processor, "global.sync", 0.0f)
            && writeParameter(processor, (lfoPrefix + "shape").c_str(), 0.0f)
            && writeParameter(processor, (lfoPrefix + "rate_hz").c_str(), 2.0f)
            && writeParameter(processor, (lfoPrefix + "phase_degrees").c_str(), 0.0f)
            && writeParameter(processor, (routePrefix + "destination").c_str(), selection)
            && writeParameter(processor, (routePrefix + "amount").c_str(), 0.25f);
    };
    SynthAudioProcessor silent, continuous;
    if (!configure(silent, true, false) || !configure(continuous, true, false))
        return false;
    silent.prepareToPlay(48000.0, 128);
    continuous.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> silentAudio(2, 128), continuousAudio(2, 128);
    juce::MidiBuffer silentMidi, continuousMidi;
    continuousMidi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    for (int block = 0; block < 100; ++block)
    {
        silent.processBlock(silentAudio, silentMidi);
        continuous.processBlock(continuousAudio, continuousMidi);
        continuousMidi.clear();
    }
    silentMidi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    silent.processBlock(silentAudio, silentMidi);
    continuous.processBlock(continuousAudio, continuousMidi);
    const auto silentPhase = silent.getUiVisualSnapshot().lfoPhase;
    const auto continuousPhase = continuous.getUiVisualSnapshot().lfoPhase;
    constexpr auto twoSamplePhaseTolerance = 2.0f * 2.0f / 48000.0f;
    if (std::abs(silentPhase - continuousPhase) > twoSamplePhaseTolerance || silentPhase < 0.5f || silentPhase > 0.6f)
    {
        std::cerr << "FREE LFO silent phase " << silentPhase << " continuous phase " << continuousPhase << "\n";
        return false;
    }
    if (!writeParameter(silent, "lfo.rate_hz", 3.0f) || !writeParameter(continuous, "lfo.rate_hz", 3.0f))
        return false;
    for (int block = 0; block < 50; ++block)
    {
        silentMidi.clear();
        silent.processBlock(silentAudio, silentMidi);
        continuous.processBlock(continuousAudio, continuousMidi);
    }
    const auto editedSilent = silent.getUiVisualSnapshot().lfoPhase;
    const auto editedContinuous = continuous.getUiVisualSnapshot().lfoPhase;
    if (std::abs(editedSilent - editedContinuous) > 2.0f * 3.0f / 48000.0f || editedSilent < 0.9f || editedSilent > 0.98f)
        return false;
    silent.releaseResources();
    continuous.releaseResources();

    for (const auto second : { false, true })
        for (const auto free : { false, true })
        {
            SynthAudioProcessor gap, immediate;
            if (!configure(gap, free, second) || !configure(immediate, free, second))
                return false;
            gap.prepareToPlay(48000.0, 128);
            immediate.prepareToPlay(48000.0, 128);
            juce::AudioBuffer<float> gapAudio(2, 128), immediateAudio(2, 128);
            juce::MidiBuffer midi;
            for (int block = 0; block < 100; ++block)
            {
                if (block == 50)
                {
                    const auto rateId = second ? "lfo.2.rate_hz" : "lfo.rate_hz";
                    if (!writeParameter(gap, rateId, 3.0f) || !writeParameter(immediate, rateId, 3.0f))
                        return false;
                }
                gap.processBlock(gapAudio, midi);
            }
            if (free && !second)
            {
                const auto idlePhase = gap.getUiVisualSnapshot().lfoPhase;
                constexpr auto expectedIdlePhase = (6400.0f * 2.0f + 6400.0f * 3.0f) / 48000.0f;
                if (std::abs(idlePhase - expectedIdlePhase) > 2.0f * 3.0f / 48000.0f)
                {
                    std::cerr << "FREE LFO ignored an idle rate edit: phase " << idlePhase << "\n";
                    return false;
                }
            }
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
            gap.processBlock(gapAudio, midi);
            midi.clear();
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
            immediate.processBlock(immediateAudio, midi);
            auto maximum = 0.0f;
            for (int channel = 0; channel < 2; ++channel)
                for (int sample = 0; sample < 128; ++sample)
                    maximum = std::max(maximum, std::abs(gapAudio.getSample(channel, sample) - immediateAudio.getSample(channel, sample)));
            gap.releaseResources();
            immediate.releaseResources();
            if ((!free && maximum > 1.0e-7f) || (free && maximum <= 1.0e-4f))
            {
                std::cerr << "LFO note-reset comparison second=" << second << " free=" << free << " max difference=" << maximum << "\n";
                return false;
            }
        }
    return true;
}

bool uiMidiQueue()
{
    SynthAudioProcessor processor;
    processor.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> buffer(2, 128);
    juce::MidiBuffer hostMidi;
    if (!processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 60, 1.0f)))
        return false;
    auto maximum = 0.0f;
    for (int block = 0; block < 32; ++block)
    {
        buffer.clear();
        processor.processBlock(buffer, hostMidi);
        maximum = std::max(maximum, buffer.getMagnitude(0, buffer.getNumSamples()));
    }
    if (maximum <= 1.0e-4f || processor.getDiagnosticsSnapshot().activeVoices < 1)
        return false;
    if (!processor.submitUiMidiMessage(juce::MidiMessage::noteOff(1, 60)))
        return false;
    for (int block = 0; block < 512; ++block)
    {
        buffer.clear();
        processor.processBlock(buffer, hostMidi);
    }
    if (processor.getDiagnosticsSnapshot().activeVoices != 0)
        return false;

    // Fixed storage must reject overflow instead of allocating or dropping silently.
    auto accepted = 0;
    for (int event = 0; event < 2048; ++event)
        accepted += processor.submitUiMidiMessage(juce::MidiMessage::controllerEvent(1, 2, event % 128)) ? 1 : 0;
    if (accepted == 0 || accepted >= 2048)
        return false;
    buffer.clear();
    processor.processBlock(buffer, hostMidi);
    // Recovery must release the keyboard voice through the envelope, preserving tails.
    if (!writeParameter(processor, "layer.1.amp_env.release_ms", 10.0f)
        || !writeParameter(processor, "layer.2.amp_env.release_ms", 10.0f))
        return false;
    const auto resumed = processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 64, 0.8f));
    buffer.clear();
    processor.processBlock(buffer, hostMidi);
    for (int event = 0; event < 2048; ++event)
        processor.submitUiMidiMessage(juce::MidiMessage::noteOn(1, 64, 0.8f));
    const auto releaseRejected = !processor.submitUiMidiMessage(juce::MidiMessage::noteOff(1, 64));
    buffer.clear();
    processor.processBlock(buffer, hostMidi);
    if (processor.getDiagnosticsSnapshot().activeVoices == 0)
        return false;
    for (int block = 0; block < 4; ++block)
        processor.processBlock(buffer, hostMidi);
    const auto noStuckNotes = processor.getDiagnosticsSnapshot().activeVoices == 0;
    processor.releaseResources();
    return resumed && releaseRejected && noStuckNotes;
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI initialise;
    auto passed = true;
    auto check = [&](bool result, const char* label) {
        if (!result)
        {
            std::cerr << "Failed: " << label << "\n";
            passed = false;
        }
    };
    check(sharedMonoPriority(0, true), "Mono priority with host first");
    check(sharedMonoPriority(0, false), "Mono priority with keyboard first");
    check(sharedMonoPriority(1, true), "MonoLegato priority with host first");
    check(sharedMonoPriority(1, false), "MonoLegato priority with keyboard first");
    check(sharedMonoPriority(3, true), "Unison priority with host first");
    check(sharedMonoPriority(3, false), "Unison priority with keyboard first");
    check(sharedMonoPriority(0, true, true), "Mono priority with overlapping chords");
    check(sharedMonoPriority(1, false, true), "MonoLegato priority with overlapping chords");
    check(sharedNoteAfterSteal(false, ChordFixture::off), "host reclaims stolen keyboard pitch");
    check(sharedNoteAfterSteal(true, ChordFixture::off), "keyboard reclaims stolen host pitch");
    check(sharedNoteAfterSteal(false, ChordFixture::unison), "host reclaims stolen keyboard unison chord");
    check(sharedNoteAfterSteal(true, ChordFixture::unison), "keyboard reclaims stolen host unison chord");
    check(sharedNoteAfterSteal(false, ChordFixture::overlapping), "host recovers missing chord output");
    check(sharedNoteAfterSteal(true, ChordFixture::overlapping), "keyboard recovers missing chord output");
    check(recoverKeyboardArpLatch(false), "keyboard all-sound-off preserves host arp pitches");
    check(recoverKeyboardArpLatch(true), "keyboard overflow preserves host arp pitches");
    check(rejectedOverwritePreservesPreset(), "rejected overwrite preserves preset bytes and reloadability");
    check(engineModeStateRecall(), "engine mode host state migration and recall");
    check(restoreDiscardsOldMappedControllers(), "restore cancels stale CC while accepting fresh input");
    check(queuedControllerKeepsOriginalTarget(), "queued CC cannot move to a new MIDI target");
    check(engineSwitchesFollowHost(), "engine switches reflect host updates and send a single gesture");
    check(sharedMidiMapPreservesOtherInstances(), "MIDI Learn and Forget preserve other instances' mappings");
    check(overwriteUpdatesStoredBaseline(), "saved baseline survives navigation, host restore and Reset");
    check(compactHostBankRoundTrip(), "compact host bank preserves values, defaults and Reset");
    check(invalidBankBaselinePreservesLiveState(), "malformed bank baseline preserves live program and Reset");
    check(longPresetNameRoundTrip(), "round-trip long preset display name through host state");
    for (const auto rate : { 44100.0, 48000.0, 96000.0 })
        check(hostTailCoversRetrigger(rate), "host tail covers the retrigger blend and envelope release");
    check(hostTailIncludesDelayedRelease(), "host tail covers the delayed release");
    check(overlappingKeyboardNotes(true, false), "keyboard release preserves the host note");
    check(overlappingKeyboardNotes(false, false), "host release preserves the keyboard note");
    check(overlappingKeyboardNotes(true, true), "keyboard overflow preserves the host note");
    check(editorRestartsAudition(), "editor restarts a stopped, reset or closed audition");
    check(auditionLifecycle(), "audition is bounded, cancellable and independent of host MIDI");
    check(browseOwnedFiles(), "library filters, favorites, explicit loading and self-contained recall");
    check(editorClosePreservesHostAudio(), "editor close preserves the host note");
    check(transportReleasesLatchedArp(true), "transport stop clears held arp");
    check(transportReleasesLatchedArp(false), "transport seek clears held arp");
    if (!passed)
        return 1;
    if (!programPersistence())
    {
        std::cerr << "Program boundary, copy/paste, host-state and bank-file persistence failed.\n";
        return 1;
    }
    if (!presetResetPreservesStoredBaseline())
    {
        std::cerr << "Stored preset baseline/dirty restore contract failed.\n";
        return 1;
    }
    if (!idlePeriodsPreserveArpScheduler())
    {
        std::cerr << "The arpeggiator stopped scheduling after an idle interval.\n";
        return 1;
    }
    if (!wheelCoalescingPreservesTerminalValues())
    {
        std::cerr << "Full MIDI queue lost the final pitch/mod wheel values.\n";
        return 1;
    }
    if (!freeLfoAdvancesAcrossSilentCallbacks())
    {
        std::cerr << "FREE LFO stopped advancing during silent processor callbacks.\n";
        return 1;
    }
    if (!uiMidiQueue())
    {
        std::cerr << "UI MIDI note lifecycle or bounded queue overflow behavior failed.\n";
        return 1;
    }
    if (!editorAccessibilityOperatesNativeControls())
    {
        std::cerr << "Editor accessibility roles, parameter gestures or Part B action failed.\n";
        return 1;
    }
    std::cout << "Native processor persistence and UI MIDI checks passed.\n";
    return 0;
}
