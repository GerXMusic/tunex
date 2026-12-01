// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../ARADocumentController.h"
#include "../../Models/Project.h"
#include "../../Models/ProjectSerializer.h"
#include "../../App/Interfaces/IMainView.h"
#include "../PluginProcessor.h"
#include "../PitchNetAudioModification.h"

#include "../../Utils/Diagnostics/RestoreProbe.h"

#include <algorithm>
#include <limits>
#include <utility>

#if JucePlugin_Enable_ARA

namespace {
constexpr juce::int64 kPitchNetAraModificationArchiveMagic =
    -0x504E41524D4F444LL; // -PNARMOD
// Alpha archive layout: one document-level project archive, followed by
// per-modification region projects and processed audio.
// v4: projects are stored in AUDIO MODIFICATION time, not timeline time, and
// identity is the modification rather than the playback region. v3 payloads are
// read for stream alignment only and then discarded - their note frames and
// waveforms are timeline-anchored, so reusing them here would place edits and
// rendered audio at the wrong offset. Affected modifications simply re-analyse.
constexpr int kPitchNetAraModificationArchiveVersion = 5;
constexpr int kPitchNetAraFirstModificationTimeArchiveVersion = 4;
// V9/D-411: from v5 on, the document section is followed by the document's MIDI
// guides (a JSON blob, empty list included). v3/v4 archives carry no section and
// restore as "this project has no stored guides"; they are read unchanged.
constexpr int kPitchNetAraDocumentGuidesVersion = 5;

} // namespace

void PitchNetDocumentController::setPersistenceCallbacks(
    std::function<bool(juce::MemoryBlock &)> serializeProjectState,
    std::function<bool(const void *, size_t)> restoreProjectState) {
  serializeProjectStateCallback = std::move(serializeProjectState);
  restoreProjectStateCallback = std::move(restoreProjectState);
  if (restoreProjectStateCallback && pendingRestoredProjectData.getSize() > 0) {
    if (restoreProjectStateCallback(pendingRestoredProjectData.getData(),
                                    pendingRestoredProjectData.getSize()))
      pendingRestoredProjectData.setSize(0);
  }
}

void PitchNetDocumentController::restoreAraRegionProjectOrPend(
    const juce::String &regionKey, const void *data, size_t sizeInBytes) {
  if (regionKey.isEmpty() || data == nullptr || sizeInBytes == 0)
    return;

  ARA_DIAG("restorePend key=" + regionKey +
           " bytes=" + juce::String((int)sizeInBytes) + " processor=" +
           juce::String(getRegionCanvasProcessor() != nullptr ? 1 : 0));

  if (auto *processor = getRegionCanvasProcessor()) {
    processor->restoreAraRegionProject(regionKey, data, sizeInBytes);
    return;
  }

  for (auto &pending : pendingRestoredRegionProjects) {
    if (pending.regionKey == regionKey) {
      pending.data.replaceAll(data, sizeInBytes);
      return;
    }
  }

  juce::MemoryBlock copy(data, sizeInBytes);
  pendingRestoredRegionProjects.push_back({regionKey, std::move(copy)});
}

void PitchNetDocumentController::flushPendingAraRegionProjects() {
  auto *processor = getRegionCanvasProcessor();
  if (processor == nullptr || pendingRestoredRegionProjects.empty())
    return;

  for (const auto &pending : pendingRestoredRegionProjects) {
    processor->restoreAraRegionProject(pending.regionKey,
                                       pending.data.getData(),
                                       pending.data.getSize());
  }

  pendingRestoredRegionProjects.clear();
}


void PitchNetDocumentController::notifyMidiGuidesChangedLater() {
  if (mainComponent == nullptr)
    return;
  // Same pattern as clearMainComponentHostAudio: the view may close before the
  // message arrives, so it is reached through a SafePointer.
  juce::Component::SafePointer<juce::Component> safeMain(
      mainComponent->getComponent());
  juce::MessageManager::callAsync([safeMain]() {
    if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
      view->midiGuidesChanged();
  });
}

bool PitchNetDocumentController::restoreProjectStateToDocument(

    const void *data, size_t sizeInBytes) {
  if (!data || sizeInBytes == 0)
    return false;

  auto restoredProject = std::make_unique<Project>();
  if (ProjectSerializer::fromBinaryArchive(*restoredProject, data,
                                           sizeInBytes)) {
    documentProjectSnapshot = std::move(restoredProject);
    documentRealtimeProcessor.setProject(documentProjectSnapshot.get());
    return true;
  }

  juce::String projectJson(
      juce::CharPointer_UTF8(static_cast<const char *>(data)), sizeInBytes);
  auto parsed = juce::JSON::parse(projectJson);
  if (!parsed.isObject() ||
      !ProjectSerializer::fromJson(*restoredProject, parsed))
    return false;

  documentProjectSnapshot = std::move(restoredProject);
  documentRealtimeProcessor.setProject(documentProjectSnapshot.get());
  return true;
}

bool PitchNetDocumentController::serializeDocumentProjectState(
    juce::MemoryBlock &destData) const {
  destData.setSize(0);
  if (!documentProjectSnapshot)
    return false;
  // An ARA document archive can always recover immutable audio from the host.
  // Edited playback is persisted separately as ProcessedRegionData, so storing
  // either project waveform or the source-derived mel here only duplicates the
  // largest payloads in the DAW project.
  return ProjectSerializer::toBinaryArchive(
      *documentProjectSnapshot, destData,
      ProjectSerializer::BinaryArchiveMode::hostBackedARA);
}

void PitchNetDocumentController::setDocumentProjectSnapshot(
    const Project &project, bool notifyHost) {
  documentProjectSnapshot = std::make_unique<Project>(project);
  documentRealtimeProcessor.setProject(documentProjectSnapshot.get());
  if (notifyHost)
    notifyAudioModificationContentChanged(true);
}

bool PitchNetDocumentController::doRestoreObjectsFromStream(
    juce::ARAInputStream &input,
    const juce::ARARestoreObjectsFilter *filter) noexcept {
  beginMidiGuideDocument();
  auto dataSize = input.readInt64();
  restoreProbe("begin dataSize=" + juce::String(dataSize) +
               " editor=" + juce::String(mainComponent != nullptr ? 1 : 0));
  if (dataSize == kPitchNetAraModificationArchiveMagic) {
    const auto version = input.readInt();
    if (version < 3 || version > kPitchNetAraModificationArchiveVersion)
      return !input.failed();

    // See the version constant: pre-v4 payloads are timeline-anchored and
    // cannot be mapped into the modification-time model, so they are consumed
    // and dropped rather than restored.
    const bool payloadIsUsable =
        version >= kPitchNetAraFirstModificationTimeArchiveVersion;

    auto restoreProjectArchive = [this](const juce::MemoryBlock &data) {
      if (data.getSize() == 0)
        return;

      restoreProjectStateToDocument(data.getData(), data.getSize());

      if (restoreProjectStateCallback)
        restoreProjectStateCallback(data.getData(), data.getSize());
      else if (mainComponent) {
        juce::String jsonString(
            juce::CharPointer_UTF8(static_cast<const char *>(data.getData())),
            data.getSize());
        mainComponent->restoreProjectJson(jsonString);
      } else {
        pendingRestoredProjectData = data;
      }
    };

    const auto documentArchiveSize = input.readInt64();
    if (documentArchiveSize < 0 ||
        documentArchiveSize > std::numeric_limits<int>::max())
      return false;

    juce::MemoryBlock documentData(static_cast<size_t>(documentArchiveSize));
    if (documentArchiveSize > 0 &&
        input.read(documentData.getData(),
                   static_cast<int>(documentArchiveSize)) !=
            documentArchiveSize)
      return false;

    if (payloadIsUsable)
      restoreProjectArchive(documentData);

    // V9/D-411: the guides follow the document project in v5+. An older
    // archive (or an empty blob) restores as a document with no stored guides,
    // which is remembered so the live folder of another project is not adopted.
    juce::String documentGuides;
    if (version >= kPitchNetAraDocumentGuidesVersion) {
      const auto guidesSize = input.readInt64();
      if (guidesSize < 0 ||
          guidesSize > std::numeric_limits<int>::max())
        return false;
      if (guidesSize > 0) {
        juce::MemoryBlock guidesData(static_cast<size_t>(guidesSize));
        if (input.read(guidesData.getData(),
                       static_cast<int>(guidesSize)) != guidesSize)
          return false;
        documentGuides = juce::String(
            juce::CharPointer_UTF8(
                static_cast<const char *>(guidesData.getData())),
            static_cast<size_t>(guidesSize));
      }
    }
    midiGuideStore.stageDocumentState(documentGuides);
    restoreProbe("doc bytes=" + juce::String((int)documentArchiveSize) +
                 " version=" + juce::String(version) +
                 " guidesChars=" + juce::String(documentGuides.length()));
    // V9/D-411: guides are staged here and applied outside this callback. The
    // canvas/list is refreshed AFTER the host's restore returns; doing either
    // inline stops the document project from restoring (measured in REAPER).
    notifyMidiGuidesChangedLater();

    const auto numAudioModifications = input.readInt64();
    for (juce::int64 i = 0; i < numAudioModifications; ++i) {
      const auto persistentID = input.readString();

      // Match the modification first so per-region audio (which has no size
      // prefix) can be read or skipped inline, keeping the stream aligned.
      auto *audioModification =
          filter ? filter->getAudioModificationToRestoreStateWithID<
                       juce::ARAAudioModification>(
                       persistentID.getCharPointer())
                 : nullptr;
      auto *pitchModification =
          dynamic_cast<PitchNetAudioModification *>(audioModification);

      ARA_DIAG("restoreMod archivedId=" + persistentID +
               " matched=" + juce::String(audioModification != nullptr ? 1 : 0) +
               " version=" + juce::String(version) +
               " payloadUsable=" + juce::String(payloadIsUsable ? 1 : 0));
      restoreProbe("mod id=" + persistentID +
                   " matched=" + juce::String(audioModification != nullptr ? 1 : 0) +
                   " usable=" + juce::String(payloadIsUsable ? 1 : 0));

      // Per region: a project JSON and, optionally, rendered processed audio.
      // Read in stream order; restore when the region is matched, otherwise
      // consume the bytes so the stream stays aligned.
      const int numRegions = input.readInt();
      for (int r = 0; r < numRegions; ++r) {
        const int regionIndex = input.readInt();
        const auto jsonSize = input.readInt64();
        if (jsonSize < 0 || jsonSize > std::numeric_limits<int>::max())
          return false;
        juce::MemoryBlock json(static_cast<size_t>(jsonSize));
        if (jsonSize > 0 &&
            input.read(json.getData(), static_cast<int>(jsonSize)) != jsonSize)
          return false;
        const int hasAudio = input.readInt();

        // Legacy archives carry one entry per region index; live identity is
        // the modification, so every entry restores into the same slot.
        juce::ignoreUnused(regionIndex);
        // The archived persistent ID has now done its only job - asking the
        // host's filter which live modification this payload belongs to. From
        // here on identity is the live object, so restored state is filed
        // under its live key. Filing under the archived string is what broke:
        // REAPER reports one form at restore and another moments later.
        const auto liveKey = audioModification != nullptr
                                 ? pitchnetModificationKey(*audioModification)
                                 : juce::String();

        ARA_DIAG("restoreEntry archivedId=" + persistentID +
                 " regionIndex=" + juce::String(regionIndex) + " liveKey=" +
                 (liveKey.isEmpty() ? juce::String("none") : liveKey) +
                 " jsonBytes=" + juce::String((int)json.getSize()) +
                 " hasAudio=" + juce::String(hasAudio));
        restoreProbe("entry region=" + juce::String(regionIndex) +
                     " liveKey=" +
                     (liveKey.isEmpty() ? juce::String("NONE") : liveKey) +
                     " json=" + juce::String((int)json.getSize()) +
                     " audio=" + juce::String(hasAudio));
        if (payloadIsUsable && liveKey.isNotEmpty())
          restoreAraRegionProjectOrPend(liveKey, json.getData(),
                                        json.getSize());
        if (payloadIsUsable && pitchModification != nullptr &&
            json.getSize() > 0)
          pitchModification->setProjectArchive(json.getData(), json.getSize());

        if (hasAudio != 0) {
          if (payloadIsUsable && pitchModification != nullptr) {
            if (!pitchModification->readProcessedAudioFromStream(input))
              return false;
          } else if (!PitchNetAudioModification::skipProcessedAudioFromStream(
                         input)) {
            return false;
          }
        }
      }

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
      // D-152: the modification has consumed its archived state (including
      // the zero-region case). Count it once for the per-block hydrated flag.
      if (payloadIsUsable && pitchModification != nullptr &&
          pitchModification->markRestoredFromArchive())
        diagNoteModificationRestored();
#endif

      if (!audioModification)
        continue;

      audioModification->notifyContentChanged(
          juce::ARAContentUpdateScopes::samplesAreAffected(), false);
      for (auto *region : audioModification->getPlaybackRegions())
        if (region)
          region->notifyContentChanged(
              juce::ARAContentUpdateScopes::samplesAreAffected(), false);
    }

    return !input.failed();
  }

  if (dataSize <= 0)
    return true;

  juce::MemoryBlock data;
  data.setSize(static_cast<size_t>(dataSize));
  input.read(data.getData(), static_cast<int>(dataSize));

  // V9/D-411: an archive written before the guide section existed still says
  // "this project has no stored guides", so a live folder from another project
  // is not adopted on open.
  midiGuideStore.stageDocumentState({});
  notifyMidiGuidesChangedLater();

  restoreProjectStateToDocument(data.getData(), data.getSize());

  if (restoreProjectStateCallback)
    restoreProjectStateCallback(data.getData(), data.getSize());
  else if (mainComponent) {
    juce::String jsonString(
        juce::CharPointer_UTF8(static_cast<const char *>(data.getData())),
        data.getSize());
    mainComponent->restoreProjectJson(jsonString);
  }
  else
    pendingRestoredProjectData = data;

  return !input.failed();
}

bool PitchNetDocumentController::doStoreObjectsToStream(
    juce::ARAOutputStream &output,
    const juce::ARAStoreObjectsFilter *filter) noexcept {
  // R7 (D-360): a host save is also a guide flush. V9/D-411: the guides now
  // travel in the document section below (the project is the store); the
  // sidecar stays a backup for older builds and is not read by this one.
  if (midiGuideFileBound)
    midiGuideStore.flushPersistence();

  beginMidiGuideDocument();
  // V9/D-411: a staged archive section (restored by the host) is applied before
  // writing, so a save never overwrites it with an empty list.
  midiGuideStore.applyPendingDocumentState();
  const auto documentGuides = midiGuideStore.serializeDocumentState();

  juce::MemoryBlock archiveData;
  if (serializeProjectStateCallback)
    serializeProjectStateCallback(archiveData);
  else
    serializeDocumentProjectState(archiveData);

  if (archiveData.getSize() == 0)
    serializeDocumentProjectState(archiveData);

  if (archiveData.getSize() == 0 && mainComponent) {
    auto jsonString = mainComponent->serializeProjectJson();
    archiveData.append(jsonString.toRawUTF8(),
                       jsonString.getNumBytesAsUTF8());
  }

  // V9/D-411: one layout for every save, whether the filter names
  // modifications or not, so the document's guides are always written with the
  // project. v5 = document project, guide section, modification list.
  const auto writeDocumentSection = [&]() -> bool {
    if (!output.writeInt64(kPitchNetAraModificationArchiveMagic))
      return false;
    if (!output.writeInt(kPitchNetAraModificationArchiveVersion))
      return false;
    if (!output.writeInt64(static_cast<juce::int64>(archiveData.getSize())))
      return false;
    if (archiveData.getSize() > 0 &&
        !output.write(archiveData.getData(), archiveData.getSize()))
      return false;
    const auto guidesSize =
        static_cast<juce::int64>(documentGuides.getNumBytesAsUTF8());
    if (!output.writeInt64(guidesSize))
      return false;
    if (guidesSize > 0 &&
        !output.write(documentGuides.toRawUTF8(),
                      static_cast<size_t>(guidesSize)))
      return false;
    return true;
  };

  if (filter) {
    const auto &audioModificationsToPersist =
        filter->getAudioModificationsToStore<juce::ARAAudioModification>();

    if (!audioModificationsToPersist.empty()) {
      if (!writeDocumentSection())
        return false;
      if (!output.writeInt64(
              static_cast<juce::int64>(audioModificationsToPersist.size())))
        return false;

      for (auto *audioModification : audioModificationsToPersist) {
        if (!audioModification)
          continue;

        // Two values, deliberately kept visibly separate. The archived ID is
        // the reconnection token and is written here and used nowhere else;
        // the live key below resolves state in memory and is never written.
        // Conflating them is the defect this change removes, and getting it
        // the wrong way round is silent - saving would write empty archives
        // while every diagnostic still reported success.
        const auto archivedModificationID =
            juce::String(audioModification->getPersistentID());
        const auto liveKey = pitchnetModificationKey(*audioModification);

        if (!output.writeString(archivedModificationID))
          return false;

        // One entry per audio modification. Identity is the modification, not
        // the playback region: every region referencing it is a window onto the
        // same edit layer, so a clip split into ten slices writes one payload
        // instead of ten copies of it. Archives written before this carry one
        // entry per region index; restore still reads them and collapses every
        // entry into this same slot.
        const auto *pitchModification =
            dynamic_cast<const PitchNetAudioModification *>(audioModification);
        struct RegionEntry {
          int index;
          juce::MemoryBlock json;
        };
        std::vector<RegionEntry> regionEntries;

        auto *processor = getRegionCanvasProcessor();
        juce::MemoryBlock json;

        // The processor owns the live Project, so prefer serialising it at the
        // instant the host asks us to save; the modification's cache can lag an
        // edit or an asynchronous resynthesis callback. Neither lookup needs a
        // live playback region, so an inactive track version whose regions the
        // host has removed still persists its edits here rather than needing a
        // separate branch.
        bool hasProject = processor != nullptr && liveKey.isNotEmpty() &&
                          processor->serializeAraRegionProject(liveKey, json);
        if (!hasProject && pitchModification != nullptr)
          hasProject = pitchModification->copyProjectArchive(json);

        ARA_DIAG("store mod=" + ARA_DIAG_PTR(pitchModification) +
                 " liveKey=" + liveKey +
                 " archivedId=" + archivedModificationID + " regions=" +
                 juce::String((int)audioModification
                                  ->getPlaybackRegions<juce::ARAPlaybackRegion>()
                                  .size()) +
                 " hasProject=" + juce::String(hasProject ? 1 : 0) +
                 " bytes=" + juce::String((int)json.getSize()));

        if (hasProject && json.getSize() > 0) {
          if (pitchModification != nullptr)
            pitchModification->setProjectArchive(json.getData(),
                                                 json.getSize());
          regionEntries.push_back({0, std::move(json)});
        }

        if (!output.writeInt(static_cast<int>(regionEntries.size())))
          return false;
        for (const auto &entry : regionEntries) {
          if (!output.writeInt(entry.index))
            return false;
          if (!output.writeInt64(static_cast<juce::int64>(entry.json.getSize())))
            return false;
          if (entry.json.getSize() > 0 &&
              !output.write(entry.json.getData(), entry.json.getSize()))
            return false;

          // No key to disagree about: the predicate and the writer read the
          // one slot this modification owns, so a "yes" here is always
          // writable. If they could disagree, the failed write would abort the
          // whole archive.
          const bool hasAudio = pitchModification != nullptr &&
                                pitchModification->hasProcessedAudio();
          if (!output.writeInt(hasAudio ? 1 : 0))
            return false;
          if (hasAudio && !pitchModification->writeProcessedAudioToStream(output))
            return false;
        }
      }
      return true;
    }
  }

  // No modification list on this save (the host asked for the document only):
  // still v5, with an empty list, so the guide section is written and a reopen
  // reads it back through the same path.
  if (!writeDocumentSection())
    return false;
  return output.writeInt64(0);
}


#endif // JucePlugin_Enable_ARA

