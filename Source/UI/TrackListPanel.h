#pragma once

#include "../JuceHeader.h"
#include "../App/Interfaces/IMainView.h"
#include "Workspace/PanelContent.h"
#include "LayerRowList.h"
#include "../Utils/Core/Localization.h"
#include <functional>
#include <map>
#include <set>
#include <vector>

/**
 * Voices section of the Layers panel: every TuneX instance (an ARA track that
 * has PitchNet on it), one row per track.
 *
 * Eye = draw this track's notes on the canvas as a reference layer (the old
 * pin). Pin = keep the row at the top of the list; unpinning returns it to its
 * original DAW order. The row name can be edited inline with a double click;
 * the alias is display state and does not rename the DAW track.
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
    void refreshTheme();

    int getPreferredHeight() const override { return LayerRowList::getFixedHeight(); }
    void resized() override;

    // Row access for the panel and for the tests (no mouse needed). Indices are
    // display indices; pinned rows are at the top.
    int getRowCount() const { return list.getRowCount(); }
    const std::vector<LayerRow>& getRows() const { return list.getRows(); }
    juce::Rectangle<int> getRowBounds(int index) const;
    juce::Rectangle<int> getEyeBounds(int index) const;
    juce::Rectangle<int> getPinBounds(int index) const;
    bool handleRowClickAt(juce::Point<int> position);
    bool handleRowDoubleClickAt(juce::Point<int> position);
    bool renameRowForTest(int index, const juce::String& text)
    {
        return list.renameRowForTest(index, text);
    }
    juce::String getEffectiveName(const juce::String& key) const;
    juce::String getOriginalName(const juce::String& key) const;
    bool isOrderPinned(const juce::String& key) const
    {
        return orderPinnedKeys.count(key) > 0;
    }

    /** Fired with a track key when the user clicks an inactive track. */
    std::function<void(const juce::String&)> onTrackSelected;

    /** Fired with a track key and the new state when an eye is toggled. */
    std::function<void(const juce::String&, bool)> onTrackPinChanged;

    /** Fired when a row is renamed inline (the new effective name). */
    std::function<void(const juce::String&, const juce::String&)> onTrackRenamed;

    /** Fired when the number of rows changes, so the panel can re-measure. */
    std::function<void()> onRowCountChanged;

private:
    void publishRows();
    juce::Colour colourFor(const MainViewTrackEntry& track) const;
    int canonicalIndexForDisplay(int displayIndex) const;

    std::vector<MainViewTrackEntry> tracks;
    std::vector<int> displayOrder;
    std::set<juce::String> orderPinnedKeys;
    std::map<juce::String, juce::String> aliases;
    juce::String activeKey;
    bool useDawTrackColour = true;
    LayerRowList list;

    LocalisationWatcher languageWatcher{[this] {
        list.setEmptyText(TR("panel.no_tracks"));
        repaint();
    }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TrackListPanel)
};
