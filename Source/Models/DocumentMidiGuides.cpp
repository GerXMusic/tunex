// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "DocumentMidiGuides.h"

#include "MidiGuideLive.h"
#include "MidiGuidePersistence.h"
#include "MidiGuideSourceRules.h"
#include "MidiGuideSourceStyle.h"

#include <algorithm>
#include <set>

namespace
{
// The compat cache only needs to know whether the Project already carries the
// document's guides: writing identical values would mark the Project modified
// for nothing.
bool cacheMatches(const std::vector<GuideSource>& cache,
                  const std::vector<GuideSource>& wanted)
{
    if (cache.size() != wanted.size())
        return false;
    for (std::size_t i = 0; i < cache.size(); ++i)
    {
        if (cache[i].id != wanted[i].id || cache[i].label != wanted[i].label ||
            cache[i].kind != wanted[i].kind ||
            cache[i].notes.size() != wanted[i].notes.size())
            return false;
    }
    return true;
}

// Entries the live folder owns: see MidiGuideSourceRules.h.
using midiGuideRules::isLiveManagedEntry;
using midiGuideRules::isPerItemReaperId;
using midiGuideRules::trackGroupKeyFor;
} // namespace

int DocumentMidiGuides::indexOf(const std::string& guideId) const
{
    for (std::size_t i = 0; i < guides.size(); ++i)
        if (guides[i].id == juce::String(guideId))
            return static_cast<int>(i);
    return -1;
}

const GuideSource* DocumentMidiGuides::guideAt(int index) const
{
    if (index < 0 || index >= guideCount())
        return nullptr;
    return guides[static_cast<std::size_t>(index)].guide.get();
}

bool DocumentMidiGuides::canApplyAt(int index) const
{
    return index >= 0 && index < guideCount() &&
           guides[static_cast<std::size_t>(index)].host;
}

DocumentMidiGuideStore::Bucket& DocumentMidiGuideStore::hostBucket()
{
    // "" is the bucket of guides that arrived before any track was bound (a
    // live sync in clip mode); bindTrack adopts it (D-401 §2).
    return buckets[trackKey];
}

juce::String
DocumentMidiGuideStore::ownerKeyFor(const GuideSource& guide) const
{
    // D-405 §2: the ORIGIN track names the bucket, with the same `name:` shape
    // TrackIdentity.h uses for the host, so a host called `Lead` and a live
    // guide whose `track_name` is `Lead` meet in the same bucket. Old JSON
    // without `track_name` cannot say, and keeps the pre-V5 behaviour: the
    // host's bucket.
    auto key = midiGuideSource::trackKeyFor(guide);
    if (key.isEmpty())
        key = trackKey;
    return key;
}

const DocumentMidiGuideStore::Entry* DocumentMidiGuideStore::findInBucket(
    const Bucket& bucket, const std::string& guideId)
{
    for (const auto& entry : bucket.entries)
        if (entry.guide->id == guideId)
            return &entry;
    return nullptr;
}

bool DocumentMidiGuideStore::pruneLiveCopies(
    juce::String ownerKey, const std::string& guideId,
    std::vector<juce::String>& touched)
{
    // V5/D-405 §7: the pre-V5 sync wrote every scanned guide into hostBucket(),
    // so the host's sidecar carried the other tracks' guides (measured:
    // `name:Lead` held `03-Lead-MIDI`, `Armonia1` and `Principal`). The live
    // file is the truth and names its origin track; a live-managed copy of the
    // same id in any other bucket is that mistake and goes. A manual import is
    // not live-managed and is never touched.
    bool pruned = false;
    for (auto& item : buckets)
    {
        if (item.first == ownerKey)
            continue;
        auto& entries = item.second.entries;
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            if (entries[i].guide->id != guideId ||
                !isLiveManagedEntry(entries[i].guide, entries[i].origin))
                continue;
            if (std::find(prunedLiveIds.begin(), prunedLiveIds.end(), guideId) ==
                prunedLiveIds.end())
                prunedLiveIds.push_back(guideId);
            entries.erase(
                entries.begin() +
                static_cast<std::vector<Entry>::difference_type>(i));
            if (std::find(touched.begin(), touched.end(), item.first) ==
                touched.end())
                touched.push_back(item.first);
            pruned = true;
            break; // one entry per id and bucket
        }
    }
    return pruned;
}

const DocumentMidiGuideStore::Bucket&
DocumentMidiGuideStore::hostBucketConst() const
{
    const auto found = buckets.find(trackKey);
    if (found != buckets.end())
        return found->second;
    static const Bucket empty;
    return empty;
}

bool DocumentMidiGuideStore::isFromDisk() const
{
    return hostBucketConst().guidesFromDisk;
}

bool DocumentMidiGuideStore::isDiskAuthoritative() const
{
    return hostBucketConst().diskAuthoritative;
}

const std::vector<std::string>& DocumentMidiGuideStore::getLastLiveIds() const
{
    return hostBucketConst().lastLiveIds;
}

std::vector<DocumentMidiGuideStore::UnionEntry>
DocumentMidiGuideStore::unionEntries() const
{
    // Stable order: owner key lexicographic, then the bucket's own order (which
    // is the sidecar/scan order). One entry per source_id: the same guide in
    // two buckets is one ref, and the HOST's copy is the one kept, because it
    // is the only one that can be applied (D-401 §2/§7).
    std::vector<UnionEntry> out;
    std::map<std::string, std::size_t> indexById;
    for (const auto& item : buckets)
    {
        // With no track bound the "" bucket IS the host bucket (hostBucket),
        // so its guides stay applicable exactly as before V2.
        const bool isHost = item.first == trackKey &&
            (!verifiedGuideRouteOnly || midiGuideRules::isVerifiedReaperTrackKey(trackKey));
        for (const auto& entry : item.second.entries)
        {
            const auto found = indexById.find(entry.guide->id);
            if (found == indexById.end())
            {
                indexById.emplace(entry.guide->id, out.size());
                out.push_back(UnionEntry{&entry, &item.first, isHost});
                continue;
            }
            auto& existing = out[found->second];
            if (isHost && !existing.host)
            {
                // Keep the union position; take the host's guide and owner.
                existing.entry = &entry;
                existing.trackKey = &item.first;
                existing.host = true;
            }
        }
    }

    return inCurrentProjectAndDawOrder(oneRowPerTrack(std::move(out)));
}

std::vector<DocumentMidiGuideStore::UnionEntry>
DocumentMidiGuideStore::inCurrentProjectAndDawOrder(
    std::vector<UnionEntry> out) const
{
    if (verifiedGuideRouteOnly || !liveProjectId.isEmpty())
    {
        std::vector<UnionEntry> kept;
        kept.reserve(out.size());
        for (auto& united : out)
            if (belongsToLiveProject(*united.entry->guide, united.entry->origin))
                kept.push_back(united);
        out.swap(kept);
    }

    // V8/D-410: the rows follow the DAW, top of the project first. The ordinal
    // comes from the .lua (`track_ordinal`); a guide with no ordinal (a .mid
    // import, a pre-V8 JSON) has no place in the DAW and goes after the ones
    // that do, keeping the stable order it already had.
    std::stable_sort(out.begin(), out.end(),
                     [](const UnionEntry& a, const UnionEntry& b)
                     {
                         const int left = a.entry->guide->trackOrdinal;
                         const int right = b.entry->guide->trackOrdinal;
                         const bool leftKnown = left > 0;
                         const bool rightKnown = right > 0;
                         if (leftKnown != rightKnown)
                             return leftKnown;
                         if (leftKnown && left != right)
                             return left < right;
                         return false;
                     });
    return out;
}

std::vector<DocumentMidiGuideStore::UnionEntry>
DocumentMidiGuideStore::oneRowPerTrack(std::vector<UnionEntry> out) const
{
    // V7/D-406: a row is a SOURCE TRACK, not a guide. Group the union by the
    // stable identity of the source track and keep, per group:
    //  - the highest origin precedence (companion > reaper > file), and
    //  - inside that origin, the TRACK-level id over any pre-V7 per-item id.
    // V8/D-409 §4: a per-item id is no longer a fallback "so its notes are not
    // lost". It named one item of a track whose guide is the track-level one;
    // the row of a track is its track guide, and the .lua rewrites the file
    // when it runs. So a per-item guide is never published, with or without a
    // track-level sibling.
    struct Group
    {
        int bestRank = 0;
        int chosen = -1; // index in `out` of the track-level winner
    };
    std::map<juce::String, Group> groups;
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        const auto& guide = *out[i].entry->guide;
        const auto identity = trackGroupKeyFor(guide, *out[i].trackKey);
        if (identity.isEmpty())
            continue; // no strong identity: its own row
        const int rank = midiGuideSource::precedenceRank(guide);
        const bool trackLevel = !isPerItemReaperId(juce::String(guide.id));

        auto& group = groups[identity];
        if (rank > group.bestRank)
        {
            group.bestRank = rank;
            group.chosen = trackLevel ? static_cast<int>(i) : -1;
            continue;
        }
        if (rank != group.bestRank)
            continue;
        if (trackLevel && group.chosen < 0)
            group.chosen = static_cast<int>(i);
    }

    std::vector<UnionEntry> filtered;
    filtered.reserve(out.size());
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        const auto& guide = *out[i].entry->guide;
        if (isPerItemReaperId(juce::String(guide.id)))
            continue; // V8/D-409 §4: an item is never a row
        const auto identity = trackGroupKeyFor(guide, *out[i].trackKey);
        if (identity.isEmpty())
        {
            filtered.push_back(out[i]);
            continue;
        }
        const auto found = groups.find(identity);
        if (found == groups.end())
        {
            filtered.push_back(out[i]);
            continue;
        }
        const auto& group = found->second;
        if (midiGuideSource::precedenceRank(guide) != group.bestRank)
            continue; // another origin of the same track wins
        if (group.chosen >= 0 && group.chosen != static_cast<int>(i))
            continue; // a track-level guide of this track is the row
        filtered.push_back(out[i]);
    }
    return filtered;
}

int DocumentMidiGuideStore::size() const
{
    return static_cast<int>(unionEntries().size());
}

bool DocumentMidiGuideStore::bindTrack(const juce::String& newTrackKey)
{
    if (newTrackKey == trackKey || (newTrackKey.isEmpty() && !verifiedGuideRouteOnly))
        return false;
    if (newTrackKey.isEmpty())
    {
        // No ARA selection: unbind the owner without discarding its guides.
        trackKey.clear();
        markDirty();
        return true;
    }

    // R5d (D-358): the key is stable (TrackIdentity.h), so the same track keeps
    // it across a RegionSequence recreation. V2/D-401: a DIFFERENT key is
    // another owner, not another document: its bucket is created/loaded and the
    // previous buckets stay, so the snapshot publishes the union.
    const bool hadHost = trackKey.isNotEmpty();

    if (!hadHost && !verifiedGuideRouteOnly)
    {
        // Guides that arrived before the track was known (a live sync in clip
        // mode) belong to whoever is bound first: adopt the "" bucket once.
        const auto orphan = buckets.find(juce::String());
        if (orphan != buckets.end())
        {
            auto& target = buckets[newTrackKey];
            for (const auto& entry : orphan->second.entries)
                addOrReplace(target, *entry.guide, entry.origin);
            // The scan history travels with the guides: if an authoritative
            // scan vouched for them, the next one may still retire them.
            for (const auto& id : orphan->second.lastLiveIds)
                if (std::find(target.lastLiveIds.begin(),
                              target.lastLiveIds.end(),
                              id) == target.lastLiveIds.end())
                    target.lastLiveIds.push_back(id);
            buckets.erase(orphan);
        }
    }

    trackKey = newTrackKey;
    if (verifiedGuideRouteOnly && midiGuideRules::isVerifiedReaperTrackKey(trackKey))
    {
        applyPendingDocumentState();
        adoptVerifiedTrackSources(trackKey, trackKey.fromFirstOccurrenceOf(":", false, false));
    }
    auto& bucket = hostBucket();
    markDirty();
    publish();

    if (!bucket.guidesFromDisk && !bucket.diskAuthoritative)
    {
        if (!loadBucketFromDisk(bucket, trackKey) && !hadHost)
        {
            // First open of an older project: the legacy Project cache is only
            // a migration source for the FIRST bound track (D-401 §2); another
            // track's bucket must not inherit the host's guides, or they would
            // become applicable from two owners.
            bool adopted = false;
            for (const auto* project : observedProjects)
                if (project != nullptr)
                    adopted = importFromProject(*project) || adopted;
            if (adopted)
                persistBucket(hostBucket(), trackKey);
        }
    }
    publish();

    return hadHost;
}

void DocumentMidiGuideStore::setDocumentKey(const juce::String& projectKey)
{
    if (projectKey == documentKey)
        return;
    documentKey = projectKey;

    // No document published yet (clip mode, or the host has not created the
    // audio sources): nothing is read or written under an unknown identity.
    if (documentKey.isEmpty() || trackKey.isEmpty())
        return;

    // R11f (D-370): a different document fingerprint is a different VIEW of the
    // same document, not another document. V2/D-401: retry the load of EVERY
    // bucket, not only the host's, because a bucket may have been created while
    // the fingerprint was still unknown.
    bool loadedAny = false;
    for (auto& item : buckets)
    {
        if (item.first.isEmpty() || item.second.guidesFromDisk ||
            item.second.diskAuthoritative)
            continue;
        loadedAny = loadBucketFromDisk(item.second, item.first) || loadedAny;
    }
    if (!loadedAny)
        importFromObservedProjects();

    // A guide that arrived before the view had a key (a live sync, a Project
    // migration) has not been written yet: materialise it under its track's
    // single path. persistBucket refuses an empty list without disk authority,
    // so this can never retire a good file.
    for (auto& item : buckets)
    {
        if (item.first.isEmpty() || item.second.diskAuthoritative ||
            item.second.entries.empty())
            continue;
        persistBucket(item.second, item.first);
    }

    publish();
}

bool DocumentMidiGuideStore::loadBucketFromDisk(Bucket& bucket,
                                                const juce::String& key)
{
    bucket.guidesFromDisk = false;
    bucket.diskAuthoritative = false;
    // V9/D-411: when a document controller owns the store the archive is the
    // only read source. The per-track sidecar is keyed by track NAME, which is
    // what showed one project's guides in another (D-409 §2).
    if (documentTruthOnly)
        return false;
    if (persistence == nullptr || documentKey.isEmpty() || key.isEmpty())
        return false;

    const auto result = persistence->load(documentKey, key);
    if (result.status == MidiGuideLoadResult::Status::rejected)
    {
        // A corrupt or foreign sidecar must not break the load: report it and
        // let the caller migrate from the Project cache as before R7.
        persistenceWarning = result.message;
        return false;
    }
    if (!result.usable())
        return false; // no file at all

    for (const auto& guide : result.guides)
        addOrReplace(bucket, guide, "document");
    bucket.guidesFromDisk = true; // authoritative, empty list included
    bucket.diskAuthoritative = true;
    markDirty();
    return true;
}

bool DocumentMidiGuideStore::importFromObservedProjects()
{
    bool adopted = false;
    for (const auto* project : observedProjects)
        if (project != nullptr)
            adopted = importFromProject(*project) || adopted;
    if (adopted && trackKey.isNotEmpty())
        persistBucket(hostBucket(), trackKey); // materialize the migration
    return adopted;
}

bool DocumentMidiGuideStore::persistBucket(Bucket& bucket,
                                           const juce::String& key)
{
    if (persistence == nullptr || documentKey.isEmpty() || key.isEmpty())
        return false;
    // Never create an empty sidecar out of nothing: a document save with no
    // guide must not shadow a legacy cache that has not been adopted yet.
    //
    // R11f (D-370): and never replace a good file with an empty list that only
    // means "this view has nothing in memory" - that is what would retire the
    // user's sidecar to .bak. An empty list IS written when the sidecar is
    // already the authority (the user removed the last guide, removeAt), so a
    // removal still sticks.
    if (!bucket.diskAuthoritative && bucket.entries.empty())
        return false;

    std::vector<GuideSource> guides;
    guides.reserve(bucket.entries.size());
    for (const auto& entry : bucket.entries)
        guides.push_back(*entry.guide);

    juce::String error;
    if (!persistence->save(documentKey, key, guides, &error))
    {
        if (error.isNotEmpty() && persistenceWarning.isEmpty())
            persistenceWarning = error;
        return false;
    }
    bucket.diskAuthoritative = true;
    return true;
}

bool DocumentMidiGuideStore::flushPersistence()
{
    bool wrote = false;
    for (auto& item : buckets)
        if (item.first.isNotEmpty())
            wrote = persistBucket(item.second, item.first) || wrote;
    return wrote;
}

juce::String DocumentMidiGuideStore::takePersistenceWarning()
{
    auto warning = persistenceWarning;
    persistenceWarning.clear();
    return warning;
}

void DocumentMidiGuideStore::observeProjects(std::vector<const Project*> projects)
{
    std::vector<const Project*> unique;
    for (const auto* project : projects)
        if (project != nullptr &&
            std::find(unique.begin(), unique.end(), project) == unique.end())
            unique.push_back(project);
    if (unique.empty())
        return; // a publication with no regions is not "every Project died"
    observedProjects = std::move(unique);
}

bool DocumentMidiGuideStore::releaseProject(const Project* project)
{
    if (project == nullptr)
        return false;

    observedProjects.erase(
        std::remove(observedProjects.begin(), observedProjects.end(), project),
        observedProjects.end());
    importedProjects.erase(
        std::remove(importedProjects.begin(), importedProjects.end(), project),
        importedProjects.end());

    // The verified ARA document owns the guides independently of its clips.
    if (verifiedGuideRouteOnly || !observedProjects.empty())
        return false;

    const bool hadGuides = !empty();
    clear();
    return hadGuides;
}

bool DocumentMidiGuideStore::importFromProject(const Project& project)
{
    if (std::find(importedProjects.begin(), importedProjects.end(), &project) !=
        importedProjects.end())
        return false;
    importedProjects.push_back(&project);

    // V9/D-411: when a v5 archive owned the document (even an empty one), its
    // guide section is the truth. A stale per-Project `midiGuides` cache must
    // not resurrect a deleted guide on reopen.
    if (documentStateAuthoritative)
        return false;

    // R7 (D-360): when the sidecar answered, it is the truth. A Project copy
    // is only the one-time migration source, and importing it next to a valid
    // sidecar is how a removed guide came back.
    if (hostBucketConst().guidesFromDisk)
        return false;
    bool adopted = false;
    auto& bucket = hostBucket();
    for (const auto& legacy : project.getMidiGuides())
    {
        // The store is the truth: a guide already known by id (a live import of
        // the same source) is not duplicated by the legacy copy.
        if (findById(legacy.id) != nullptr)
            continue;
        addOrReplace(bucket, legacy, "legacy");
        adopted = true;
    }
    return adopted;
}

bool DocumentMidiGuideStore::syncLive(
    const std::vector<GuideSource>& liveGuides, bool authoritative)
{
    if (verifiedGuideRouteOnly)
        return false;

    // V9/D-411: a staged archive section is applied before a live merge, so a
    // stored row is known to exist and a live of the same track never adds a
    // second one.
    applyPendingDocumentState();
    // Rebuilt by every scan: what THIS scan had to move out of a foreign bucket.
    prunedLiveIds.clear();
    supersededLiveIds.clear();

    bool changed = false;
    std::vector<juce::String> touched;
    std::map<juce::String, std::vector<std::string>> seenByKey;
    std::set<juce::String> trackLevelGuids;

    const auto touch = [&touched](const juce::String& key)
    {
        if (key.isNotEmpty() &&
            std::find(touched.begin(), touched.end(), key) == touched.end())
            touched.push_back(key);
    };

    for (const auto& live : liveGuides)
    {
        // V9/D-411: a live folder that is not a delivery for THIS document does
        // not enter at all: not published, not applied, not counted, not
        // remembered as "seen" by this scan.
        if (documentTruthOnly && !liveGuideMayEnter(live))
            continue;

        const auto key = ownerKeyFor(live);
        auto& seen = seenByKey[key];

        // A stored guide is the row of its source track. A live guide of the
        // same track with another id is the same row in another file shape, so
        // it is not added on top of the document's (D-411: the stored guide
        // wins over any live of the same track).
        if (documentStateRestored &&
            trackHasStoredRow(trackGroupKeyFor(live), live.id))
            continue;

        // One guide per identity and bucket: two files with the same source_id
        // (an old name left behind by an interrupted write) are one guide, and
        // the scanner already picked the deterministic winner.
        if (std::find(seen.begin(), seen.end(), live.id) != seen.end())
            continue;
        seen.push_back(live.id);

        // D-405 §2: the owner is the ORIGIN track, not the host. This is the
        // bug the real project measured: Principal and Armonia1 landed in the
        // Lead bucket, were marked `host`, and applying them moved the sung
        // notes of Lead.
        auto& target = buckets[key];
        const auto* existing = findInBucket(target, live.id);
        if (existing == nullptr ||
            midiGuideLive::contentHash(*existing->guide) !=
                midiGuideLive::contentHash(live))
        {
            addOrReplace(target, live, "live");
            changed = true;
            touch(key);
        }

        if (pruneLiveCopies(key, live.id, touched))
            changed = true;

        // V7/D-406: this track also published its TRACK-level guide, so the
        // per-item ids of the same GUID (pre-V7 files, or a sidecar written by
        // an older build) are the same source track and must not survive as
        // their own row.
        if (midiGuideLive::isTrackLevelReaperSourceId(juce::String(live.id)))
            trackLevelGuids.insert(
                midiGuideLive::trackGuidOfReaperSourceId(juce::String(live.id)));
    }

    if (!trackLevelGuids.empty())
    {
        for (auto& item : buckets)
        {
            auto& entries = item.second.entries;
            for (int i = static_cast<int>(entries.size()) - 1; i >= 0; --i)
            {
                const auto& entry = entries[static_cast<std::size_t>(i)];
                const juce::String id(entry.guide->id);
                if (!isPerItemReaperId(id) ||
                    !isLiveManagedEntry(entry.guide, entry.origin))
                    continue;
                if (trackLevelGuids.count(
                        midiGuideLive::trackGuidOfReaperSourceId(id)) == 0)
                    continue;
                supersededLiveIds.push_back(entry.guide->id);
                entries.erase(
                    entries.begin() +
                    static_cast<std::vector<Entry>::difference_type>(i));
                markDirty();
                changed = true;
                touch(item.first);
            }
        }
    }

    if (authoritative)
    {
        // V3/D-374: "no longer in the folder" only applies to ids the last
        // authoritative scan CONTRIBUTED to a bucket. A guide the sidecar loaded
        // (origin "document", kind "reascript") is the same guide, but no scan
        // has vouched for it yet. D-405 §2: each bucket has its own history, so
        // a scan retires only what it once brought to that bucket.
        for (auto& item : buckets)
        {
            auto& bucket = item.second;
            auto& seen = seenByKey[item.first];
            for (int i = static_cast<int>(bucket.entries.size()) - 1; i >= 0;
                 --i)
            {
                const auto& entry = bucket.entries[static_cast<std::size_t>(i)];
                if (!isLiveManagedEntry(entry.guide, entry.origin))
                    continue;
                if (std::find(bucket.lastLiveIds.begin(),
                              bucket.lastLiveIds.end(),
                              entry.guide->id) == bucket.lastLiveIds.end())
                    continue; // not contributed by a scan: not this scan's to remove
                if (std::find(seen.begin(), seen.end(), entry.guide->id) !=
                    seen.end())
                    continue;
                // Its file is gone: the guide goes with it (D-363).
                bucket.entries.erase(
                    bucket.entries.begin() +
                    static_cast<std::vector<Entry>::difference_type>(i));
                markDirty();
                changed = true;
                touch(item.first);
            }
            bucket.lastLiveIds = seen;
        }
    }

    if (changed)
    {
        markDirty();
        // The owner of every guide that moved or disappeared is rewritten, so a
        // sidecar never keeps a guide its track does not own (D-405 §7).
        for (const auto& key : touched)
            persistBucket(buckets[key], key);
    }
    return changed;
}

std::pair<int, bool> DocumentMidiGuideStore::addOrReplace(
    Bucket& bucket, GuideSource guide, const juce::String& origin)
{
    if (guide.id.empty())
        guide.id = "guide:" + std::to_string(anonymousIds++);
    for (std::size_t i = 0; i < bucket.entries.size(); ++i)
    {
        if (bucket.entries[i].guide->id == guide.id)
        {
            // Preserve the user's inline alias across re-imports/live updates.
            if (guide.displayAlias.empty() && !bucket.entries[i].guide->displayAlias.empty()) guide.displayAlias = bucket.entries[i].guide->displayAlias;
            auto stored = std::make_shared<GuideSource>(std::move(guide));
            bucket.entries[i].guide = std::move(stored);
            bucket.entries[i].origin = origin;
            markDirty();
            return {static_cast<int>(i), true};
        }
    }

    auto stored = std::make_shared<GuideSource>(std::move(guide));
    bucket.entries.push_back(Entry{std::move(stored), origin});
    markDirty();
    return {static_cast<int>(bucket.entries.size()) - 1, true};
}

int DocumentMidiGuideStore::upsert(GuideSource guide,
                                   const juce::String& origin)
{
    // The host's guide only: importing on one track never touches another
    // track's sidecar (D-401 §2).
    const auto added = addOrReplace(hostBucket(), std::move(guide), origin);
    if (verifiedGuideRouteOnly && midiGuideRules::isVerifiedReaperTrackKey(trackKey))
        ++verifiedGuideChanges;
    persistBucket(hostBucket(), trackKey);

    const auto& bucket = hostBucket();
    if (added.first < 0 ||
        added.first >= static_cast<int>(bucket.entries.size()))
        return -1;
    const auto id = bucket.entries[static_cast<std::size_t>(added.first)]
                        .guide->id;
    return publish()->indexOf(id);
}

bool DocumentMidiGuideStore::removeAt(int index)
{
    const auto unionList = unionEntries();
    if (index < 0 || index >= static_cast<int>(unionList.size()))
        return false;
    // D-401 §7: another track's guide is read-only from this editor.
    if (!unionList[static_cast<std::size_t>(index)].host)
        return false;

    const auto id = unionList[static_cast<std::size_t>(index)].entry->guide->id;
    const auto origin = unionList[static_cast<std::size_t>(index)].entry->origin;
    const auto guide = unionList[static_cast<std::size_t>(index)].entry->guide;
    const auto owner = *unionList[static_cast<std::size_t>(index)].trackKey;

    // The same source id may live in more than one bucket: the pre-V5 sync wrote
    // every scanned guide into the host bucket (see pruneLiveCopies), leaving a
    // copy behind in the host even after the guide moved to its origin track.
    // Erasing only the host copy leaves that copy in another bucket, and
    // serializeDocumentState() then writes it again -- the guide "comes back"
    // on reopen. Purge every bucket that carries the id.
    bool removed = false;
    for (auto& item : buckets)
    {
        auto& entries = item.second.entries;
        for (std::size_t i = 0; i < entries.size(); )
        {
            if (entries[i].guide->id != id &&
                !(item.first == owner && midiGuideRules::isVerifiedReaperTrackKey(owner)))
            {
                ++i;
                continue;
            }
            entries.erase(entries.begin() +
                          static_cast<std::vector<Entry>::difference_type>(i));
            removed = true;
            markDirty();
            persistBucket(item.second, item.first);
        }
    }
    if (!removed)
        return false;
    if (midiGuideRules::isVerifiedReaperTrackKey(owner))
        ++verifiedGuideChanges;

    // V5/D-405 §4: a live guide also lives in guides/live, and removing it
    // only from the store brought it back on the next scan. The file goes
    // too, but ONLY when the scan attributed the guide to the host track:
    // another track's file is never deleted. An old JSON with no
    // `track_name` has no owner to compare, and the scan did put it in the
    // host's bucket, so it is treated as the host's. No live folder known
    // (no scan in this process yet) means no file is touched.
    const auto originKey = midiGuideSource::trackKeyFor(*guide);
    if (!midiGuideRules::isVerifiedReaperTrackKey(owner) &&
        isLiveManagedEntry(guide, origin) &&
        (originKey.isEmpty() || originKey == trackKey) &&
        liveDirectory.getFullPathName().isNotEmpty() &&
        !midiGuideLive::retireLiveFile(liveDirectory, juce::String(id)) &&
        persistenceWarning.isEmpty())
        persistenceWarning =
            "the live guide file could not be removed: " +
            midiGuideLive::liveFileFor(liveDirectory, juce::String(id))
                .getFullPathName();
    return true;
}

bool DocumentMidiGuideStore::setGuideVisible(const std::string& guideId,
                                             bool visible)
{
    bool changed = false;
    for (auto& item : buckets)
    {
        auto& bucket = item.second;
        bool bucketChanged = false;
        for (auto& entry : bucket.entries)
        {
            if (entry.guide->id != guideId ||
                entry.guide->visible == visible)
                continue;
            auto copy = std::make_shared<GuideSource>(*entry.guide);
            copy->visible = visible;
            entry.guide = std::move(copy);
            bucketChanged = true;
            changed = true;
        }
        if (bucketChanged)
            persistBucket(bucket, item.first);
    }
    if (changed)
    {
        markDirty();
        publish();
    }
    return changed;
}

void DocumentMidiGuideStore::clear()
{
    // Deliberately does NOT persist: this is also the document-gone path
    // (releaseProject when the last Project dies, i.e. the host closing or
    // unloading the project). Writing here would erase the user's guide the
    // moment the project was closed.
    buckets.clear();
    observedProjects.clear();
    importedProjects.clear();
    // A staged archive section belongs to the document that is going away.
    hasPendingDocumentState = false;
    pendingDocumentText.clear();
    pendingDocumentSectionPresent = false;
    documentStateAuthoritative = false;
    documentStateRestored = false;
    verifiedGuideSession.clear();
    verifiedGuideRevisions.clear();
    markDirty();
    publish();
}

bool DocumentMidiGuideStore::writeCompatCache(Project& project) const
{
    const auto& bucket = hostBucketConst();
    std::vector<GuideSource> wanted;
    wanted.reserve(bucket.entries.size());
    for (const auto& entry : bucket.entries)
        wanted.push_back(*entry.guide);

    if (cacheMatches(project.getMidiGuides(), wanted))
        return false;

    project.setMidiGuides(std::move(wanted));
    return true;
}

bool DocumentMidiGuideStore::writeCompatCache(
    std::vector<Project*>& projects) const
{
    bool changed = false;
    std::vector<Project*> written;
    for (auto* project : projects)
    {
        if (project == nullptr ||
            std::find(written.begin(), written.end(), project) != written.end())
            continue;
        written.push_back(project);
        changed = writeCompatCache(*project) || changed;
    }
    return changed;
}

const DocumentMidiGuidesPtr& DocumentMidiGuideStore::publish()
{
    // V9/D-411: a staged archive section is applied here, on first use, never
    // inside the host's restore callback (see stageDocumentState).
    applyPendingDocumentState();
    if (published != nullptr && !dirty)
        return published;

    auto next = std::make_shared<DocumentMidiGuides>();
    next->trackKey = trackKey;
    const auto unionList = unionEntries();

    // V5/D-405 §5: colour by STABLE ORDER of the distinct source tracks, with no
    // hash. The FNV pick collided in the real project (`Principal` and
    // `Armonia1` came out with the same colour); an order gives the first eight
    // distinct tracks eight distinct colours and is still deterministic for a
    // given set of sources. Two takes of one track share the identity and the
    // colour. V8/D-410: the order is the ROW order (the DAW's), so the palette
    // runs down the list instead of following the lexicographic identity.
    std::map<juce::String, int> rankByIdentity;
    {
        int rank = 0;
        for (const auto& united : unionList)
        {
            const auto identity =
                midiGuideSource::identityFor(*united.entry->guide);
            if (rankByIdentity.emplace(identity, rank).second)
                ++rank;
        }
    }

    next->guides.reserve(unionList.size());
    int order = 0;
    for (const auto& united : unionList)
    {
        const auto& entry = *united.entry;
        DocumentMidiGuideRef ref;
        ref.guide = entry.guide;
        ref.id = juce::String(entry.guide->id);
        ref.label = juce::String(entry.guide->label);
        ref.notes = static_cast<int>(entry.guide->notes.size());
        ref.origin = entry.origin;
        ref.trackKey = *united.trackKey;
        ref.trackName = juce::String(entry.guide->trackName);
        ref.role = midiGuideSource::roleFor(*entry.guide);
        // V7/D-406: which origin published the row. `origin` above stays the
        // storage provenance ("live"/"document"/...) it always was.
        ref.sourceOrigin = midiGuideSource::originName(
            midiGuideSource::originOf(*entry.guide));
        ref.colour = midiGuideSource::colourForRank(
            rankByIdentity[midiGuideSource::identityFor(*entry.guide)]);
        ref.visible = entry.guide->visible;
        ref.order = order++;
        ref.host = united.host;
        ref.projectId = juce::String(entry.guide->projectId);
        ref.trackOrdinal = entry.guide->trackOrdinal;
        next->totalNotes += ref.notes; // unique refs: no double counting
        next->guides.push_back(std::move(ref));
    }
    published = std::move(next);
    ++publishedGeneration; // V3/D-374: a rebuild is a new store generation
    dirty = false;
    return published;
}

const GuideSource* DocumentMidiGuideStore::at(int index) const
{
    if (index < 0)
        return nullptr;
    const auto unionList = unionEntries();
    if (index >= static_cast<int>(unionList.size()))
        return nullptr;
    return unionList[static_cast<std::size_t>(index)].entry->guide.get();
}

bool DocumentMidiGuideStore::canApplyAt(int index) const
{
    const auto unionList = unionEntries();
    if (index < 0 || index >= static_cast<int>(unionList.size()))
        return false;
    return unionList[static_cast<std::size_t>(index)].host;
}

const GuideSource* DocumentMidiGuideStore::findById(
    const std::string& guideId) const
{
    for (const auto& item : buckets)
        for (const auto& entry : item.second.entries)
            if (entry.guide->id == guideId)
                return entry.guide.get();
    return nullptr;
}
