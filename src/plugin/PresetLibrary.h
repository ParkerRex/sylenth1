#pragma once

#include "PluginProcessor.h"

#include <future>
#include <set>

// Files are choices until the user explicitly loads one into a bank slot.
class PresetLibrary final : public juce::Component
{
public:
    struct Paths
    {
        std::filesystem::path factory = synth::factoryPresetDirectory();
        std::filesystem::path user = synth::defaultUserPresetDirectory();
        std::filesystem::path favorites = synth::defaultPresetFavoritesFile();
    };

    PresetLibrary(SynthAudioProcessor& processor, Paths locations)
        : owner(processor), paths(std::move(locations))
    {
        setOpaque(true);
        setTitle("Preset library");
        setWantsKeyboardFocus(true);
        setup(back, "Bank", { 16, 10, 86, 32 }, [this] { onBack(); });
        setup(folder, "Add folder...", { 462, 10, 115, 32 }, [this] { chooseFolder(); });
        setup(forget, "Forget", { 583, 10, 84, 32 }, [this] { setFolder({}); });
        setup(rescan, "Refresh", { 673, 10, 105, 32 }, [this] { reload(); });
        setup(done, "Close", { 794, 10, 98, 32 }, [this] { onClose(); });
        const char* labels[] { "All files", "Factory", "My sounds", "Favorites" };
        for (int i = 0; i < 4; ++i)
            setup(tabs[static_cast<size_t>(i)], labels[i], { 16 + 118 * i, 54, 112, 34 },
                  [this, i] { tab = i; filter(); });
        addAndMakeVisible(search);
        search.setBounds(502, 54, 390, 34);
        search.setTitle("Search presets");
        search.setTextToShowWhenEmpty("Search name, category or tag", juce::Colours::lightgrey);
        search.onTextChange = [this] { filter(); };
        search.onEscapeKey = [this] { onBack(); };
        for (int i = 0; i < rows; ++i)
        {
            const auto index = static_cast<size_t>(i);
            setup(entries[index], {}, { 16, 102 + i * 33, 435, 30 }, [this, i] { choose(i); });
            setup(stars[index], "Favorite", { 792, 102 + i * 33, 100, 30 }, [this, i] { toggle(i); });
        }
        setup(prev, "Previous", { 16, 545, 105, 32 }, [this] { changePage(-1); });
        setup(next, "Next", { 225, 545, 88, 32 }, [this] { changePage(1); });
        setup(listen, "Audition", { 526, 545, 163, 32 }, [this] {
            if (owner.isAuditioning()) owner.stopAudition();
            else if (selected >= 0)
            {
                const auto& item = results[static_cast<size_t>(selected)];
                if (!owner.startAudition(juce::File(item.path.string())))
                    message = "Cannot audition. Check the file and host audio.";
                else message.clear();
            }
            updateControls();
        });
        setup(load, "Load", { 699, 545, 193, 32 }, [this] { loadSelected(); });
        forget.setTooltip("Forget the extra folder without deleting any files");
    }

    ~PresetLibrary() override { cancelled->store(true); owner.stopAudition(); }
    void visibilityChanged() override { if (!isVisible()) owner.stopAudition(); }
    std::function<void()> onBack, onClose;

    void open()
    {
        setVisible(true);
        toFront(false);
        if (isShowing()) grabKeyboardFocus();
        if (!pending.valid()) reload();
    }

    void refresh()
    {
        if (!isVisible()) return;
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            catalog = pending.get();
            message = catalog.status;
            filter();
        }
        if (slot != owner.getCurrentProgram() || owner.isAuditioning() != listen.getToggleState()) updateControls();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey) onBack();
        else if (key == juce::KeyPress::pageDownKey) changePage(1);
        else if (key == juce::KeyPress::pageUpKey) changePage(-1);
        else if (key == juce::KeyPress::downKey || key == juce::KeyPress::upKey)
        {
            if (results.empty()) return true;
            const auto i = selected < 0 ? page * rows : selected + (key == juce::KeyPress::downKey ? 1 : -1);
            owner.stopAudition();
            selected = juce::jlimit(0, static_cast<int>(results.size()) - 1, i);
            page = selected / rows;
            message.clear();
            updateControls();
        }
        else return false;
        return true;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff1a2024));
        g.setFont(juce::FontOptions(18.0f));
        g.setColour(juce::Colour(0xffa8ddee));
        g.drawText("LIBRARY   /   " + juce::String(static_cast<int>(results.size())), 122, 10, 324, 32, juce::Justification::centredLeft);
        g.setFont(juce::FontOptions(15.0f));
        g.setColour(juce::Colour(0xffc4d3d9));
        for (int i = 0; i < rows && page * rows + i < static_cast<int>(results.size()); ++i)
        {
            const auto& item = results[static_cast<size_t>(page * rows + i)];
            g.drawText(item.factory ? "Factory" : "User", 467, 102 + i * 33, 78, 30, juce::Justification::centredLeft);
            g.drawText(juce::String(item.category), 550, 102 + i * 33, 232, 30, juce::Justification::centredLeft);
        }
        if (results.empty())
            g.drawText(pending.valid() ? "Reading presets..." : "No matching presets", getLocalBounds(), juce::Justification::centred);
        g.drawText(juce::String(page + 1) + " / " + juce::String(lastPage() + 1), 124, 545, 98, 32, juce::Justification::centred);
        g.setColour(juce::Colour(0xffefbf6d));
        g.drawText(message.isEmpty() ? detail() : message, 16, 502, 876, 32, juce::Justification::centredLeft);
    }

private:
    struct Catalog
    {
        std::vector<synth::PresetSummary> items;
        juce::String status;
    };

    static Catalog scan(const Paths& roots, const juce::File& extra, const std::atomic<bool>& stop)
    {
        namespace fs = std::filesystem;
        Catalog result;
        const auto favorites = synth::readFavoritePresetKeys(roots.favorites);
        std::set<fs::path> seen;
        auto append = [&](const fs::path& root, synth::PresetSource source) {
            std::error_code ec;
            const auto directory = fs::absolute(root, ec);
            if (ec) return;
            fs::recursive_directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec);
            if (ec && root != roots.user) result.status = "Folder unavailable. Check the location and refresh.";
            for (int count = 0; !ec && it != fs::recursive_directory_iterator() && !stop.load(); it.increment(ec))
            {
                if (++count > 4096)
                {
                    result.status = "Folder scan limited to 4096 entries. Choose a smaller folder.";
                    break;
                }
                const auto& entry = *it;
                std::error_code error;
                if (entry.is_symlink(error) || error || !entry.is_regular_file(error) || error
                    || !juce::String(entry.path().extension().string()).equalsIgnoreCase(".SynthiaPreset")
                    || entry.file_size(error) > 1024 * 1024 || error)
                    continue;
                const auto canonical = fs::weakly_canonical(entry.path(), error);
                if (error || !seen.insert(canonical).second) continue;
                if (auto item = synth::readPresetSummary(entry.path(), source, favorites))
                    result.items.push_back(std::move(*item));
            }
        };
        append(roots.factory, synth::PresetSource::Factory);
        append(roots.user, synth::PresetSource::User);
        if (extra != juce::File()) append(extra.getFullPathName().toStdString(), synth::PresetSource::User);
        std::sort(result.items.begin(), result.items.end(), [](const auto& a, const auto& b) {
            return std::tie(a.displayName, a.path) < std::tie(b.displayName, b.path);
        });
        return result;
    }

    void setup(juce::TextButton& control, juce::String title, juce::Rectangle<int> bounds, std::function<void()> action)
    {
        control.setBounds(bounds);
        control.setButtonText(title);
        control.setTitle(title);
        control.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff303d44));
        control.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff246783));
        control.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffedf4f6));
        control.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
        control.onClick = std::move(action);
        addAndMakeVisible(control);
    }

    void reload()
    {
        if (pending.valid()) return;
        const auto path = folderSetting().loadFileAsString();
        extra = juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File();
        folder.setTooltip(path.isEmpty() ? "Add a folder of your own Synthia presets" : path);
        folder.setButtonText(path.isEmpty() ? "Add folder..." : "Change...");
        folder.setTitle(folder.getButtonText());
        pending = std::async(std::launch::async, [roots = paths, dir = extra, stop = cancelled] { return scan(roots, dir, *stop); });
        catalog = {};
        message.clear();
        filter();
    }

    juce::File folderSetting() const
    {
        return juce::File(paths.favorites.parent_path().string()).getChildFile("ExtraPresetFolder.txt");
    }

    void chooseFolder()
    {
        chooser = std::make_unique<juce::FileChooser>("Choose your Synthia preset folder", extra);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safe = juce::Component::SafePointer<PresetLibrary>(this)](const juce::FileChooser& dialog) {
                const auto dir = dialog.getResult();
                if (safe != nullptr && safe->isVisible() && dir != juce::File()) safe->setFolder(dir);
            });
    }

    void setFolder(const juce::File& dir)
    {
        const auto file = folderSetting();
        if (dir != juce::File() && (!dir.isDirectory() || dir.getParentDirectory() == dir))
            message = "Choose a preset folder.";
        else if (!file.getParentDirectory().createDirectory().wasOk() || !file.replaceWithText(dir.getFullPathName()))
            message = "Cannot save folder setting.";
        else reload();
        repaint();
    }

    void filter()
    {
        owner.stopAudition();
        synth::PresetBrowserFilter request;
        request.searchText = search.getText().trim().toStdString();
        request.includeFactory = tab != 2;
        request.includeUser = tab != 1;
        request.favoritesOnly = tab == 3;
        results = synth::filterPresetSummaries(catalog.items, request);
        page = 0;
        selected = -1;
        updateControls();
    }

    int lastPage() const { return results.empty() ? 0 : (static_cast<int>(results.size()) - 1) / rows; }

    void changePage(int delta)
    {
        owner.stopAudition();
        page = juce::jlimit(0, lastPage(), page + delta);
        selected = -1;
        message.clear();
        updateControls();
    }

    void choose(int row)
    {
        if (page * rows + row >= static_cast<int>(results.size())) return;
        owner.stopAudition();
        selected = page * rows + row;
        message.clear();
        updateControls();
    }

    void toggle(int row)
    {
        if (page * rows + row >= static_cast<int>(results.size())) return;
        const auto& item = results[static_cast<size_t>(page * rows + row)];
        std::string error;
        if (!synth::setPresetFavorite(paths.favorites, item.favoriteKey, !item.favorite, error))
            message = juce::String(error);
        else
        {
            for (auto& entry : catalog.items)
                if (entry.favoriteKey == item.favoriteKey) entry.favorite = !item.favorite;
            message.clear();
            const auto oldPage = page;
            filter();
            page = std::min(oldPage, lastPage());
            updateControls();
        }
        repaint();
    }

    void loadSelected()
    {
        owner.stopAudition();
        if (selected < 0 || slot != owner.getCurrentProgram()) { updateControls(); return; }
        const auto& item = results[static_cast<size_t>(selected)];
        const juce::File file(item.path.string());
        if (!file.existsAsFile() || file.isSymbolicLink() || file.getSize() > 1024 * 1024)
            message = "Preset unavailable. Refresh the library.";
        else if (owner.loadPresetFile(file, message, slot))
            message = "Loaded " + owner.getCurrentPresetName() + " into " + juce::String(slot + 1).paddedLeft('0', 3);
        repaint();
    }

    juce::String detail() const
    {
        if (selected >= 0) return juce::String(results[static_cast<size_t>(selected)].path.string());
        if (extra != juce::File()) return "Extra folder   " + extra.getFullPathName();
        return "Select a file to inspect it. Loading replaces the current program.";
    }

    void updateControls()
    {
        slot = owner.getCurrentProgram();
        for (int i = 0; i < 4; ++i)
            tabs[static_cast<size_t>(i)].setToggleState(i == tab, juce::dontSendNotification);
        for (int i = 0; i < rows; ++i)
        {
            const auto index = page * rows + i;
            const auto row = static_cast<size_t>(i);
            auto& button = entries[row];
            auto& star = stars[row];
            const auto visible = index < static_cast<int>(results.size());
            button.setVisible(visible);
            star.setVisible(visible);
            if (!visible) continue;
            const auto& item = results[static_cast<size_t>(index)];
            const juce::String name(item.displayName);
            button.setButtonText(name);
            button.setTitle(name);
            button.setTooltip(juce::String(item.path.string()));
            button.setToggleState(index == selected, juce::dontSendNotification);
            star.setToggleState(item.favorite, juce::dontSendNotification);
            star.setButtonText(item.favorite ? "Favorited" : "Favorite");
            star.setTitle((item.favorite ? "Unfavorite " : "Favorite ") + name);
        }
        prev.setEnabled(page > 0);
        next.setEnabled(page < lastPage());
        load.setButtonText("Load into " + juce::String(slot + 1).paddedLeft('0', 3));
        load.setTitle(load.getButtonText());
        load.setEnabled(selected >= 0);
        listen.setEnabled(selected >= 0);
        listen.setToggleState(owner.isAuditioning(), juce::dontSendNotification);
        listen.setButtonText(listen.getToggleState() ? "Stop" : "Audition");
        listen.setTitle(listen.getButtonText());
        forget.setEnabled(!pending.valid() && extra != juce::File());
        folder.setEnabled(!pending.valid());
        rescan.setEnabled(!pending.valid());
        repaint();
    }

    static constexpr int rows = 12;
    SynthAudioProcessor& owner;
    const Paths paths;
    juce::TextButton back, done, folder, forget, rescan, prev, next, load, listen;
    std::array<juce::TextButton, 4> tabs;
    std::array<juce::TextButton, rows> entries, stars;
    juce::TextEditor search;
    juce::String message;
    juce::File extra;
    std::unique_ptr<juce::FileChooser> chooser;
    int tab = 0, page = 0, selected = -1, slot = -1;
    Catalog catalog;
    std::vector<synth::PresetSummary> results;
    std::shared_ptr<std::atomic<bool>> cancelled = std::make_shared<std::atomic<bool>>(false);
    std::future<Catalog> pending;
};
