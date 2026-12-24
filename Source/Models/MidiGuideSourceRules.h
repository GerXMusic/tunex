// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "MidiGuide.h"
#include "MidiGuideLive.h"
#include "MidiGuideSourceStyle.h"

#include <memory>

/**
 * The small predicates that decide how a guide is grouped and whose file it is,
 * shared by the two translation units that implement DocumentMidiGuideStore
 * (DocumentMidiGuides.cpp: buckets/union/one row; MidiGuideDocumentStore.cpp:
 * document state and live delivery, V9/D-411). They were file-local; they are
 * rules of the guide contract (D-405 §7, V7/D-406), not of one file.
 */
namespace midiGuideRules
{
inline juce::String verifiedReaperTrackKey(const juce::String& guid)
{
    if (!guid.matchesWildcard("{????????-????-????-????-????????????}", false))
        return {};
    const auto hex = guid.removeCharacters("{}-");
    if (hex.length() != 32 || !hex.containsOnly("0123456789abcdefABCDEF") ||
        hex.containsOnly("0"))
        return {};
    return "reaper-track:" + guid.toUpperCase();
}

inline bool isVerifiedReaperTrackKey(const juce::String& key)
{
    return key.startsWith("reaper-track:");
}

// Entries the live folder owns: the ones the sync has written (origin "live"),
// and the ones a sidecar round trip kept as origin "document" while still being
// a live snapshot (kind "reascript"/"companion"). A .mid import, a legacy cache
// migration or a document-only guide is never removed by a scan.
inline bool isLiveManagedEntry(const std::shared_ptr<const GuideSource>& guide,
                               const juce::String& origin)
{
    if (origin == "live")
        return true;
    if (origin != "document")
        return false;
    return guide->kind == "reascript" || guide->kind == "companion";
}

// V7/D-406: a pre-V7 id (`reaper:<GUID>:<take>`, and the older positional one)
// names ONE item; `reaper:<GUID>` names the track. The store treats the first
// as superseded by the second of the same GUID.
inline bool isPerItemReaperId(const juce::String& id)
{
    return id.startsWith("reaper:") &&
           midiGuideLive::trackGuidOfReaperSourceId(id).isNotEmpty() &&
           !midiGuideLive::isTrackLevelReaperSourceId(id);
}

// V7/D-406: the key that says "same source track" across origins. The origin
// track NAME is the strong identity (`name:<track>`, the same shape the owner
// bucket uses), because every origin writes it. Without a name, the GUID of a
// `reaper:`/`companion:` id still names the track; a `file:<hash>` id does not
// (each file has its own hash), so such a guide has no strong identity and
// keeps its own row: hiding it would drop its notes for a guess.
inline juce::String trackGroupKeyFor(const GuideSource& guide,
                                    const juce::String& ownerKey = {})
{
    // 0.6.6: a .mid file imported in the host track's bucket keeps its own
    // file/track/channel identity. Returning ownerKey first collapsed every
    // imported track of one project into the selected item's bucket (only the
    // first track appeared in Layers). The .mid source ids are already unique
    // per track and channel.
    const juce::String id(guide.id);
    if (id.startsWith("file:"))
        return id;

    if (isVerifiedReaperTrackKey(ownerKey))
        return ownerKey;

    auto key = midiGuideSource::trackKeyFor(guide);
    if (key.isNotEmpty())
        return key;

    const int colon = id.indexOfChar(':');
    if (colon <= 0)
        return {};
    const auto prefix = id.substring(0, colon);
    if (prefix != "reaper" && prefix != "companion")
        return {};
    const auto rest = id.substring(colon + 1);
    const int second = rest.indexOfChar(':');
    const auto guid = (second > 0 ? rest.substring(0, second) : rest).trim();
    return guid.isEmpty() ? juce::String() : prefix + ":" + guid;
}
} // namespace midiGuideRules
