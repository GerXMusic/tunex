// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "MidiGuide.h"
#include "Project.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

class MidiGuidePersistence;

/**
 * Document-level MIDI guides (R5b of the guide-integration fix, D-356).
 *
 * A guide covers the whole track (SCOPE=A), so it cannot live in a Project:
 * a Project is one modification/region, and selecting another item used to
 * leave the plug-in with no guide at all (measured in R5: item 4 -> 111
 * ghosts, items 1 and 2 -> 0). This is the same move the notes made in N1
 * (D-340): one document-level store, one immutable published snapshot.
 *
 * The snapshot POINTS at the canonical GuideSource objects the store owns. It
 * copies no note and no vector: two publications with no change return the
 * SAME shared_ptr, and every reference in it is the very object the store
 * holds (identity, not equality). The store is the owner and the only writer;
 * nothing here knows about the active item.
 *
 * MULTI-TRACK (V2, D-401/D-402). The store keeps one bucket per OWNER track
 * (the key of its sidecar, Models/TrackIdentity.h) and publishes the union of
 * all of them. The bound track is the HOST: only its guides may be applied,
 * and importing/removing writes only its bucket. Guides of other tracks are
 * read-only ghosts. The per-modification copy (Project::getMidiGuides, JSON
 * "midiGuides") stays only as a compatibility cache: it is what older builds
 * and the host archive read, and it is the one-time migration source. It is
 * written from here and never read by the UI (SourceGuard_midi-guides).
 *
 * Axes: the guide is in quarter notes (MidiGuide.h); it becomes host seconds
 * through HostTempoMap, and the canvas turns host into project seconds with the
 * offset it publishes (the same rule as frameForRegion, D-350).
 *
 * ONE GUIDE PER TRACK (V7, D-406). The source is the TRACK, not the item: the
 * ReaScript folds every MIDI item of the track into one `reaper:<GUID>` file.
 * A pre-V7 per-item id (`reaper:<GUID>:<take>`) is no longer published at all
 * (V8, D-409 §4): it named an item, and the row of a track is its track guide.
 * Union entries are also per source track: two ORIGINS of the same track are
 * one row (companion > reaper > file).
 *
 * ONE PROJECT (V8, D-409). A guide belongs to the project it was measured in.
 * The ReaScript stamps `project_id` on every live JSON and writes the identity
 * of the open project to `guides/live/project.json`; while that identity is
 * known, only its guides are published (see setLiveProject). Order (D-410): the
 * rows follow the DAW, the source track's `track_ordinal` first.
 */
struct DocumentMidiGuideRef
{
    // Canonical guide the store owns; never a copy. Shared so a snapshot stays
    // valid even when a later publication replaces the store's entry.
    std::shared_ptr<const GuideSource> guide;
    juce::String id;
    juce::String label;
    int notes = 0;
    juce::String origin; // "live" | "file" | "legacy" | "document"

    // V7/D-406: WHERE the guide was published from, as opposed to `origin`
    // above (which is how the store holds it). Values: "companion" | "reaper" |
    // "file", the precedence order. Exactly one ref per source track is
    // published, so the row of a track is the highest-precedence source of it.
    // The companion plug-in plugs in by writing its guide with
    // `kind`/id origin "companion": nothing else has to change.
    juce::String sourceOrigin;

    // D-401 §2: additive per-source state. `trackKey` is the OWNER (the sidecar
    // bucket), `trackName` the origin track; `order` is the stable draw order.
    juce::String trackKey;
    juce::String trackName;
    juce::String role;   // lead | harmony | double | adlib | otra
    juce::String colour; // "#RRGGBB" (ARA colour may override it in the view)
    bool visible = true;
    int order = 0;
    bool host = false; // owner is the bound track: this ref may be applied
    // V8/D-409-D-410: the project the guide belongs to and the source track's
    // place in the DAW (0 = unknown). The store already filtered and ordered by
    // them; they are published so a test can read what was decided.
    juce::String projectId;
    int trackOrdinal = 0;
};

struct DocumentMidiGuides
{
    juce::String trackKey; // host track key of this snapshot (compatibility)
    std::vector<DocumentMidiGuideRef> guides;
    // Unique refs only: the same source_id in two buckets is one guide.
    int totalNotes = 0;
    int guideCount() const { return static_cast<int>(guides.size()); }
    bool empty() const { return guides.empty(); }
    int indexOf(const std::string& guideId) const;
    const GuideSource* guideAt(int index) const;
    // D-401 §7: only the host's guide is writable; the rest are read-only.
    bool canApplyAt(int index) const;
};

using DocumentMidiGuidesPtr = std::shared_ptr<const DocumentMidiGuides>;

/**
 * The only owner and writer of the document's guides.
 *
 * Ownership (R5d, D-358): the store belongs to the DOCUMENT controller
 * (PitchNetDocumentController), not to the editor. The editor only borrows it
 * while it is open; closing and reopening the window in the same process keeps
 * the guides, because the store outlives the view. A new document controller is
 * a new document and starts empty.
 *
 * Lifecycle:
 *  - observeProjects() tells the store which Projects the document has (the
 *    plug-in publishes them with the note index). A Project that dies is
 *    released with releaseProject(); when the LAST observed Project dies the
 *    document is gone and every bucket empties, so nothing refers to a dead
 *    Project. Item changes release nothing, which is exactly the R5 fix.
 *  - bindTrack() makes a track the HOST. The key is STABLE (TrackIdentity.h):
 *    the same track keeps the same key when the host recreates its region
 *    sequence. Another key is another OWNER, not another document: its bucket
 *    is created/loaded and the previous buckets are KEPT (D-401 §2).
 *  - importFromProject() adopts a Project's legacy "midiGuides" once, into the
 *    host bucket (or the "" bucket when no track is bound yet).
 */
class DocumentMidiGuideStore
{
public:
    DocumentMidiGuideStore() = default;
    ~DocumentMidiGuideStore() = default;

    DocumentMidiGuideStore(const DocumentMidiGuideStore&) = delete;
    DocumentMidiGuideStore& operator=(const DocumentMidiGuideStore&) = delete;

    // True when there was a previous host (the bound track changed). An empty
    // key means "no document published" and keeps every bucket (clip mode must
    // not wipe the track's guides). The same key is a no-op, so a recreated
    // RegionSequence with a stable key does not lose the guides. Another key
    // loads its own sidecar and adopts the Project caches only on the FIRST
    // bind; nothing is deleted (D-401 §2).
    bool bindTrack(const juce::String& trackKey);

    // The Projects of the current document, deduplicated. Empty is ignored: a
    // publication with no regions is not "every Project died".
    void observeProjects(std::vector<const Project*> projects);

    // Drops the Project from the document. When it was the last one observed,
    // the document is gone: every bucket is released and the snapshot rebuilt
    // empty. Returns true when the store had guides to release.
    bool releaseProject(const Project* project);

    // One-time migration of the per-modification "midiGuides" copy, into the
    // host bucket (or "" when no track is bound). A guide already known by id
    // is not duplicated (the store is the truth). A Project is imported at most
    // once, so removing a guide does not resurrect it from the stale cache.
    bool importFromProject(const Project& project);

    // Live-file merge (syncLiveMidiGuides, R10/D-363; re-routed in V5/D-405):
    // same id replaces when the CONTENT HASH differs (never the note count; the
    // hash now includes the origin name and the label). A new id is appended to
    // the bucket of the guide's ORIGIN track (`trackKeyFor` = "name:<track>",
    // D-405 §2), never to the host's bucket just because it was scanned; a live
    // JSON without `track_name` still goes to the host bucket, as before. Only
    // the ids the LAST AUTHORITATIVE scan contributed to a bucket can be
    // removed from it, and only when the new authoritative scan no longer
    // brings them. A live id found in a bucket that is not its origin is a copy
    // the pre-V5 sync left in the host's bucket: it is dropped (D-405 §7) and
    // its id is reported by getLastPrunedLiveIds(). Never touches the UI.
    bool syncLive(const std::vector<GuideSource>& liveGuides,
                  bool authoritative = false);

    // C1: enable the verified route, even if the host binding is not ready.
    // The token is issued by this document's host adapter, never by a sender.
    void useVerifiedGuideDelivery();
    void setVerifiedGuideSession(const juce::String& session);
    bool usesVerifiedGuideDelivery() const { return verifiedGuideRouteOnly; }
    std::uint64_t getVerifiedGuideChanges() const { return verifiedGuideChanges; }
    bool acceptVerifiedGuideCommit(const juce::String& envelope,
                                   const juce::String& hostTrackGuid);
    bool setCompanionPresences(juce::StringArray names);
    const juce::StringArray& getCompanionPresences() const { return companionPresences; }

    // A file import into the HOST bucket: replaces the guide with that id or
    // appends it. Returns its published index, -1 if it had nothing to add.
    int upsert(GuideSource guide, const juce::String& origin = "file");

    // Removes from the HOST bucket only; a ref owned by another track returns
    // false (read-only, D-401 §7). An index that is valid today. D-405 §4: a
    // live guide also takes its JSON out of guides/live, but only when the scan
    // attributed the guide to the host track: another track's file is never
    // deleted, and a manual import has no live file to delete.
    bool removeAt(int index);
    void clear();

    // Folder the ReaScript writes its per-source JSON to, so removeAt can take
    // the file with the guide (D-405 §4). Empty = no file deletion.
    void setLiveDirectory(const juce::File& directory) {
        liveDirectory = directory;
    }

    // V8/D-409: identity of the project the live folder belongs to, as the
    // ReaScript wrote it (`project.json`). While it is known, a guide that a
    // live source brought for ANOTHER project is not published, cannot be
    // applied and does not count for a row; a pre-V8 live guide (no project) is
    // treated the same way, because "old guides are of no use" (author,
    // 2026-11-29). An explicit .mid import has no project either and is kept:
    // it was a user action, not a stale file. An EMPTY id means "no identity
    // known" (no .lua has run here since V8) and filters nothing, so a project
    // whose script was never re-run keeps the behaviour it had.
    //
    // V9/D-411: `modifiedAtMs` is the project.json file time. A live folder
    // written AFTER this document opened was written by a .lua run in the open
    // project (the script reads EnumProjects(-1)), so its guides are a delivery
    // for THIS document. A folder older than the document is the last project's
    // and is not published. 0 = no marker to compare (no project.json).
    void setLiveProject(const juce::String& projectIdIn,
                        juce::int64 modifiedAtMs = 0) {
        if (projectIdIn == liveProjectId && modifiedAtMs == liveDeliveryMs)
            return;
        liveProjectId = projectIdIn;
        liveDeliveryMs = modifiedAtMs;
        markDirty();
        publish();
    }
    const juce::String& getLiveProject() const { return liveProjectId; }

    // --- Document state: the guides live in the project (V9, D-411) --------
    // The ARA archive section (doStore/doRestoreObjectsToStream) is what the
    // host saves with the .rpp. When a document controller owns this store it
    // turns these on: the document's own state is the only read source and the
    // live folder is a delivery channel (see setLiveProject).
    void setDocumentTruthOnly(bool enabled) { documentTruthOnly = enabled; }
    bool isDocumentTruthOnly() const { return documentTruthOnly; }
    void setDocumentOpenedAt(juce::int64 ms) { documentOpenedAtMs = ms; }
    juce::int64 getDocumentOpenedAt() const { return documentOpenedAtMs; }

    // Replaces every bucket with the archive's state. `text` empty (or an
    // archive without a guide section, or one that does not parse) leaves the
    // store empty but REMEMBERED: "this project was opened and has no guides",
    // which is what stops the next live scan from adopting another project's
    // folder. Never merges with what memory held.
    void restoreDocumentState(const juce::String& text, bool sectionPresent = false);
    // V9/D-411: the archive restore runs INSIDE the host's save/restore
    // callback. Parsing and publishing rows there stops the document project
    // from restoring at all (measured in REAPER: any v5 archive with one
    // published row with notes never analysed, while the same archive with the
    // row hidden or without notes restored fine). This stages the section and
    // applies it on first use (publish, save, live sync), outside that callback.
    void stageDocumentState(const juce::String& text, bool sectionPresent = false);
    void applyPendingDocumentState();
    // The archive section to write. Always a valid blob, empty list included:
    // an explicit empty list is a saved project without guides.
    juce::String serializeDocumentState() const;
    bool hasDocumentState() const { return documentStateRestored; }
    bool isDocumentStateAuthoritative() const { return documentStateAuthoritative; }
    const juce::String& getDocumentProjectId() const {
        return documentProjectId;
    }

    // Per-source visibility (D-401 §6): view state, settable on any row, so it
    // is written to every bucket that carries the guide. Returns true when a
    // value changed.
    bool setGuideVisible(const std::string& guideId, bool visible);
    // Additive display alias, persisted with the guide. Returns true when it
    // changed; an empty alias restores the derived name.
    bool setDisplayAlias(const std::string& guideId, const std::string& alias);

    // --- Disk persistence (R7 D-360, R11f D-370) --------------------------
    // One sidecar per TRACK KEY (owner), and nothing else names the file. The
    // store owns the guides, so it is also the only writer. A document
    // fingerprint may arrive after bindTrack (sources are created later than
    // the editor in some hosts), which is why setDocumentKey() retries the load
    // of every bucket; it is recorded in the files but is NOT part of a path.
    // A new fingerprint is a new VIEW of the same document, so setDocumentKey
    // ADOPTS the tracks' files instead of clearing: the in-memory guides stay
    // and the files' guides replace by id. An empty key means "no document
    // published", and then nothing is read or written (clip mode must not
    // invent a file).
    void setPersistence(MidiGuidePersistence* persistenceIn) {
        persistence = persistenceIn;
    }
    void setDocumentKey(const juce::String& projectKey);
    const juce::String& getDocumentKey() const { return documentKey; }

    // Writes every bucket with a non-empty track key now (host included).
    // Called on host save so a save is also a flush. Returns true when at least
    // one file was written.
    bool flushPersistence();

    // Rejected or unwritable sidecar: the UI consumes this once and shows it.
    // Empty when the last load/save was fine. peekPersistenceWarning() reads it
    // without consuming (guide_debug, V3/D-374).
    juce::String takePersistenceWarning();
    const juce::String& peekPersistenceWarning() const {
        return persistenceWarning;
    }
    // Host bucket only: the sidecar answered, so it is the truth.
    bool isFromDisk() const;
    bool isDiskAuthoritative() const;
    // Host bucket (or ""): ids contributed by its last authoritative scan.
    const std::vector<std::string>& getLastLiveIds() const;
    // D-405 §7: live ids the last scan moved out of a bucket that did not own
    // them (the pre-V5 mis-routing). guide_debug publishes them; the list is
    // rebuilt by every scan.
    const std::vector<std::string>& getLastPrunedLiveIds() const {
        return prunedLiveIds;
    }
    // V7/D-406: pre-V7 per-item ids the last scan retired because the same
    // track also published its track-level guide. Same lifetime as above.
    const std::vector<std::string>& getLastSupersededLiveIds() const {
        return supersededLiveIds;
    }

    // Compatibility cache: writes the HOST bucket's guides into one live
    // Project so the existing archive/JSON keeps carrying them. Only called
    // from here, never the read path (D-401 §2: not the union).
    bool writeCompatCache(Project& project) const;
    bool writeCompatCache(std::vector<Project*>& projects) const;

    // Rebuilds the immutable snapshot when something changed; otherwise returns
    // the same publication. Every rebuild bumps generation(), so a view can
    // tell "the store has nothing" from "the view has not refreshed yet".
    const DocumentMidiGuidesPtr& publish();
    const DocumentMidiGuidesPtr& snapshot() const { return published; }
    std::uint64_t generation() const { return publishedGeneration; }

    // The published UNION: one entry per source_id, in stable order.
    int size() const;
    bool empty() const { return size() == 0; }
    const GuideSource* at(int index) const;
    const GuideSource* findById(const std::string& guideId) const;
    bool canApplyAt(int index) const;
    int countObservedProjects() const {
        return static_cast<int>(observedProjects.size());
    }
    // The HOST track key (compatibility; D-401 §2).
    const juce::String& getTrackKey() const { return trackKey; }

private:
    struct Entry
    {
        std::shared_ptr<const GuideSource> guide;
        juce::String origin;
    };

    // One owner track: its sidecar state and its live-scan history (D-401).
    struct Bucket
    {
        std::vector<Entry> entries;
        std::vector<std::string> lastLiveIds;
        bool guidesFromDisk = false;
        bool diskAuthoritative = false;
    };

    struct UnionEntry
    {
        const Entry* entry = nullptr;
        const juce::String* trackKey = nullptr;
        bool host = false;
    };

    // The bucket of the bound track, or the "" bucket when no track is bound.
    Bucket& hostBucket();
    const Bucket& hostBucketConst() const;
    std::vector<UnionEntry> unionEntries() const;
    // V7/D-406: the per-source-track filter applied to the union (one row per
    // track, highest origin precedence, track-level id over per-item id).
    std::vector<UnionEntry> oneRowPerTrack(std::vector<UnionEntry> out) const;
    // V8/D-409-D-410: the project filter (only the open project's guides) and
    // the DAW row order (the source track's ordinal, top of the project first).
    std::vector<UnionEntry>
    inCurrentProjectAndDawOrder(std::vector<UnionEntry> out) const;
    bool belongsToLiveProject(const GuideSource& guide,
                              const juce::String& origin) const;
    // V9/D-411: may a live guide enter the document? Freshness of the live
    // folder against the moment this document opened, or the same project the
    // document already stores. Non-live entries are not asked.
    bool liveGuideMayEnter(const GuideSource& guide) const;
    // The document already has a row for that source track (another id): the
    // stored guide is the row and a live of the same track never adds a second.
    bool trackHasStoredRow(const juce::String& trackIdentity,
                           const std::string& exceptId) const;
    // One live guide's owner bucket: its origin track when known, the host's
    // when the JSON has no `track_name` (D-405 §2).
    juce::String ownerKeyFor(const GuideSource& guide) const;
    static const Entry* findInBucket(const Bucket& bucket,
                                     const std::string& guideId);
    // Copies of a live id that a bucket does not own: the pre-V5 sync wrote
    // every scan into the host's bucket, so the sidecars of one track carried
    // the guides of the others (measured: `name:Lead` had Armonia1/Principal).
    bool pruneLiveCopies(juce::String ownerKey, const std::string& guideId,
                         std::vector<juce::String>& touched);
    void adoptVerifiedTrackSources(const juce::String& ownerKey,
                                  const juce::String& guid);

    // Appends or replaces by id inside one bucket; returns index and change.
    std::pair<int, bool> addOrReplace(Bucket& bucket, GuideSource guide,
                                      const juce::String& origin);
    void markDirty() { dirty = true; }

    // Disk helpers: validate/adopt the bucket's sidecar, then migrate the
    // legacy Project cache only when there is no usable sidecar.
    bool loadBucketFromDisk(Bucket& bucket, const juce::String& key);
    bool persistBucket(Bucket& bucket, const juce::String& key);
    bool importFromObservedProjects();

    std::map<juce::String, Bucket> buckets;
    std::vector<const Project*> observedProjects;
    std::vector<const Project*> importedProjects;
    juce::String trackKey; // host; "" = no track bound yet
    DocumentMidiGuidesPtr published;
    std::uint64_t publishedGeneration = 0;
    bool dirty = true;
    int anonymousIds = 0;

    MidiGuidePersistence* persistence = nullptr;
    juce::String documentKey;
    juce::String liveProjectId; // V8/D-409: project the live folder belongs to
    juce::int64 liveDeliveryMs = 0; // V9/D-411: project.json file time
    bool documentTruthOnly = false; // V9/D-411: document controller owns it
    bool documentStateRestored = false; // V9/D-411: archive section seen
    bool documentStateAuthoritative = false; // V9/D-411: section present (even empty) -> archive is the truth
    juce::String pendingDocumentText;   // staged section, applied on first use
    bool pendingDocumentSectionPresent = false;
    bool hasPendingDocumentState = false;
    juce::String documentProjectId;     // project id stored with the guides
    bool verifiedGuideRouteOnly = false;
    juce::String verifiedGuideSession;
    std::uint64_t verifiedGuideChanges = 0;
    juce::StringArray companionPresences;
    std::map<std::pair<juce::String, juce::String>, juce::int64> verifiedGuideRevisions;
    juce::int64 documentOpenedAtMs = 0; // wall clock at open (freshness)
    juce::String persistenceWarning;
    juce::File liveDirectory; // guides/live, for removeAt (D-405 §4)
    std::vector<std::string> prunedLiveIds; // last scan's mis-routed copies
    std::vector<std::string> supersededLiveIds; // last scan's retired per-item ids
};
