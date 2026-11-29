#include "TrackListPanel.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"

TrackListPanel::TrackListPanel()
{
    setOpaque(false);

    list.setEmptyText(TR("panel.no_tracks"));
    list.onRowSelected = [this](int index)
    {
        if (index < 0 || index >= static_cast<int>(tracks.size()))
            return;
        const auto& key = tracks[static_cast<size_t>(index)].key;
        if (key == activeKey)
            return;
        // The editor confirms by republishing the list with this track active.
        if (onTrackSelected)
            onTrackSelected(key);
    };
    list.onEyeToggled = [this](int index, bool visible)
    {
        if (index < 0 || index >= static_cast<int>(tracks.size()))
            return;
        auto& track = tracks[static_cast<size_t>(index)];
        if (track.key == activeKey)
            return;
        track.pinned = visible; // the editor republishes to confirm
        publishRows();
        if (onTrackPinChanged)
            onTrackPinChanged(track.key, visible);
    };
    addAndMakeVisible(list);
}

void TrackListPanel::setUseDawTrackColour(bool use)
{
    if (useDawTrackColour == use)
        return;
    useDawTrackColour = use;
    publishRows();
}

juce::Colour TrackListPanel::colourFor(const MainViewTrackEntry& track) const
{
    return resolveTrackColour(track, useDawTrackColour);
}

void TrackListPanel::publishRows()
{
    std::vector<LayerRow> items;
    items.reserve(tracks.size());
    int activeIndex = -1;
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        const auto& track = tracks[i];
        LayerRow item;
        item.id = track.key;
        item.label = track.name;
        item.colour = colourFor(track);
        item.visible = track.key == activeKey || track.pinned;
        item.eyeEnabled = track.key != activeKey;
        if (track.key == activeKey)
            activeIndex = static_cast<int>(i);
        items.push_back(std::move(item));
    }
    list.setRows(std::move(items));
    list.setSelectedIndex(activeIndex);
}

void TrackListPanel::setTracks(const std::vector<MainViewTrackEntry>& newTracks,
                               const juce::String& newActiveKey)
{
    const bool countChanged = newTracks.size() != tracks.size();
    tracks = newTracks;
    activeKey = newActiveKey;
    publishRows();
    repaint();
    // The section's height follows the row count; the panel that hosts it
    // re-measures (V6/D-407).
    if (countChanged && onRowCountChanged)
        onRowCountChanged();
}

juce::Rectangle<int> TrackListPanel::getRowBounds(int index) const
{
    return list.getRowBounds(index).translated(list.getX(), list.getY());
}

juce::Rectangle<int> TrackListPanel::getEyeBounds(int index) const
{
    return list.getEyeBounds(index).translated(list.getX(), list.getY());
}

bool TrackListPanel::handleRowClickAt(juce::Point<int> position)
{
    return list.handleClickAt(position - list.getPosition());
}

int TrackListPanel::getPreferredHeight() const
{
    const int rows = juce::jmax(1, getRowCount());
    return rows * LayerRowList::rowHeight + 2 * LayerRowList::listInset;
}

void TrackListPanel::resized()
{
    // The section draws nothing itself: the list is the whole section. The
    // horizontal inset mirrors the guide panel's own content inset so both
    // lists line up in the drawer (V6/D-407).
    list.setBounds(getLocalBounds());
}
