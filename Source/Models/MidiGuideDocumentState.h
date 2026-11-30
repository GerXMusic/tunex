// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "MidiGuide.h"

#include <vector>

/**
 * The document's MIDI guides as they travel with the PROJECT (V9, D-411).
 *
 * Until V9 the guides were only in `guides\live` (a global folder) and in a
 * per-track sidecar keyed by track NAME, so opening another project with a
 * homonymous track showed the previous project's guides (D-409). The ARA
 * document archive is what the host saves with the .rpp and gives back on
 * reopen; it is per project by construction, so the published guides are
 * stored THERE and the archive is the truth. `guides\live` keeps being the
 * delivery channel of the ReaScript, not the store.
 *
 * One record per stored entry: the owner track key (the store's bucket, so a
 * track keeps its sidecar identity), the storage origin ("document" | "live" |
 * "legacy" | "file") and the guide itself (id, label, kind, track name,
 * project, DAW ordinal, visibility and its notes in quarters). Colour and role
 * are not duplicated: they are what the store derives from the track name and
 * the DAW order, and both inputs round-trip, so the published row comes back
 * the same (D-401 §3/§5, D-410).
 *
 * The entry is the same object the sidecar writes (MidiGuideJson), with the two
 * additive fields the document needs because it holds every track in one list.
 * The blob is versioned on its own (format 2); an archive section written by a
 * newer format is rejected whole and the store falls back to "no guides"
 * instead of interpreting half of it.
 */
namespace midiGuideDocument
{
inline constexpr int kFormatVersion = 2;

struct Record
{
    juce::String trackKey;
    juce::String origin; // "document" | "live" | "legacy" | "file"
    GuideSource guide;
};

struct State
{
    juce::String projectId; // project the guides were delivered from; "" = unknown
    std::vector<Record> records;
};

// The JSON text stored in the archive's guide section. Always a valid document,
// even with no records: an explicit empty list is what says "this project was
// saved without guides" and stops a later open from adopting a live folder.
juce::String serialize(const State& state);

// Reads that text. False + `why` when it is not this format or a record is
// malformed; nothing is applied then.
bool parse(const juce::String& text, State& state, juce::String& why);
} // namespace midiGuideDocument
