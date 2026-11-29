#pragma once

#include "../JuceHeader.h"
#include "../App/Interfaces/IMainView.h"
#include "Workspace/PanelContent.h"
#include "LayerRowList.h"
#include "../Utils/Core/Localization.h"
#include <functional>
#include <vector>

/**
 * Instances section of the layers panel (V6/D-407): every TuneX instance - an
 * ARA track that has PitchNet on it - one row per track.
 *
 * The row is the shared LayerRowList row: colour swatch + TRACK NAME + eye, so
 * it reads the same as the MIDI-guide rows. The active track - the one whose
 * region the canvas is showing - is the selected row and its eye is lit but
 * inert (the canvas cannot be hidden). On any other row the eye is the old pin:
 * painted, it means "draw this track's notes on the canvas as a reference".
 *
 * The colour comes from the "Use DAW Track Color" switch (which lives in
 * LayersPanel): on, the DAW's track colour; off, the neutral colour the canvas
 * uses for pinned notes, so swatch and canvas cannot disagree.
 */
class TrackListPanel : public juce::Component,
                       public PanelContent
{
public:
    TrackListPanel();
    ~TrackListPanel() override = default;

    void setTracks(const std::vector<MainViewTrackEntry>& tracks,
                   const juce::String& activeKey);

    void setUseDawTrackColour(bool use);
    bool getUseDawTrackColour() const { return useDawTrackColour; }

    int getPreferredHeight() const override;
    void resized() override;

    // Row access for the panel and for the tests (no mouse needed).
    int getRowCount() const { return list.getRowCount(); }
    const std::vector<LayerRow>& getRows() const { return list.getRows(); }
    juce::Rectangle<int> getRowBounds(int index) const;
    juce::Rectangle<int> getEyeBounds(int index) const;
    bool handleRowClickAt(juce::Point<int> position);

    /** Fired with a track key when the user clicks an inactive track. */
    std::function<void(const juce::String&)> onTrackSelected;

    /** Fired with a track key and the new state when an eye is toggled. */
    std::function<void(const juce::String&, bool)> onTrackPinChanged;

    /** Fired when the number of rows changes, so the panel can re-measure. */
    std::function<void()> onRowCountChanged;

private:
    void publishRows();
    juce::Colour colourFor(const MainViewTrackEntry& track) const;

    std::vector<MainViewTrackEntry> tracks;
    juce::String activeKey;
    bool useDawTrackColour = true;
    LayerRowList list;

    LocalisationWatcher languageWatcher{[this] {
        list.setEmptyText(TR("panel.no_tracks"));
        repaint();
    }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TrackListPanel)
};
