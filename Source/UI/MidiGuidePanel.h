#pragma once

#include "../JuceHeader.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"
#include "LayerRowList.h"
#include <functional>
#include <vector>

/**
 * MIDI-guide drawer (D-311; document-level since R5b, D-356).
 *
 * Lists the guides the DOCUMENT owns (not the active item's Project) and
 * applies the selected guide to the audio notes. The panel owns no state that
 * matters: MainComponent is the source of truth and calls setRows()/
 * setStatusText() after every change, so the drawer can never disagree with the
 * document.
 *
 * V3 (D-403): one row per SOURCE with its colour, role, per-source eye and the
 * owner mark. Apply and remove are enabled only on the owner's row (D-401 §7);
 * the read-only reason is kept in applyDisabledReason so a test can read it
 * without a tooltip window. Selection, import and the "Show guide" toggle keep
 * their V4c behaviour.
 *
 * V6 (D-407): the rows are the shared LayerRowList, the same one the instances
 * section uses: swatch + TRACK NAME + eye. The old label (take name, a
 * mis-encoded separator glyph and the note count) and the role tag next to the
 * eye are gone. This class keeps the guide-only actions and the read-only
 * reason; the section title and the colour switch belong to LayersPanel.
 *
 * V8 (D-410): the section measures itself from its rows (getPreferredHeight,
 * one row at least, like TrackListPanel) and tells the panel when the count
 * changes, so the layers panel can stack guides and instances instead of giving
 * the guides "the rest" of the drawer. The details line (notes, last update,
 * "changed since you applied it") is gone: the author asked for no information
 * under the rows. The transient status message stays (it reports failures).
 */
class MidiGuidePanel : public juce::Component
{
public:
    struct Row
    {
        juce::String label; // the track name: the only text the row draws
        juce::String id;
        juce::String role; // lead | harmony | double | adlib | otra (not drawn since V6)
        juce::Colour colour = juce::Colour(0xFF35C4CF);
        bool visible = true;
        bool host = true; // the bound track owns it: apply/remove allowed
    };

    MidiGuidePanel();
    ~MidiGuidePanel() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshLocalisedText();

    // Labels in row order; ids are kept for the caller's bookkeeping. Kept as
    // the one-guide compatibility wrapper (every row is treated as the owner's).
    void setGuides(const juce::StringArray& labels, const juce::StringArray& ids,
                   int selectedIndex);
    // V3/D-403: the full row list (colour, role, eye, owner).
    void setRows(const std::vector<Row>& rows, int selectedIndex);
    const std::vector<Row>& getRows() const { return rows; }
    int getRowCount() const { return static_cast<int>(rows.size()); }
    bool isRowVisible(int index) const;
    void setStatusText(const juce::String& text);
    void setCompanionPresences(const juce::StringArray& names);
    juce::String getCompanionPresenceText() const { return companionStatus.getText(); }
    juce::String getStatusText() const { return status.getText(); }
    // V8/D-410: the section measures itself from its rows, like the instances
    // section, so the layers panel can stack both without either eating the
    // other. Fired when the row count changes; the panel re-measures.
    int getPreferredHeight() const;
    std::function<void()> onRowCountChanged;
    void setGhostsVisible(bool visible);
    void setApplyEnabled(bool enabled);
    int getSelectedIndex() const { return selected; }
    bool isApplyEnabled() const { return applyButton.isEnabled(); }
    juce::String getApplyDisabledReason() const { return applyDisabledReason; }

    // Geometry shared with the row list, exposed so the row/eye hit-test can be
    // checked without a mouse.
    juce::Rectangle<int> getRowBounds(int index) const;
    juce::Rectangle<int> getEyeBounds(int index) const;
    bool handleRowClickAt(juce::Point<int> position);
    /** Bounds of the visible row list; empty when no row is shown. */
    juce::Rectangle<int> getListBounds() const { return listBounds; }

    std::function<void()> onImportRequested;
    std::function<void()> onApplyRequested;
    std::function<void()> onRemoveRequested;
    std::function<void()> onRevealRequested;
    std::function<void(bool)> onGhostsToggled;
    std::function<void(int)> onSelectionChanged;
    // (row, newVisible): the store is written by the controller; the panel
    // flips its own row first so the eye answers immediately.
    std::function<void(int, bool)> onGuideVisibilityToggled;

private:
    void updateApplyState();
    void publishRowsToTheList();

    // V8/D-410: the fixed metrics of resized(), so getPreferredHeight() and the
    // layout cannot drift apart.
    static constexpr int kMarginX = 12;
    static constexpr int kMarginY = 10;
    static constexpr int kButtonRow = 30;
    static constexpr int kRowGap = 6;
    static constexpr int kSectionGap = 10;
    static constexpr int kStatusHeight = 44;
    static constexpr int kListGap = 4;

    juce::TextButton importButton;
    juce::TextButton applyButton;
    juce::TextButton removeButton;
    // V4c: only a user action; no auto-fit on open/reopen (D-378).
    // 2026-11-28: el boton alterna Ver guia / Ocultar guia; el tick de
    // fantasmas se retiro y la visibilidad de la guia manda.
    juce::TextButton revealButton;
    bool guidesVisible = true;
    bool applyAllowed = true;
    std::vector<Row> rows;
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
