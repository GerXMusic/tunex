// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "../Utils/Settings/SettingsManager.h"
#include "Commands.h"
#include <functional>
#include <vector>

struct ShortcutCatalogEntry
{
    juce::CommandID id = 0;
    const char* labelKey = nullptr;
    const char* fallback = "";
    bool available = true;
};

const std::vector<ShortcutCatalogEntry>& shortcutCatalog();

namespace ShortcutStore
{
// Default key map + saved differences. Empty JSON leaves the defaults.
void applySavedMappings(juce::ApplicationCommandManager& manager,
                        const juce::String& json);
juce::String captureMappings(juce::ApplicationCommandManager& manager);
} // namespace ShortcutStore

class SettingsShortcuts : public juce::Component
{
public:
    explicit SettingsShortcuts(SettingsManager* settingsManager);
    ~SettingsShortcuts() override;

    void setCommandManager(juce::ApplicationCommandManager* manager);
    void resized() override;
    void paint(juce::Graphics& g) override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool isCapturing() const { return captureCommand != 0; }
    void refreshLabels();
    void refreshTheme();

    // Test hooks.
    int getRowCount() const { return static_cast<int>(rows.size()); }
    void selectRowForTest(int index);
    bool assignKeyForTest(const juce::KeyPress& key);
    bool clearSelectedForTest();
    bool restoreDefaultsForTest();
    int getSelectedRow() const { return selectedRow; }
    juce::String getShortcutTextForRow(int index) const;
    juce::String getStatusText() const { return status.getText(); }

private:
    struct Row
    {
        ShortcutCatalogEntry entry;
        std::unique_ptr<juce::Button> actionButton;
        std::unique_ptr<juce::Button> shortcutButton;
    };
    void rebuildRows();
    void beginCaptureForRow(int rowIndex);
    void applyKeyToSelected(const juce::KeyPress& key);
    void clearSelected();
    void restoreDefaults();
    void persist();
    void refreshStatusForSelection();
    void styleTopButtons();

    SettingsManager* settingsManager = nullptr;
    juce::ApplicationCommandManager* commandManager = nullptr;
    std::vector<std::unique_ptr<Row>> rows;
    int selectedRow = -1;
    juce::CommandID captureCommand = 0;
    juce::Viewport viewport;
    juce::Component content;
    juce::TextButton assignButton{"Asignar..."};
    juce::TextButton clearButton{"Quitar"};
    juce::TextButton restoreButton{"Restablecer"};
    juce::Label status;
    static constexpr int rowHeight = 30;
};
