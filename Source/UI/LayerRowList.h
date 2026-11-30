// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "../Utils/UI/Theme.h"
#include <functional>
#include <vector>

/**
 * One row of the layers panel (V6/D-407): swatch + track name + eye.
 *
 * The panel has two sections - the TuneX instances and the MIDI guides - and
 * both draw their rows with THIS class, so a row cannot look different
 * depending on which section it belongs to. The row carries no take name, no
 * note count and no role label: the only text is the track name (user rule,
 * 2026-11-29).
 */
struct LayerRow
{
    juce::String id;    // caller's identity (track key / guide id)
    juce::String label; // the track name: the only text drawn
    juce::Colour colour = juce::Colour(0xFFE6E6E6u);
    bool visible = true;
    // The active track is the canvas itself and cannot be hidden: its eye is
    // drawn lit and does not answer clicks (D-407).
    bool eyeEnabled = true;
};

/**
 * The shared row list: rounded surface, one row per entry, a 4 px colour
 * swatch on the left and the eye on the right. Selection and the eye are view
 * state; the owner of the list decides what they mean (select a track, select
 * a guide, show the track on the canvas, show the guide's ghosts).
 */
class LayerRowList : public juce::Component
{
public:
    static constexpr int rowHeight = 30;
    static constexpr int listInset = 4;
    static constexpr int eyeAreaWidth = 26;
    static constexpr int swatchAreaWidth = 14;

    LayerRowList();
    ~LayerRowList() override = default;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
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

    // Geometry shared with mouseDown, exposed so the row/eye hit-test can be
    // checked without a real mouse.
    juce::Rectangle<int> getRowBounds(int index) const;
    juce::Rectangle<int> getEyeBounds(int index) const;
    bool handleClickAt(juce::Point<int> position);

    // V8/D-410: a section as tall as its rows needs no scroll; one that got
    // less (the layers panel gives each section a share) scrolls its content
    // with the wheel instead of hiding the rows below the cut.
    int getContentHeight() const;
    int getScrollOffset() const { return scrollOffset; }
    void scrollBy(int pixels);

    // Fired after the list itself has flipped its own state, so the caller
    // only has to persist the change and republish.
    std::function<void(int)> onRowSelected;
    std::function<void(int, bool)> onEyeToggled;

private:
    void paintRow(juce::Graphics& g, int index, juce::Rectangle<int> row);
    void clampScroll();

    std::vector<LayerRow> rows;
    int selected = -1;
    int scrollOffset = 0;
    juce::String emptyText;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LayerRowList)
};
