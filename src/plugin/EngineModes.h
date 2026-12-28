#pragma once

#include "PluginProcessor.h"

#include <array>
#include <memory>

class EngineModes final : public juce::Component
{
public:
    explicit EngineModes(SynthAudioProcessor& owner)
    {
        setTitle("Engine options");
        setOpaque(true);
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        for (size_t i = 0; i < options.size(); ++i)
        {
            auto& button = switches[i];
            const auto& option = options[i];
            const auto* spec = synth::findParameterSpec(option.id);
            jassert(spec != nullptr);
            if (spec == nullptr) continue;
            button.setButtonText(spec->name);
            button.setTitle(spec->name);
            button.setDescription(option.help);
            button.setColour(juce::ToggleButton::textColourId, juce::Colour(0xfff1f5f6));
            button.setColour(juce::ToggleButton::tickColourId, juce::Colour(0xffefbf6d));
            button.setColour(juce::ToggleButton::tickDisabledColourId, juce::Colour(0xff8fabb8));
            button.setBounds(cell(i).reduced(12, 0).withTrimmedTop(8).withHeight(38));
            addAndMakeVisible(button);
            attachments[i] = std::make_unique<Attachment>(owner.getValueTreeState(), option.id, button);
        }
        done.setTitle("Close engine options");
        done.setBounds(782, 20, 102, 34);
        done.onClick = [this] { onClose(); };
        addAndMakeVisible(done);
    }

    std::function<void()> onClose;
    void open()
    {
        setVisible(true);
        toFront(false);
        if (isShowing()) switches.front().grabKeyboardFocus();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key != juce::KeyPress::escapeKey) return false;
        onClose();
        return true;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff1a2024));
        g.setColour(juce::Colour(0xffedf4f6));
        g.setFont(juce::FontOptions(25.0f, juce::Font::bold));
        g.drawText("Engine options", 24, 16, 300, 38, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(16.0f));
        g.setColour(juce::Colour(0xffc4d3d9));
        g.drawText("These settings save with the program. All nine start off in older presets.",
                   25, 53, 850, 26, juce::Justification::centredLeft);

        const char* sections[] { "Tone", "Motion and drive", "Space" };
        for (size_t i = 0; i < options.size(); ++i)
        {
            const auto bounds = cell(i);
            if (i % 3 == 0)
            {
                g.setColour(juce::Colour(0xffa8ddee));
                g.setFont(juce::FontOptions(18.0f, juce::Font::bold));
                g.drawText(sections[i / 3], bounds.getX(), 93, bounds.getWidth(), 28, juce::Justification::centredLeft);
            }
            g.setColour(juce::Colour(0xff29363d));
            g.fillRoundedRectangle(bounds.toFloat(), 6.0f);
            g.setFont(juce::FontOptions(15.0f));
            g.setColour(juce::Colour(0xffc4d3d9));
            g.drawFittedText(options[i].help, bounds.reduced(17, 0).withTrimmedTop(48).withTrimmedBottom(8),
                             juce::Justification::topLeft, 3, 1.0f);
        }
        g.setColour(juce::Colour(0xffefbf6d));
        g.drawText("Choose modes before playing. Switching during a note can cause a click or cut an effect tail.",
                   25, 535, 856, 32, juce::Justification::centredLeft);
    }

private:
    struct Option { const char* id; const char* help; };
    static constexpr std::array<Option, 9> options {{
        { "engine.fourier_waves", "Limit upper harmonics on saw and pulse waves as the pitch rises." },
        { "engine.spread_unison", "Spread oscillator copies across a shared pitch and stereo range." },
        { "engine.tracking_filter", "Keep filter resonance closer to the note as cutoff and drive change." },
        { "engine.curved_envelopes", "Shape attack, decay and release with curves on the next trigger." },
        { "engine.rounded_glide", "Ease into and out of each pitch slide without changing its duration." },
        { "engine.progressive_distortion", "Make drive changes more gradual when distortion is enabled." },
        { "engine.static_chorus", "Hold chorus depth at zero while keeping delay and feedback." },
        { "engine.diffuse_delay", "Soften the echoes with extra diffusion as you raise Smear." },
        { "engine.matrix_room", "Add early reflections and mix the reverb paths together." }
    }};

    static juce::Rectangle<int> cell(size_t i)
    {
        return { 24 + 290 * static_cast<int>(i / 3), 131 + 132 * static_cast<int>(i % 3), 278, 120 };
    }

    using Attachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::array<juce::ToggleButton, options.size()> switches;
    std::array<std::unique_ptr<Attachment>, options.size()> attachments;
    juce::TextButton done { "Close" };
};
