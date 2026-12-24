#pragma once

#include "../JuceHeader.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"
#include "LayerRowList.h"
#include <functional>
#include <set>
#include <vector>

/**
 * MIDI-guides section of the Layers panel.
 *
 * The list is a fixed five-row box with its own scroll bar when there are more
 * than five guides. Eye toggles the guide's ghosts; pin moves the row to the
 * top of the list and returns it to its original order when released. Double
 * click renames the guide's display alias.
 *
 * Apply is enabled for the bound track's own guides and for a guide whose
 * (possibly renamed) name is linked to a voice track; MainComponent resolves
 * the link and publishes it in Row::linked.
 */
class MidiGuidePanel : public juce::Component
{
public:
    struct Row
    {
        juce::String label; // effective name (alias if one was set)
        juce::String id;
        juce::String role;
        juce::Colour colour = juce::Colour(0xFF35C4CF);
        bool visible = true;
        bool host = true;   // the bound track owns it: remove allowed
        bool linked = false; // name matches a voice track: apply allowed
        bool ambiguousLink = false; // more than one voice has that name
        juce::String linkedVoiceName;
        juce::String linkedTrackKey;
    };

    MidiGuidePanel();
    ~MidiGuidePanel() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshLocalisedText();
    void refreshTheme();

    void setGuides(const juce::StringArray& labels, const juce::StringArray& ids,
                   int selectedIndex);
    void setRows(const std::vector<Row>& rows, int selectedIndex);
    const std::vector<Row>& getRows() const { return rows; }
    int getRowCount() const { return static_cast<int>(rows.size()); }
    bool isRowVisible(int index) const;
    void setStatusText(const juce::String& text);
    void setCompanionPresences(const juce::StringArray& names);
    juce::String getCompanionPresenceText() const { return companionStatus.getText(); }
    juce::String getStatusText() const { return status.getText(); }
    int getPreferredHeight() const;
    std::function<void()> onRowCountChanged;
    void setGhostsVisible(bool visible);
    void setApplyEnabled(bool enabled);
    int getSelectedIndex() const { return selected; }
    bool isApplyEnabled() const { return applyButton.isEnabled(); }
    juce::String getApplyDisabledReason() const { return applyDisabledReason; }
    juce::String getApplyButtonText() const { return applyButton.getButtonText(); }

    juce::Rectangle<int> getRowBounds(int index) const;
    juce::Rectangle<int> getEyeBounds(int index) const;
    juce::Rectangle<int> getPinBounds(int index) const;
    bool handleRowClickAt(juce::Point<int> position);
    bool handleRowDoubleClickAt(juce::Point<int> position);
    bool renameRowForTest(int index, const juce::String& text)
    {
        const int display = displayIndexForCanonical(index);
        return display >= 0 && rowList.renameRowForTest(display, text);
    }
    std::vector<juce::String> getDisplayedRowIdsForTest() const
    {
        std::vector<juce::String> ids;
        ids.reserve(displayOrder.size());
        for (int canonical : displayOrder)
            if (canonical >= 0 && canonical < getRowCount())
                ids.push_back(rows[static_cast<size_t>(canonical)].id);
        return ids;
    }
    juce::Rectangle<int> getListBounds() const { return listBounds; }
    bool isListScrollBarVisible() const { return rowList.isScrollBarVisible(); }

    std::function<void()> onImportRequested;
    std::function<void()> onApplyRequested;
    std::function<void()> onRemoveRequested;
    std::function<void()> onRevealRequested;
    std::function<void(bool)> onGhostsToggled;
    std::function<void(int)> onSelectionChanged;
    // Canonical (store) row indices, not display positions.
    std::function<void(int, bool)> onGuideVisibilityToggled;
    std::function<void(int, const juce::String&)> onGuideRenamed;

private:
    void updateApplyState();
    void publishRowsToTheList();
    int displayIndexForCanonical(int canonical) const;

    static constexpr int kMarginX = 6;
    static constexpr int kMarginY = 6;
    static constexpr int kButtonRow = 24;
    static constexpr int kRowGap = 4;
    static constexpr int kSectionGap = 4;
    static constexpr int kStatusHeight = 20;
    static constexpr int kListGap = 2;

    juce::TextButton importButton;
    juce::TextButton applyButton;
    juce::TextButton removeButton;
    juce::TextButton revealButton;
    bool guidesVisible = true;
    bool applyAllowed = true;
    std::vector<Row> rows;
    std::vector<int> displayOrder;
    std::set<juce::String> orderPinnedIds;
    int selected = -1;
    juce::String applyDisabledReason;
    juce::Rectangle<int> listBounds;
    LayerRowList rowList;
    juce::Label status, companionStatus;

    LocalisationWatcher languageWatcher{[this] {
        refreshLocalisedText();
        resized();
        repaint();
    }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MidiGuidePanel)
};
