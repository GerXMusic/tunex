#include "TrackListPanel.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"

TrackListPanel::TrackListPanel()
{
    setOpaque(false);

    list.setEmptyText(TR("panel.no_tracks"));
    list.onRowSelected = [this](int index)
    {
        const int canonical = canonicalIndexForDisplay(index);
        if (canonical < 0 || canonical >= static_cast<int>(tracks.size()))
            return;
        const auto& key = tracks[static_cast<size_t>(canonical)].key;
        if (key == activeKey)
            return;
        // The editor confirms by republishing the list with this track active.
        if (onTrackSelected)
            onTrackSelected(key);
    };
    list.onEyeToggled = [this](int index, bool visible)
    {
        const int canonical = canonicalIndexForDisplay(index);
        if (canonical < 0 || canonical >= static_cast<int>(tracks.size()))
            return;
        auto& track = tracks[static_cast<size_t>(canonical)];
        if (track.key == activeKey)
            return;
        track.pinned = visible; // the editor republishes to confirm
        publishRows();
        if (onTrackPinChanged)
            onTrackPinChanged(track.key, visible);
    };
    list.onPinToggled = [this](int index, bool pinned)
    {
        const int canonical = canonicalIndexForDisplay(index);
        if (canonical < 0 || canonical >= static_cast<int>(tracks.size()))
            return;
        const auto& key = tracks[static_cast<size_t>(canonical)].key;
        if (pinned)
            orderPinnedKeys.insert(key);
        else
            orderPinnedKeys.erase(key);
        // Keep the selection on the same track after the pinned block changes.
        publishRows();
        for (int i = 0; i < list.getRowCount(); ++i)
            if (list.getRows()[static_cast<size_t>(i)].id == activeKey)
                list.setSelectedIndex(i);
    };
    list.onRenameCommitted = [this](int index, const juce::String& text)
    {
        const int canonical = canonicalIndexForDisplay(index);
        if (canonical < 0 || canonical >= static_cast<int>(tracks.size()))
            return;
        const auto key = tracks[static_cast<size_t>(canonical)].key;
        aliases[key] = text;
        publishRows();
        if (onTrackRenamed)
            onTrackRenamed(key, text);
    };
    addAndMakeVisible(list);
}

void TrackListPanel::refreshTheme()
{
    list.refreshTheme();
    repaint();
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

juce::String TrackListPanel::getEffectiveName(const juce::String& key) const
{
    const auto it = aliases.find(key);
    if (it != aliases.end() && it->second.isNotEmpty())
        return it->second;
    for (const auto& track : tracks)
        if (track.key == key)
            return track.name;
    return {};
}

juce::String TrackListPanel::getOriginalName(const juce::String& key) const
{
    for (const auto& track : tracks)
        if (track.key == key)
            return track.name;
    return {};
}

int TrackListPanel::canonicalIndexForDisplay(int displayIndex) const
{
    if (displayIndex < 0 || displayIndex >= static_cast<int>(displayOrder.size()))
        return -1;
    return displayOrder[static_cast<size_t>(displayIndex)];
}

void TrackListPanel::publishRows()
{
    displayOrder.clear();
    displayOrder.reserve(tracks.size());
    for (int i = 0; i < static_cast<int>(tracks.size()); ++i)
        if (orderPinnedKeys.count(tracks[static_cast<size_t>(i)].key) > 0)
            displayOrder.push_back(i);
    for (int i = 0; i < static_cast<int>(tracks.size()); ++i)
        if (orderPinnedKeys.count(tracks[static_cast<size_t>(i)].key) == 0)
            displayOrder.push_back(i);

    std::vector<LayerRow> items;
    items.reserve(tracks.size());
    int activeIndex = -1;
    for (int display = 0; display < static_cast<int>(displayOrder.size()); ++display)
    {
        const int i = displayOrder[static_cast<size_t>(display)];
        const auto& track = tracks[static_cast<size_t>(i)];
        const auto aliasIt = aliases.find(track.key);
        const bool renamed = aliasIt != aliases.end() && aliasIt->second.isNotEmpty();
        LayerRow item;
        item.id = track.key;
        item.label = renamed ? aliasIt->second : track.name;
        item.colour = colourFor(track);
        item.visible = track.key == activeKey || track.pinned;
        item.eyeEnabled = track.key != activeKey;
        item.pinned = orderPinnedKeys.count(track.key) > 0;
        if (track.key == activeKey)
            activeIndex = display;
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

    // Drop order pins and aliases of tracks that no longer exist.
    for (auto it = orderPinnedKeys.begin(); it != orderPinnedKeys.end();)
    {
        const bool exists = std::any_of(
            tracks.begin(), tracks.end(),
            [&it](const MainViewTrackEntry& track) { return track.key == *it; });
        it = exists ? std::next(it) : orderPinnedKeys.erase(it);
    }
    for (auto it = aliases.begin(); it != aliases.end();)
    {
        const bool exists = std::any_of(
            tracks.begin(), tracks.end(),
            [&it](const MainViewTrackEntry& track) { return track.key == it->first; });
        it = exists ? std::next(it) : aliases.erase(it);
    }

    publishRows();
    repaint();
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

juce::Rectangle<int> TrackListPanel::getPinBounds(int index) const
{
    return list.getPinBounds(index).translated(list.getX(), list.getY());
}

bool TrackListPanel::handleRowClickAt(juce::Point<int> position)
{
    return list.handleClickAt(position - list.getPosition());
}

bool TrackListPanel::handleRowDoubleClickAt(juce::Point<int> position)
{
    return list.handleDoubleClickAt(position - list.getPosition());
}

void TrackListPanel::resized()
{
    list.setBounds(getLocalBounds());
}
