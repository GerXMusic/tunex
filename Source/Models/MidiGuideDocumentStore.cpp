// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V9 (D-411): the document's guide state. It lives in the ARA archive the host
// saves with the project, so opening a project shows ITS guides without the
// ReaScript, and the live folder is only the delivery channel. Split out of
// DocumentMidiGuides.cpp to keep that file under the modularity ratchet; it is
// the same class (DocumentMidiGuideStore), and the bucket/union rules stay
// there.

#include "DocumentMidiGuides.h"

#include "MidiGuideDocumentState.h"
#include "MidiGuideJson.h"
#include "MidiGuideSourceRules.h"

void DocumentMidiGuideStore::useVerifiedGuideDelivery()
{
    if (!verifiedGuideRouteOnly)
        markDirty();
    verifiedGuideRouteOnly = true;
}

void DocumentMidiGuideStore::setVerifiedGuideSession(const juce::String& session)
{
    useVerifiedGuideDelivery();
    applyPendingDocumentState();
    if (verifiedGuideSession != session)
    {
        verifiedGuideSession = session;
        verifiedGuideRevisions.clear();
    }
}

bool DocumentMidiGuideStore::acceptVerifiedGuideCommit(const juce::String& envelope,
                                                       const juce::String& hostTrackGuid)
{
    applyPendingDocumentState();
    if (verifiedGuideSession.isEmpty())
        return false;

    juce::var message;
    if (juce::JSON::parse(envelope, message).failed() || !message.isObject())
        return false;

    const auto format = message.getProperty("format", {});
    const auto revision = message.getProperty("revision", {});
    const auto instance = message.getProperty("instance", {});
    if (!format.isInt() || static_cast<int>(format) != 1 ||
        message.getProperty("operation", {}).toString() != "commit" ||
        message.getProperty("session", {}).toString() != verifiedGuideSession ||
        !instance.isString() || instance.toString().isEmpty() ||
        (!revision.isInt() && !revision.isInt64()))
        return false;
    const auto revisionNumber = static_cast<juce::int64>(revision);
    if (revisionNumber <= 0)
        return false;

    const auto ownerKey = midiGuideRules::verifiedReaperTrackKey(hostTrackGuid);
    if (ownerKey.isEmpty() || ownerKey != midiGuideRules::verifiedReaperTrackKey(
            message.getProperty("trackGuid", {}).toString()))
        return false;

    const auto payload = message.getProperty("guide", {});
    const auto notes = payload.getProperty("notes", {});
    const auto* entries = notes.getArray();
    if (entries == nullptr)
        return false;
    for (const auto& entry : *entries)
    {
        const auto* fields = entry.getArray();
        if (fields == nullptr || fields->size() != 4)
            return false;
        for (const auto& field : *fields)
            if (!field.isDouble() && !field.isInt() && !field.isInt64())
                return false;
    }

    GuideSource guide;
    juce::String unusedTrackKey, unusedOrigin, why;
    if (!midiGuideJson::parseGuideEntry(payload, guide, unusedTrackKey, unusedOrigin, why))
        return false;

    const auto prefix = guide.kind == "companion" ? "companion:" :
                        guide.kind == "reascript" ? "reaper:" : "";
    const auto guid = hostTrackGuid.toUpperCase();
    if (*prefix == '\0' || !juce::String(guide.id).equalsIgnoreCase(prefix + guid))
        return false;

    for (const auto& note : guide.notes)
        if (!(note.startQuarter < note.endQuarter) || note.pitch < 0.0f || note.pitch > 127.0f ||
            !(note.velocity >= 0.0f && note.velocity <= 1.0f))
            return false;

    auto& lastRevision = verifiedGuideRevisions[{ownerKey, prefix + instance.toString()}];
    if (revisionNumber <= lastRevision)
        return false;

    guide.id = (prefix + guid).toStdString();
    guide.normalise();
    adoptVerifiedTrackSources(ownerKey, guid);
    auto& target = buckets[ownerKey];
    if (const auto* previous = findInBucket(target, guide.id))
        guide.visible = previous->guide->visible;
    addOrReplace(target, std::move(guide), "document");
    lastRevision = revisionNumber;
    ++verifiedGuideChanges;
    return true;
}

bool DocumentMidiGuideStore::setCompanionPresences(juce::StringArray names)
{
    if (names == companionPresences)
        return false;
    companionPresences = std::move(names);
    return true;
}

void DocumentMidiGuideStore::adoptVerifiedTrackSources(const juce::String& ownerKey,
                                                        const juce::String& guid)
{
    // V9 used name buckets. A saved track-level source can join the verified
    // bucket by GUID now that the host has vouched for this track. A name or
    // other legacy source on its own is still insufficient.
    auto& target = buckets[ownerKey];
    const auto reaperId = "reaper:" + guid;
    const auto companionId = "companion:" + guid;
    for (auto& item : buckets)
    {
        if (item.first == ownerKey)
            continue;
        auto& entries = item.second.entries;
        for (auto it = entries.begin(); it != entries.end();)
        {
            const juce::String id(it->guide->id);
            const auto canonical = id.equalsIgnoreCase(reaperId) ? reaperId :
                                   id.equalsIgnoreCase(companionId) ? companionId : juce::String();
            if (it->origin != "document" || canonical.isEmpty())
            {
                ++it;
                continue;
            }
            if (const auto sourceId = canonical.toStdString(); !findInBucket(target, sourceId))
            {
                auto saved = *it->guide;
                saved.id = sourceId;
                addOrReplace(target, std::move(saved), "document");
            }
            it = entries.erase(it);
        }
    }
}

bool DocumentMidiGuideStore::belongsToLiveProject(const GuideSource& guide,
                                                  const juce::String& origin) const
{
    if (verifiedGuideRouteOnly)
        return origin != "live";
    // V9/D-411: the document's own state is published as saved. It is not a
    // live guide and does not depend on the folder's project identity. What the
    // document does not have never reaches this point: a live guide of another
    // project is stopped at the door by syncLive (liveGuideMayEnter), so entry
    // and publication cannot disagree.
    if (documentStateRestored && origin == "document")
        return true;

    if (liveProjectId.isEmpty())
        return true; // no project identity known: filter nothing (D-409)
    if (!guide.projectId.empty())
        return juce::String(guide.projectId) == liveProjectId;
    // No project recorded in the guide. A live guide (origin "live", or a
    // sidecar entry whose kind says a live source wrote it) is the stale file
    // of a project the .lua ran in before V8, and the author's rule is that old
    // guides are of no use; an explicit .mid import is the user's action and
    // stays.
    const bool liveManaged =
        origin == "live" ||
        (origin == "document" &&
         (guide.kind == "reascript" || guide.kind == "companion"));
    return !liveManaged;
}

bool DocumentMidiGuideStore::liveGuideMayEnter(const GuideSource& guide) const
{
    // V9/D-411. Two ways a live guide can be this document's:
    //
    // 1. DELIVERY. The live folder was written after the document opened, and
    //    the .lua reads EnumProjects(-1): it ran in the open project. The
    //    marker's own id is the project the files belong to. A folder older
    //    than the document is the previous project's and is not published, and
    //    a folder with NO marker is a pre-V8 one: not a delivery either. The
    //    .lua from V8 on always writes project.json.
    // 2. REFRESH. The document already stores guides of a known project and the
    //    live folder belongs to that same project (its project.json says so).
    //    The stored row is the row; the live of the same id may refresh content
    //    (the .lua is the delivery channel for that project).
    const auto guideProject = juce::String(guide.projectId).trim();
    if (documentOpenedAtMs == 0)
        return liveProjectId.isEmpty() || guideProject == liveProjectId; // no project document
    if (liveDeliveryMs == 0)
        return false; // no marker: a pre-V8 folder is not a delivery for this one
    if (liveDeliveryMs >= documentOpenedAtMs)
        return liveProjectId.isEmpty() || guideProject == liveProjectId;
    if (documentStateRestored && documentProjectId.isNotEmpty() &&
        liveProjectId == documentProjectId)
        return guideProject == documentProjectId;
    return false;
}

bool DocumentMidiGuideStore::trackHasStoredRow(
    const juce::String& trackIdentity, const std::string& exceptId) const
{
    if (trackIdentity.isEmpty())
        return false;
    for (const auto& item : buckets)
        for (const auto& entry : item.second.entries) {
            if (entry.guide->id == exceptId)
                continue; // the same guide: its content may be refreshed
            if (entry.origin == "document" &&
                midiGuideRules::trackGroupKeyFor(*entry.guide) == trackIdentity)
                return true;
        }
    return false;
}

void DocumentMidiGuideStore::stageDocumentState(const juce::String& text,
                                                bool sectionPresent)
{
    // V9/D-411: remembered now (a document with its own state, even empty), but
    // NOT parsed here: this runs inside the host's archive restore, and a
    // published row at that point stops the document project from restoring.
    documentStateRestored = true;
    documentStateAuthoritative = sectionPresent;
    pendingDocumentText = text;
    pendingDocumentSectionPresent = sectionPresent;
    hasPendingDocumentState = true;
}

void DocumentMidiGuideStore::applyPendingDocumentState()
{
    if (!hasPendingDocumentState)
        return;
    hasPendingDocumentState = false;
    auto text = pendingDocumentText;
    auto sectionPresent = pendingDocumentSectionPresent;
    pendingDocumentText.clear();
    pendingDocumentSectionPresent = false;
    restoreDocumentState(text, sectionPresent);
}

void DocumentMidiGuideStore::restoreDocumentState(const juce::String& text,
                                                  bool sectionPresent)
{
    // The archive is the whole state of the document: replace, never merge.
    // This is also the "opened a project that has no guides" case (empty text,
    // an older archive, or a rejected section): it is remembered so the live
    // folder of another project is not adopted later.
    hasPendingDocumentState = false;
    pendingDocumentText.clear();
    pendingDocumentSectionPresent = false;
    documentStateRestored = true;
    documentStateAuthoritative = sectionPresent;
    buckets.clear();
    documentProjectId.clear();
    verifiedGuideSession.clear();
    verifiedGuideRevisions.clear();
    prunedLiveIds.clear();
    supersededLiveIds.clear();

    if (text.isNotEmpty()) {
        midiGuideDocument::State state;
        juce::String why;
        if (midiGuideDocument::parse(text, state, why)) {
            documentProjectId = state.projectId.trim();
            for (auto& record : state.records) {
                auto& bucket = buckets[record.trackKey];
                auto stored =
                    std::make_shared<GuideSource>(std::move(record.guide));
                // A restored guide is held as the document's, whatever origin
                // it had when saved: it came from the project, and the one row
                // per track rule is applied on publication as always.
                bucket.entries.push_back(
                    Entry{std::move(stored), juce::String("document")});
            }
            for (auto& item : buckets) {
                item.second.guidesFromDisk = true; // the document is the truth
                item.second.diskAuthoritative = true;
            }
        } else {
            // Unreadable section: an empty document, said once. Never adopt a
            // live folder to "recover": that is how another project's guides
            // came back (D-409).
            persistenceWarning = "document guides rejected (" + why +
                                 "): empty until saved again";
        }
    }

    markDirty();
    publish();
}

juce::String DocumentMidiGuideStore::serializeDocumentState() const
{
    midiGuideDocument::State state;

    // The project the stored guides belong to, as delivered. It is only
    // recorded when every guide that names one agrees: a mixed set cannot say
    // "this document is project X" and guessing is what let A's guides show up
    // in B. The id is what lets a later live refresh of the SAME project be
    // accepted without relying on the folder's freshness.
    juce::String commonProject;
    bool sawOne = false;
    bool mixed = false;
    for (const auto& item : buckets)
        for (const auto& entry : item.second.entries) {
            const auto id = juce::String(entry.guide->projectId).trim();
            if (id.isEmpty())
                continue;
            if (!sawOne) {
                commonProject = id;
                sawOne = true;
            } else if (id != commonProject) {
                mixed = true;
            }
        }
    state.projectId = mixed ? juce::String() : commonProject;

    for (const auto& item : buckets) {
        // A guide that arrived before a track was bound has no owner to store;
        // in plugin mode the editor binds first, so this is clip mode only.
        if (item.first.isEmpty())
            continue;
        for (const auto& entry : item.second.entries) {
            midiGuideDocument::Record record;
            record.trackKey = item.first;
            record.origin = entry.origin.isNotEmpty() ? entry.origin
                                                      : juce::String("document");
            record.guide = *entry.guide;
            state.records.push_back(std::move(record));
        }
    }
    return midiGuideDocument::serialize(state);
}

// Additive display alias (0.6.4). Kept in this TU so DocumentMidiGuides.cpp
// stays inside the 1000-line modularity ratchet. It mirrors setGuideVisible()
// but only touches the displayed name and persists the owning buckets.
bool DocumentMidiGuideStore::setDisplayAlias(const std::string& guideId,
                                            const std::string& alias)
{
    bool changed = false;
    for (auto& item : buckets) {
        bool bucketChanged = false;
        for (auto& entry : item.second.entries) {
            if (entry.guide->id != guideId ||
                entry.guide->displayAlias == alias)
                continue;
            auto copy = std::make_shared<GuideSource>(*entry.guide);
            copy->displayAlias = alias;
            entry.guide = std::move(copy);
            bucketChanged = true;
            changed = true;
        }
        if (bucketChanged)
            persistBucket(item.second, item.first);
    }
    if (changed) {
        markDirty();
        publish();
    }
    return changed;
}
