// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "MidiGuide.h"

/**
 * Role, origin track key and colour of one guide SOURCE (V2, D-401/D-402).
 *
 * Pure model code: no Project, no ARA object, no UI. The store publishes these
 * values per ref and the view draws them in V3; nothing here paints.
 *
 * Role (D-401 §4) comes from the name of the track the notes were imported
 * FROM (`track_name` in the live JSON), never from the owner track: in B2 the
 * origin is `Lead` (lead) and the owner is `v2 - stem` (otra). Old JSON has no
 * `track_name`; the label is used instead. Normalisation is lowercase, split
 * on everything that is not [a-z0-9], exact token match; `harm` + digits is
 * harmony. No content heuristics (no notes, no duration, no density).
 *
 * Colour (D-401 §5): the ARA track colour is only available for tracks the
 * ARA document sees (a MIDI origin track usually is not one). Everywhere else
 * the colour is a deterministic palette pick over the track part of the
 * source id (`reaper:<trackGUID>`), so the same track always gets the same
 * colour, two takes of it share it, and it does not change between sessions.
 */
namespace midiGuideSource
{
// "lead" | "harmony" | "double" | "adlib" | "otra" (D-401 §4).
juce::String roleForName(const juce::String &sourceName);

// trackName when present, label otherwise (old live JSON, D-401 §3).
juce::String roleFor(const GuideSource &guide);

// `name:<trackName>` of the SOURCE track, or empty when the name is unknown.
// Used for role/colour only: the apply permission is the owner's (D-401 §3).
juce::String trackKeyFor(const GuideSource &guide);

// Deterministic "#RRGGBB" from `reaper:<trackGUID>` (or `fallbackName` when
// the id is not parseable), FNV-1a 32 over the identity, modulo the palette.
juce::String colourForSourceId(const juce::String &sourceId,
                               const juce::String &fallbackName = {});

// The eight fixed colours (D-401 §5), in index order.
juce::StringArray palette();
} // namespace midiGuideSource
