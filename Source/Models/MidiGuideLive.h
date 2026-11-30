// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"
#include "MidiGuide.h"

#include <map>
#include <string>
#include <vector>

/**
 * Live guides on disk (R10 of the guide-integration fix, D-363).
 *
 * The ReaScript drops one JSON snapshot per track in
 * %APPDATA%/TuneX/guides/live; this module is the only reader of that folder
 * and answers three questions the sync needs:
 *
 *  - IDENTITY. Before R10 the id was `reaper:<track GUID>:<item position>:
 *    <take>`, so moving the item produced a NEW id and the re-run left the old
 *    guide alive next to the new one (two guides for one track). R10 dropped
 *    the position but kept the take: `reaper:<track GUID>:<take>`, still one
 *    guide per ITEM, so an author who split a guide into spaced items got one
 *    row per item. V7 (D-406) closed that: the unit is the TRACK, and the id
 *    is `reaper:<track GUID>` (two fields), one file per track, every MIDI
 *    item of the track folded into the same note list. V8 (D-409 §4) stops
 *    READING the three-field ids altogether: they named an item, the author's
 *    rule is one row per track, and the .lua rewrites them when it runs. The
 *    pre-R10 positional ids are recognised (isLegacyReaperSourceId) and ignored
 *    the same way.
 *
 *  - CHANGE. The sync compares a CONTENT HASH (start, end, pitch, velocity of
 *    every note), never the note count: moving a note without changing how
 *    many there are is a real change and must replace the guide. The hash is
 *    also what the editor remembers as "last applied" (lastAppliedHash), so
 *    the panel can say whether the guide changed since it was applied.
 *
 *  - COST. Scanning is polled. mtime + size of each file is the fast path: a
 *    file that did not change is not parsed again, only its cached notes are
 *    reused. The cache is keyed by path and pruned when a file disappears.
 */
namespace midiGuideLive
{
// FNV-1a 64 over the bit pattern of every start, end, pitch and velocity, in
// store order, then over the origin name and the label. Stable for a given
// guide; two different guides are not expected to collide (a 64-bit hash is
// enough for a poll decision).
//
// D-405 §3: the origin name and the label are part of the identity. Before
// this, renaming a track (and re-running the .lua) changed nothing the sync
// compared, so the guide kept the old name until the notes moved: measured
// with `Principal`/`Armonia1` renamed in the real project.
juce::String contentHash(const GuideSource& guide);

// Canonical live id: no position, no timestamp. An empty `takeKey` is the
// TRACK guide (`reaper:<GUID>`, V7/D-406); any other value is the pre-V7
// per-item id (`reaper:<GUID>:<take>`), still recognised for compatibility.
// `takeKey` is the take name (or "midi" when it is empty); ':' is replaced so
// the field shape of the id survives any take name. ReaScript mirrors this.
juce::String stableSourceId(const juce::String& trackGuid,
                            const juce::String& takeKey = {});

// True for the two-field TRACK id `reaper:<GUID>` (V7/D-406).
bool isTrackLevelReaperSourceId(const juce::String& sourceId);

// True for the pre-V7 per-item id `reaper:<GUID>:<take>` (V8/D-409 §4). The
// scanner no longer keeps them "so their notes are not lost": a row per item is
// a row that is not the track, and the author's rule is that only the guides of
// this project (one per track) may appear.
bool isPerItemReaperSourceId(const juce::String& sourceId);

// The `<GUID>` of either reaper shape (track-level or per-item); empty when the
// id is not a reaper live id. It is the group key of the per-track precedence:
// two ids with the same GUID are the same source track.
juce::String trackGuidOfReaperSourceId(const juce::String& sourceId);

// True for the pre-R10 shape `reaper:<GUID>:<position>:<take>`, where the
// third field is a number. Those files are ignored by the scanner.
bool isLegacyReaperSourceId(const juce::String& sourceId);

// File the ReaScript writes for one source: `guide_<slug>.json` inside the live
// folder, `slug` being the id with every character outside [A-Za-z0-9_.-]
// replaced by '_' (exactly the .lua's `gsub("[^%w%-_%.]", "_")`). D-405 §4.
juce::File liveFileFor(const juce::File& directory, const juce::String& sourceId);

// Identity of the project the live folder belongs to (V8, D-409). The ReaScript
// writes `project.json` beside the guides (the name does not match
// `guide_*.json`, so no reader mistakes it for one) with the project's GUID
// kept in its own extended state, plus the name and the path REAPER reports.
// `found` false = no .lua has run in this folder since V8: then the store does
// NOT filter anything, because it has no project to compare against.
struct ProjectInfo
{
    bool found = false;
    juce::String id;
    juce::String name;
    juce::String path;
    // V9/D-411: project.json's file time. Compared with the moment the
    // document opened to tell a fresh delivery (the .lua just ran in the open
    // project) from the previous project's folder. 0 = no marker file.
    juce::int64 modifiedTimeMs = 0;
};

ProjectInfo readProjectInfo(const juce::File& directory);

// Removes that file with the script's care: renamed out of the scanner's
// pattern first and deleted afterwards, so a scan running at the same time
// never reads half a removal; a direct delete is the fallback. True when the
// file is gone (or was never there); false when it could not be removed.
bool retireLiveFile(const juce::File& directory, const juce::String& sourceId);

// What the panel shows for one guide: coverage in host seconds (the notes are
// in quarters, the tempo map is the host's) and whether the notes differ from
// the hash the user last applied. An empty lastAppliedHash means "never
// applied": no warning, by design.
struct Status
{
    int notes = 0;
    double hostStartSeconds = 0.0;
    double hostEndSeconds = 0.0;
    juce::String updatedAt;
    juce::String hash;
    bool changedSinceApply = false;
};

Status statusFor(const GuideSource& guide, const HostTempoMap& tempo,
                 const juce::String& lastAppliedHash);

// Polls one live folder. Owns the mtime/size cache, so create one per editor
// (or per document) and keep it between syncs.
class LiveDirectoryScanner
{
public:
    struct Result
    {
        // False when the folder does not exist (first run, another machine):
        // the caller must then NOT treat the list as authoritative, or an
        // empty scan would delete guides that were loaded from the sidecar.
        bool directoryExists = false;
        // V8/D-409: identity of the project the folder belongs to, when the
        // ReaScript has written it. `found` false = nothing to filter by.
        ProjectInfo project;
        std::vector<GuideSource> guides;
        int rejected = 0; // file present but unreadable/invalid
        int ignored = 0;  // pre-R10 positional id
        // V8/D-409 §4: pre-V7 per-item ids (`reaper:<GUID>:<take>`). Kept by
        // the old scanner "so their notes are not lost"; now dropped like the
        // positional ones, because the unit is the track.
        int obsolete = 0;
        // V7/D-406: per-item ids dropped because the same track also has its
        // track-level guide. They are not deleted here (the file is the
        // user's); they simply cannot become a second row.
        int superseded = 0;
        int reRead = 0;   // files parsed this scan
        int reused = 0;   // files served from the mtime+size cache
    };

    Result scan(const juce::File& directory);
    void reset() { cache.clear(); }

private:
    struct Cached
    {
        juce::int64 modified = 0;
        juce::int64 size = -1;
        GuideSource source;
    };

    std::map<juce::String, Cached> cache;
};
} // namespace midiGuideLive
