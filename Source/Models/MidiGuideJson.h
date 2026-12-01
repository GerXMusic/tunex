// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include <juce_core/juce_core.h>
#include "MidiGuide.h"

/**
 * One guide as JSON, shared by the two places that persist it: the per-track
 * sidecar (MidiGuidePersistence) and the document state inside the ARA archive
 * (MidiGuideDocumentState, V9/D-411). There is one writer and one reader, so a
 * guide written by either path reads back with the same fields and the same
 * validation; storing it in the project must not invent a second format.
 *
 * The entry is an object; the caller owns the surrounding object (sidecar:
 * `trackKey` + `guides`; document: `projectId` + `guides`). `trackKey` and
 * `origin` are additive entry fields only the document state writes: the
 * document has one list for every track, so each entry has to say whose it is,
 * and `origin` keeps the storage provenance ("document" | "live" | "legacy" |
 * "file"). A sidecar passes them empty and its bytes stay exactly as before.
 *
 * Numbers are written with 17 significant digits: that round-trips every finite
 * double through JUCE's JSON parser, so a stored guide comes back bit for bit
 * (V9 measures "same rows and same notes").
 */
namespace midiGuideJson
{
juce::String number(double value);
juce::String quoted(const juce::String& text);

// True when every note coordinate and pitch/velocity is finite (a NaN or an
// infinity inside a note must not reach the archive).
bool notesAreFinite(const GuideSource& guide);

// One entry object. `ownerTrackKey`/`origin` may be empty (sidecar).
juce::String guideEntry(const GuideSource& guide,
                        const juce::String& ownerTrackKey = {},
                        const juce::String& origin = {});

// Reads one entry object. On failure `why` says what is wrong and the returned
// value is false; the GuideSource is left usable but partial. `ownerTrackKey`
// and `origin` come back empty when the entry does not carry them (a sidecar
// entry of an older build).
bool parseGuideEntry(const juce::var& entry, GuideSource& guide,
                     juce::String& ownerTrackKey, juce::String& origin,
                     juce::String& why);
} // namespace midiGuideJson
