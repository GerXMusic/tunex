// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "MidiGuideLayers.h"

#include <algorithm>
#include <cmath>
#include <utility>

juce::String midiGuideSourceTrackKey(const juce::String &trackName)
{
    if (trackName.isEmpty())
        return {};
    return "name:" + trackName;
}

juce::Colour midiGuideColour(const juce::String &text, juce::Colour fallback)
{
    auto hex = text.trim();
    if (hex.startsWithChar('#'))
        hex = hex.substring(1);
    // Only the palette/ARA strings reach this; anything else keeps the fallback.
    if (hex.length() != 6 && hex.length() != 8)
        return fallback;
    for (int i = 0; i < hex.length(); ++i)
    {
        const auto c = hex[i];
        const bool digit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                           (c >= 'A' && c <= 'F');
        if (!digit)
            return fallback;
    }
    if (hex.length() == 6)
        hex = "FF" + hex;
    return juce::Colour::fromString(hex);
}

std::vector<MidiGuideLayer> buildMidiGuideLayers(
    const DocumentMidiGuides &snapshot, int selectedIndex, bool masterVisible,
    const HostTempoMap &tempoMap,
    const std::function<juce::String(const DocumentMidiGuideRef &)> &colourFor)
{
    std::vector<MidiGuideLayer> layers;
    layers.reserve(snapshot.guides.size());

    int index = 0;
    for (const auto &ref : snapshot.guides)
    {
        MidiGuideLayer layer;
        layer.sourceId = ref.id;
        layer.trackKey = ref.trackKey;
        layer.trackName = ref.trackName;
        layer.role = ref.role;
        layer.colour = colourFor ? colourFor(ref) : ref.colour;
        layer.visible = masterVisible && ref.visible;
        layer.active = index == selectedIndex;
        layer.host = ref.host;
        layer.drawn = index < kMaxDrawnMidiGuideSources;
        layer.notes = ref.notes;
        layer.order = ref.order;
        if (ref.guide != nullptr)
            layer.ghosts = midiGuideGhostsFor(*ref.guide, tempoMap);
        layers.push_back(std::move(layer));
        ++index;
    }
    return layers;
}

namespace
{
bool sameGhost(const MidiGuideGhost &a, const MidiGuideGhost &b)
{
    return std::abs(a.startHostSeconds - b.startHostSeconds) < 1.0e-9 &&
           std::abs(a.endHostSeconds - b.endHostSeconds) < 1.0e-9 &&
           std::abs(a.pitch - b.pitch) < 1.0e-9 && a.label == b.label;
}

bool sameLayer(const MidiGuideLayer &a, const MidiGuideLayer &b)
{
    if (a.sourceId != b.sourceId || a.trackKey != b.trackKey ||
        a.trackName != b.trackName || a.role != b.role ||
        a.colour != b.colour || a.visible != b.visible ||
        a.active != b.active || a.host != b.host || a.drawn != b.drawn ||
        a.notes != b.notes || a.order != b.order ||
        a.ghosts.size() != b.ghosts.size())
        return false;
    for (std::size_t i = 0; i < a.ghosts.size(); ++i)
        if (!sameGhost(a.ghosts[i], b.ghosts[i]))
            return false;
    return true;
}
} // namespace

bool midiGuideLayersEqual(const std::vector<MidiGuideLayer> &a,
                          const std::vector<MidiGuideLayer> &b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!sameLayer(a[i], b[i]))
            return false;
    return true;
}

std::size_t midiGuideLayerInView(const MidiGuideLayer &layer, double startProject,
                                 double endProject,
                                 double timelineDisplayOffsetSeconds)
{
    if (startProject > endProject)
        return 0;

    std::size_t count = 0;
    for (const auto &ghost : layer.ghosts)
    {
        const double ghostStart = midiGuideGhostProjectSeconds(
            ghost.startHostSeconds, timelineDisplayOffsetSeconds);
        const double ghostEnd = midiGuideGhostProjectSeconds(
            ghost.endHostSeconds, timelineDisplayOffsetSeconds);
        // Inclusive overlap, same rule as countMidiGuideGhostsInProjectWindow.
        if (ghostEnd < startProject || ghostStart > endProject)
            continue;
        ++count;
    }
    return count;
}

std::vector<MidiGuideSourceReport> midiGuideSourceReports(
    const std::vector<MidiGuideLayer> &layers, double startProject,
    double endProject, double timelineDisplayOffsetSeconds)
{
    std::vector<MidiGuideSourceReport> reports;
    reports.reserve(layers.size());
    for (const auto &layer : layers)
    {
        MidiGuideSourceReport report;
        report.sourceId = layer.sourceId;
        report.trackKey = layer.trackKey;
        report.trackName = layer.trackName;
        report.role = layer.role;
        report.colour = layer.colour;
        report.visible = layer.visible;
        report.active = layer.active;
        report.host = layer.host;
        report.drawn = layer.drawn;
        report.notes = layer.notes;
        report.inView = midiGuideLayerInView(layer, startProject, endProject,
                                             timelineDisplayOffsetSeconds);
        report.painted = layer.paintedLast;
        reports.push_back(std::move(report));
    }
    return reports;
}
