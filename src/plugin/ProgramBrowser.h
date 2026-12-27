#pragma once

#include "PluginProcessor.h"

#include <array>
#include <functional>

// Browse the existing host bank. Only selecting a program changes processor state.
class ProgramBrowser final : public juce::Component
{
public:
    explicit ProgramBrowser(SynthAudioProcessor& processor) : owner(processor)
    {
        setTitle("Bank programs");
        setOpaque(true);
        setWantsKeyboardFocus(true);
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        setup(done, "Close", { 794, 10, 98, 32 });
        done.onClick = [this] { close(); };
        for (int i = 0; i < pageCount; ++i)
        {
            auto& button = pages[static_cast<std::size_t>(i)];
            const auto first = i * pageSize;
            setup(button, number(first) + " - " + number(first + pageSize - 1),
                  { 16 + i * 110, 545, 106, 32 });
            button.onClick = [this, i] { showPage(i); };
        }
        for (int i = 0; i < pageSize; ++i)
        {
            auto& button = entries[static_cast<std::size_t>(i)];
            setup(button, {}, { 16 + (i / 16) * 220, 56 + (i % 16) * 30, 216, 28 });
            button.onClick = [this, i] { select(page * pageSize + i); };
        }
    }

    std::function<void()> onClose;

    void open()
    {
        error.clear();
        showPage(owner.getCurrentProgram() / pageSize);
        setVisible(true);
        toFront(false);
        if (isShowing()) grabKeyboardFocus();
    }

    void refresh()
    {
        if (!isVisible()) return;
        const auto current = owner.getCurrentProgram();
        if (selected != current)
        {
            error.clear();
            showPage(current / pageSize);
        }
        else if (++ticks >= 12)
        {
            // Also pick up host renames and bank restores at the same index.
            showPage(page);
        }
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey || key == juce::KeyPress::returnKey) close();
        else if (key == juce::KeyPress::pageUpKey) showPage((page + pageCount - 1) % pageCount);
        else if (key == juce::KeyPress::pageDownKey) showPage((page + 1) % pageCount);
        else if (key == juce::KeyPress::upKey || key == juce::KeyPress::leftKey) step(-1);
        else if (key == juce::KeyPress::downKey || key == juce::KeyPress::rightKey) step(1);
        else return false;
        return true;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff1a2024));
        g.setFont(juce::FontOptions(19.0f));
        g.setColour(juce::Colour(0xffa8ddee));
        g.drawText("PRESETS", 18, 8, 118, 36, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(16.0f));
        g.setColour(juce::Colour(0xffefbf6d));
        g.drawText(error.isEmpty() ? selection : error, 140, 8, 640, 36, juce::Justification::centredLeft);
    }

private:
    static constexpr int pageSize = 64;
    static constexpr int pageCount = SynthAudioProcessor::programCount / pageSize;
    static_assert(pageCount * pageSize == SynthAudioProcessor::programCount);
    static juce::String number(int index) { return juce::String(index + 1).paddedLeft('0', 3); }

    void setup(juce::TextButton& button, const juce::String& name, juce::Rectangle<int> area)
    {
        button.setTitle(name);
        button.setButtonText(name);
        button.setBounds(area);
        button.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff303d44));
        button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff246783));
        button.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffedf4f6));
        button.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
        addAndMakeVisible(button);
    }

    void showPage(int index)
    {
        page = index;
        ticks = 0;
        selected = owner.getCurrentProgram();
        selection = number(selected) + "   " + owner.getProgramName(selected);
        for (int i = 0; i < pageCount; ++i)
            pages[static_cast<std::size_t>(i)].setToggleState(page == i, juce::dontSendNotification);
        for (int i = 0; i < pageSize; ++i)
        {
            const auto slot = page * pageSize + i;
            auto& button = entries[static_cast<std::size_t>(i)];
            const auto name = number(slot) + "   " + owner.getProgramName(slot);
            if (button.getButtonText() != name)
            {
                button.setButtonText(name);
                button.setTitle(name);
                button.setTooltip(name);
            }
            button.setToggleState(selected == slot, juce::dontSendNotification);
        }
        repaint();
    }

    void close()
    {
        setVisible(false);
        if (onClose) onClose();
    }

    void step(int direction)
    {
        const auto first = page * pageSize;
        const auto current = owner.getCurrentProgram();
        if (current < first || current >= first + pageSize)
            select(direction > 0 ? first : first + pageSize - 1);
        else
            select((current + direction + owner.getNumPrograms()) % owner.getNumPrograms());
    }

    void select(int slot)
    {
        juce::String message;
        if (owner.selectProgram(slot, message))
        {
            error.clear();
            showPage(slot / pageSize);
        }
        else
        {
            error = message;
            repaint();
        }
    }

    SynthAudioProcessor& owner;
    juce::TextButton done;
    std::array<juce::TextButton, pageCount> pages;
    std::array<juce::TextButton, pageSize> entries;
    int selected = -1, page = 0, ticks = 0;
    juce::String selection, error;
};
