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
 * D-405 §6 adds the Spanish names the real project uses: `principal` is lead,
 * `armonia`/`harmonia` (with optional digits, `Armonia1`) and `coro` are
 * harmony. D-406 fixes the four names of the multi-guide project: `Harm 1`,
 * `Harm 2`, `Low Harm` and `High Harm` are all `harmony`; the 1/2 and
 * low/high distinction is carried by the TRACK NAME (a row is one track), not
 * by a new role, so the vocabulary stays the five values above.
 *
 * Colour (D-401 §5, changed in D-405 §5): the ARA track colour is only
 * available for tracks the ARA document sees (a MIDI origin track usually is
 * not one). Everywhere else the colour comes from a fixed eight-colour palette
 * in the STABLE ORDER of the published sources (D-405 §5): no hash, so the
 * first eight distinct origin tracks are eight different colours instead of
 * colliding by FNV. The legacy `colourForSourceId` is kept for old callers and
 * tests; it picks a palette slot from a hash and is not what the store
 * publishes any more.
 *
 * ORIGIN (V7, D-406): where the guide was published from. One track has one
 * guide; when two origins name the same track, the store publishes the one
 * with the highest precedence (companion > reaper > file) and hides the other.
 */
namespace midiGuideSource
{
// V7/D-406: who published the guide. The integer values ARE the precedence.
enum class SourceOrigin
{
    companion = 3, // the TuneX companion plug-in (`companion:` / kind)
    reaper = 2,    // the ReaScript, or any `reaper:` live id
    file = 1       // a .mid import or an old per-project cache
};

// By `kind` first (it survives a sidecar round trip) and by id prefix second.
SourceOrigin originOf(const GuideSource &guide);
int precedenceRank(const GuideSource &guide);     // 3 | 2 | 1
juce::String originName(SourceOrigin origin);     // "companion" | "reaper" | "file"

// "lead" | "harmony" | "double" | "adlib" | "otra" (D-401 §4, D-405 §6).
juce::String roleForName(const juce::String &sourceName);

// trackName when present, label otherwise (old live JSON, D-401 §3).
juce::String roleFor(const GuideSource &guide);

// `name:<trackName>` of the SOURCE track, or empty when the name is unknown.
// Used for role/colour and, since D-405 §2, for the OWNER bucket of a live
// guide (the same shape TrackIdentity.h uses for the host).
juce::String trackKeyFor(const GuideSource &guide);

// Stable identity of the source track for colour and ordering: `name:<track>`
// when known, otherwise the `reaper:<trackGUID>` part of the id, the label, or
// the id, in that order. Two takes of one track share it.
juce::String identityFor(const GuideSource &guide);

// Palette slot by stable rank (D-405 §5): rank 0..7 are eight distinct colours.
juce::String colourForRank(int rank);

// V6/D-407: the ONE colour rule of the layers panel, shared by its two
// sections. With "Use DAW Track Color" on, the DAW colour of the row's track
// wins when there is one (the guides inherit it from the track they will
// tune); with it off - or when the DAW sent no colour - the row keeps its
// local colour (instances: the neutral the canvas uses; guides: colourForRank's
// stable-order palette). No hash is involved on this path.
juce::String colourForRow(bool useDawTrackColour, const juce::String &dawColour,
                          const juce::String &localColour);

// Deterministic "#RRGGBB" from `reaper:<trackGUID>` (or `fallbackName` when
// the id is not parseable), FNV-1a 32 over the identity, modulo the palette.
// Legacy (pre-D-405) pick; the published colour is colourForRank.
juce::String colourForSourceId(const juce::String &sourceId,
                               const juce::String &fallbackName = {});

// The eight fixed colours (D-401 §5), in index order.
juce::StringArray palette();
} // namespace midiGuideSource
