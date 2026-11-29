// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "DocumentMidiGuides.h"
#include "HostTempoMap.h"
#include "MidiGuideGhosts.h"

#include <functional>
#include <vector>

/**
 * One drawable guide source (V3, D-401/D-403).
 *
 * The store publishes N refs; this is the VIEW of one of them, with the ghosts
 * already in host seconds and the style the painter needs. It holds no Project
 * and no ARA object, so an item change cannot move a layer (the painter applies
 * the offset, D-356).
 *
 * Fields:
 *  - sourceId/trackKey/trackName/role/colour: identity and style as published
 *    (D-402) plus the ARA override, if any, applied by the caller;
 *  - visible: effective = master (editor tick) && per-source `visible`;
 *  - active: the row the inspector/panel has selected; drawn last and the only
 *    one whose contour is redrawn above the active notes;
 *  - host: the owner track can be applied; the rest are read-only (D-401 §7);
 *  - drawn: inside the 8-source cap of D-401 §6. The store and the panel keep
 *    every source; only the canvas is capped.
 *  - ghosts: host seconds; empty only when the guide has no usable note.
 *  - paintedLast: measurement only, written by the painter.
 */
struct MidiGuideLayer
{
    juce::String sourceId;
    juce::String trackKey;
    juce::String trackName;
    juce::String role;
    juce::String colour;
    bool visible = true;
    bool active = false;
    bool host = false;
    bool drawn = false;
    int notes = 0;
    int order = 0;
    std::vector<MidiGuideGhost> ghosts;
    int paintedLast = 0;
};

/**
 * Per-source numbers published by guide_debug (V3, D-403): what the panel and
 * the canvas know about one source. `inView` is geometric (visible time window,
 * pitch ignored) and `painted` is what the painter really drew, so a visible
 * source must report painted == inView (the V4b rule).
 */
struct MidiGuideSourceReport
{
    juce::String sourceId;
    juce::String trackKey;
    juce::String trackName;
    juce::String role;
    juce::String colour;
    bool visible = false;
    bool active = false;
    bool host = false;
    bool drawn = false;
    int notes = 0;
    std::size_t inView = 0;
    int painted = 0;
};

// D-401 §6: the canvas draws at most the first 8 sources of the stable order.
constexpr int kMaxDrawnMidiGuideSources = 8;

// "name:<trackName>" of the source track, or empty when unknown. It is only the
// identity for role/colour (the apply permission is the owner's, D-401 §3).
juce::String midiGuideSourceTrackKey(const juce::String &trackName);

// "#RRGGBB" (D-401 §5) as an opaque colour. juce::Colour::fromString alone
// reads six hex digits as ALPHA 00 in this JUCE, so the '#' is normalised here
// instead of every caller doing it. Empty or malformed input keeps `fallback`.
juce::Colour midiGuideColour(const juce::String &text,
                             juce::Colour fallback = juce::Colour(0xFF35C4CF));

// Publication order, one layer per ref. `colourFor` may override the published
// fallback (the ARA host colour, D-401 §5); empty keeps the ref's colour.
// `active` is the selected index, or none when it is negative/out of range.
std::vector<MidiGuideLayer> buildMidiGuideLayers(
    const DocumentMidiGuides &snapshot, int selectedIndex, bool masterVisible,
    const HostTempoMap &tempoMap,
    const std::function<juce::String(const DocumentMidiGuideRef &)> &colourFor =
        {});

// Equality of the drawable state (not of paintedLast, which is measurement).
bool midiGuideLayersEqual(const std::vector<MidiGuideLayer> &a,
                          const std::vector<MidiGuideLayer> &b);

// Overlap rule shared with countMidiGuideGhostsInProjectWindow: inclusive on
// both ends, an inverted window counts nothing.
std::size_t midiGuideLayerInView(const MidiGuideLayer &layer, double startProject,
                                 double endProject,
                                 double timelineDisplayOffsetSeconds);

// One report per layer, in publication order.
std::vector<MidiGuideSourceReport> midiGuideSourceReports(
    const std::vector<MidiGuideLayer> &layers, double startProject,
    double endProject, double timelineDisplayOffsetSeconds);
