// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "../Utils/UI/Theme.h"
#include <functional>
#include <vector>

/**
 * One row of the Layers panel: colour swatch, editable track name, pin and eye.
 * The row is shared by the MIDI-guide list and the voice (instance) list.
 *
 * The list itself always shows five rows; the vertical scroll bar appears only
 * when there are more. Pinning is ordering state (the owning panel republishes
 * the pinned rows first); the eye is visibility state.
 */
struct LayerRow
{
    juce::String id;    // caller's identity (track key / guide id)
    juce::String label; // effective display name
    juce::Colour colour = juce::Colour(0xFFE6E6E6u);
    bool visible = true;
    // The active track is the canvas itself and cannot be hidden: its eye is
    // drawn lit and does not answer clicks (D-407).
    bool eyeEnabled = true;
    bool pinned = false;
    bool pinEnabled = true;
};

class LayerRowList : public juce::Component,
                     private juce::ScrollBar::Listener,
                     private juce::TextEditor::Listener
{
public:
    static constexpr int rowHeight = 30;
    static constexpr int listInset = 4;
    static constexpr int maxVisibleRows = 5;
    static constexpr int sectionHeight = 250;
    static constexpr int eyeAreaWidth = 26;
    static constexpr int pinAreaWidth = 24;
    static constexpr int swatchAreaWidth = 14;
    static constexpr int scrollBarWidth = 10;

    LayerRowList();
    ~LayerRowList() override;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e,
                        const juce::MouseWheelDetails& wheel) override;
    void resized() override;

    void setRows(std::vector<LayerRow> newRows);
    const std::vector<LayerRow>& getRows() const { return rows; }
    int getRowCount() const { return static_cast<int>(rows.size()); }
    void setSelectedIndex(int index);
    int getSelectedIndex() const { return selected; }
    bool isRowVisible(int index) const;
    /** Row label text; empty string for an out-of-range index. */
    juce::String getRowLabel(int index) const;
    juce::Colour getRowColour(int index) const;

    void setEmptyText(const juce::String& text) { emptyText = text; repaint(); }

    // Geometry shared with mouseDown and tests.
    juce::Rectangle<int> getRowBounds(int index) const;
    juce::Rectangle<int> getEyeBounds(int index) const;
    juce::Rectangle<int> getPinBounds(int index) const;
    bool handleClickAt(juce::Point<int> position);
    bool handleDoubleClickAt(juce::Point<int> position);
    bool renameRowForTest(int index, const juce::String& text)
    {
        beginRename(index);
        if (!renameEditor.isVisible())
            return false;
        renameEditor.setText(text, false);
        commitRename();
        return true;
    }

    // Fixed-height list (five rows); rows beyond five are reached with the
    // wheel or the bar.
    static constexpr int getFixedHeight()
    {
        return maxVisibleRows * rowHeight + 2 * listInset;
    }
    int getContentHeight() const;
    int getScrollOffset() const { return scrollOffset; }
    void scrollBy(int pixels);
    bool isScrollBarVisible() const { return verticalScrollBar.isVisible(); }
    juce::ScrollBar& getVerticalScrollBar() { return verticalScrollBar; }
    /** When false the parent draws the shared card frame (guides card). */
    void setDrawFrame(bool shouldDraw) { drawFrame = shouldDraw; repaint(); }
    void refreshTheme();

    /** Fired after the list changed its own state. Indices are row indices. */
    std::function<void(int)> onRowSelected;
    std::function<void(int, bool)> onEyeToggled;
    std::function<void(int, bool)> onPinToggled;
    std::function<void(int, const juce::String&)> onRenameCommitted;

private:
    void paintRow(juce::Graphics& g, int index, juce::Rectangle<int> row);
    void clampScroll();
    void updateScrollBar();
    int rowIndexAt(juce::Point<int> position) const;
    void beginRename(int index);
    void commitRename();
    void cancelRename();
    void applyThemeColours();

    void scrollBarMoved(juce::ScrollBar* scrollBar, double newRangeStart) override;
    void textEditorReturnKeyPressed(juce::TextEditor& editor) override;
    void textEditorEscapeKeyPressed(juce::TextEditor& editor) override;
    void textEditorFocusLost(juce::TextEditor& editor) override;

    std::vector<LayerRow> rows;
    int selected = -1;
    int scrollOffset = 0;
    juce::String emptyText;
    juce::ScrollBar verticalScrollBar{true};
    juce::TextEditor renameEditor;
    int renamingRow = -1;
    bool finishingRename = false;
    bool drawFrame = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LayerRowList)
};
