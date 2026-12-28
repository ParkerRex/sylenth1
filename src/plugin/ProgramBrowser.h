#pragma once

#include "PresetLibrary.h"

#include <array>
#include <functional>

// Browse the existing host bank. Only selecting a program changes processor state.
class ProgramBrowser final : public juce::Component
{
public:
    explicit ProgramBrowser(SynthAudioProcessor& processor, PresetLibrary::Paths paths = {})
        : owner(processor), library(owner, paths), favoritesFile(std::move(paths.favorites))
    {
        setTitle("Bank programs");
        setOpaque(true);
        setWantsKeyboardFocus(true);
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        setup(listen, "Audition", { 339, 10, 100, 32 });
        listen.onClick = [this] {
            previewTicks = 0;
            if (owner.isAuditioning()) owner.stopAudition();
            else if (!owner.startAudition()) error = "Check host audio";
            else error.clear();
            updateListen();
            repaint();
        };
        setup(favorite, "Favorite", { 446, 10, 98, 32 });
        favorite.onClick = [this] { toggleFavorite(); };
        setup(jump, "Next favorite", { 550, 10, 122, 32 });
        jump.onClick = [this] {
            for (int i = 1; i <= owner.getNumPrograms(); ++i)
            {
                const auto slot = (selected + i) % owner.getNumPrograms();
                if (isFavorite(slot)) { select(slot); return; }
            }
            error = "No bank favorites";
            repaint();
        };
        setup(files, "Library", { 680, 10, 104, 32 });
        files.onClick = [this] { showFiles(true); };
        library.setBounds(0, 0, 908, 591);
        library.onClose = [this] { close(); };
        library.onBack = [this] { showFiles(false); };
        addChildComponent(library);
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

    ~ProgramBrowser() override { owner.stopAudition(); }
    void visibilityChanged() override { if (!isVisible()) owner.stopAudition(); }
    std::function<void()> onClose;

    void open()
    {
        previewTicks = 0;
        updateListen();
        favorites = synth::readFavoritePresetKeys(favoritesFile);
        error.clear();
        showPage(owner.getCurrentProgram() / pageSize);
        setVisible(true);
        toFront(false);
        if (isShowing()) grabKeyboardFocus();
    }

    void refresh()
    {
        if (!isVisible()) return;
        if (!owner.isAuditioning()) previewTicks = 0;
        else if (++previewTicks > 36) owner.stopAudition(); // Host suspended without audio callbacks.
        if (library.isVisible()) { library.refresh(); return; }
        if (owner.isAuditioning() != listen.getToggleState()) updateListen();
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
        if (library.isVisible()) return false;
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
        g.drawText(error.isEmpty() ? selection : error, 140, 8, 191, 36, juce::Justification::centredLeft);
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

    std::string favoriteKey(int slot) const
    {
        return "program-" + std::to_string(slot) + "-" + owner.getProgramName(slot).toStdString();
    }

    bool isFavorite(int slot) const
    {
        return std::find(favorites.begin(), favorites.end(), favoriteKey(slot)) != favorites.end();
    }

    void toggleFavorite()
    {
        if (selected != owner.getCurrentProgram()) return;
        std::string problem;
        if (!synth::setPresetFavorite(favoritesFile, favoriteKey(selected), !isFavorite(selected), problem))
            error = juce::String(problem);
        else
        {
            error.clear();
            favorites = synth::readFavoritePresetKeys(favoritesFile);
        }
        showPage(page);
    }

    void showPage(int index)
    {
        if (page != index) owner.stopAudition();
        page = index;
        ticks = 0;
        selected = owner.getCurrentProgram();
        favorite.setToggleState(isFavorite(selected), juce::dontSendNotification);
        favorite.setButtonText(isFavorite(selected) ? "Favorited" : "Favorite");
        favorite.setTitle(isFavorite(selected) ? "Unfavorite program" : "Favorite program");
        selection = number(selected) + "   " + owner.getProgramName(selected);
        for (int i = 0; i < pageCount; ++i)
            pages[static_cast<std::size_t>(i)].setToggleState(page == i, juce::dontSendNotification);
        for (int i = 0; i < pageSize; ++i)
        {
            const auto slot = page * pageSize + i;
            auto& button = entries[static_cast<std::size_t>(i)];
            const auto name = number(slot) + (isFavorite(slot) ? " * " : "   ") + owner.getProgramName(slot);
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

    void updateListen()
    {
        listen.setToggleState(owner.isAuditioning(), juce::dontSendNotification);
        listen.setButtonText(listen.getToggleState() ? "Stop" : "Audition");
        listen.setTitle(listen.getButtonText());
    }

    void showFiles(bool enabled)
    {
        owner.stopAudition();
        for (auto* child : getChildren())
            if (child != &library) child->setVisible(!enabled);
        if (enabled)
            library.open();
        else
        {
            library.setVisible(false);
            showPage(owner.getCurrentProgram() / pageSize);
            if (isShowing()) grabKeyboardFocus();
        }
    }

    void close()
    {
        setVisible(false);
        if (library.isVisible()) showFiles(false);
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
    PresetLibrary library;
    const std::filesystem::path favoritesFile;
    std::vector<std::string> favorites;
    juce::TextButton favorite, jump, listen;
    int previewTicks = 0;
    juce::TextButton done, files;
    std::array<juce::TextButton, pageCount> pages;
    std::array<juce::TextButton, pageSize> entries;
    int selected = -1, page = 0, ticks = 0;
    juce::String selection, error;
};
