// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../ARADocumentController.h"
#include "../../Models/Project.h"
#include "../PluginProcessor.h"
#include "../PitchNetAudioModification.h"
#include "../../App/Interfaces/IMainView.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"
#include "../../Utils/Diagnostics/RestoreProbe.h"

#include <algorithm>
#include <utility>
#include <vector>

#if JucePlugin_Enable_ARA

void PitchNetDocumentController::didAddAudioSourceToDocument(
    juce::ARADocument *document, juce::ARAAudioSource *audioSource) {
  currentDocument = document;
  currentAudioSource = audioSource;
  // R7 (D-360): the source set is the document fingerprint.
  refreshMidiGuideDocumentKey();
}

void PitchNetDocumentController::willRemoveAudioSourceFromDocument(
    juce::ARADocument *document, juce::ARAAudioSource *audioSource) {
  if (!document || !audioSource)
    return;
  if (audioSource == currentAudioSource)
    currentAudioSource = nullptr;
  currentPlaybackRegions.erase(
      std::remove_if(currentPlaybackRegions.begin(),
                     currentPlaybackRegions.end(),
                     [audioSource](auto *region) {
                       auto *modification =
                           region ? region->getAudioModification() : nullptr;
                       return modification &&
                              modification->getAudioSource() == audioSource;
                     }),
      currentPlaybackRegions.end());
  // R7 (D-360): the fingerprint lost a source; the store re-reads or migrates
  // under the new key instead of keeping a file that no longer belongs here.
  refreshMidiGuideDocumentKey();
}

void PitchNetDocumentController::didEnableAudioSourceSamplesAccess(
    juce::ARAAudioSource *audioSource, bool enable) {
  // The analysis path reads the ARA source samples directly. On unload/reload
  // (e.g. removing and re-inserting the plugin), the host re-creates the audio
  // sources with sample access DISABLED and only enables it afterwards. Any
  // analysis kicked off before that point read silence and produced nothing.
  // When samples become readable, retry only the currently selected region.
  // Saved/restored region projects should be used as-is; we do not rebuild the
  // whole document just because the host toggled sample access.
  if (!enable || !audioSource)
    return;

  restoreProbe("samplesAccess enable=" + juce::String(enable ? 1 : 0) +
               " curRegion=" +
               juce::String(currentPlaybackRegion != nullptr ? 1 : 0) +
               " sameSource=" +
               juce::String(currentPlaybackRegion != nullptr &&
                                    currentPlaybackRegion->getAudioModification() !=
                                        nullptr &&
                                    currentPlaybackRegion->getAudioModification()
                                            ->getAudioSource() == audioSource
                                ? 1
                                : 0));

  auto *document = audioSource->getDocument();
  if (!document)
    document = currentDocument;
  if (!document)
    return;

  clearStaleRegionSequenceFilter(document);
  currentAudioSource = audioSource;
  currentDocument = document;

  if (currentPlaybackRegion) {
    if (auto *modification = currentPlaybackRegion->getAudioModification();
        modification != nullptr &&
        modification->getAudioSource() == audioSource) {
      requestRegionCanvasAnalysis(currentPlaybackRegion);
    }
  }
}

void PitchNetDocumentController::setCurrentPlaybackRegion(
    juce::ARAPlaybackRegion *region) {
  if (region == nullptr || region->getAudioModification() == nullptr)
    return;

  currentPlaybackRegion = region;
  currentRegionSequence = region->getRegionSequence();
  currentAudioSource = region->getAudioModification()->getAudioSource();
  currentDocument = currentAudioSource ? currentAudioSource->getDocument()
                                       : currentDocument;
}

void PitchNetDocumentController::willDestroyAudioSource(
    juce::ARAAudioSource *audioSource) {
  if (audioSource == currentAudioSource)
    currentAudioSource = nullptr;
}

void PitchNetDocumentController::didAddPlaybackRegionToRegionSequence(
    juce::ARARegionSequence *regionSequence,
    juce::ARAPlaybackRegion *playbackRegion) {
  if (!regionSequence || !playbackRegion)
    return;

  if (!currentPlaybackRegions.empty() ||
      (currentRegionSequence && currentRegionSequence != regionSequence))
    return;

  currentRegionSequence = regionSequence;
  currentPlaybackRegion = playbackRegion;
  currentDocument = regionSequence->getDocument();
}

void PitchNetDocumentController::willDestroyRegionSequence(
    juce::ARARegionSequence *regionSequence) {
  if (regionSequence != currentRegionSequence)
    return;

  currentRegionSequence = nullptr;
  currentPlaybackRegion = nullptr;
}

void PitchNetDocumentController::willBeginEditing(juce::ARADocument *document) {
  juce::ignoreUnused(document);
  restoreProbe("editBegin");
  hostEditing = true;
  deferredRegionUpdates.clear();

  // Exclude the audio thread for the duration of the host's graph edit. Paired
  // with exitWrite() in didEndEditing(); both must run exactly once per cycle.
  //
  // There is no longer anything to snapshot here. Edits belong to the audio
  // modification, so regions the host creates during this cycle - split parts,
  // glued events, duplicates - already resolve to the state they should have
  // through the modification they reference.
  ARA_DIAG("editBegin");
  processBlockLock.enterWrite();
}

void PitchNetDocumentController::didEndEditing(juce::ARADocument *document) {
  juce::ignoreUnused(document);
  hostEditing = false;

  // The graph is stable again. Let the audio thread back in before the tail
  // below, which reads source audio and dispatches analysis and must not run
  // with the render path locked out.
  processBlockLock.exitWrite();
  ARA_DIAG("editEnd");

  auto updates = std::move(deferredRegionUpdates);
  deferredRegionUpdates.clear();
  for (auto *region : updates)
    didUpdatePlaybackRegionProperties(region);

  if (auto *processor = getRegionCanvasProcessor();
      processor != nullptr && processor->getMainComponent() != nullptr &&
      currentPlaybackRegion != nullptr) {
    restoreProbe("editEnd retry editor=1");
    processor->setActiveAraRegion(currentPlaybackRegion);
    requestRegionCanvasAnalysis(currentPlaybackRegion);
  } else {
    restoreProbe("editEnd noRetry processor=" +
                 juce::String(getRegionCanvasProcessor() != nullptr ? 1 : 0) +
                 " editor=" +
                 juce::String(getRegionCanvasProcessor() != nullptr &&
                                      getRegionCanvasProcessor()
                                              ->getMainComponent() != nullptr
                                  ? 1
                                  : 0) +
                 " curRegion=" +
                 juce::String(currentPlaybackRegion != nullptr ? 1 : 0));
  }
}

void PitchNetDocumentController::snapshotRegionState(
    juce::ARAPlaybackRegion &region) {
  auto *modification = region.getAudioModification<PitchNetAudioModification>();
  if (modification == nullptr)
    return;
  // Flush the editor's live Project into the modification, which owns it.
  // What used to follow - archive->archive and processed->processed copies -
  // was a re-filing from the live key to the archived key. With one keyless
  // slot per modification those would copy a slot onto itself.
  auto *processor = getRegionCanvasProcessor();
  if (processor == nullptr)
    return;

  juce::MemoryBlock archive;
  if (processor->serializeAraRegionProject(pitchnetRegionKey(region), archive))
    modification->setProjectArchive(archive.getData(), archive.getSize());
}

void PitchNetDocumentController::didUpdateAudioModificationProperties(
    juce::ARAAudioModification *audioModification) {
  if (auto *modification =
          dynamic_cast<PitchNetAudioModification *>(audioModification)) {
    // Nothing to re-key: state is keyless and owned by this object, and the
    // constructor already deep-copied it from any clone source. The persistent
    // ID is logged precisely because it is the string that moves underneath
    // us - REAPER rewrites it here on a project's first save.
    ARA_DIAG("modProps mod=" + ARA_DIAG_PTR(modification) +
             " liveKey=" + modification->getLiveKey() +
             " id=" + juce::String(modification->getPersistentID()) +
             " hasArchive=" +
             juce::String(modification->hasProjectArchive() ? 1 : 0));
  }
}

void PitchNetDocumentController::willDeactivateAudioModificationForUndoHistory(
    juce::ARAAudioModification *audioModification, bool deactivate) {
  // ARA requires the host to destroy every playback region before deactivating
  // a modification, and reading or updating a deactivated one is invalid. Drop
  // the canvas binding but keep the cached state: redo can reactivate this same
  // object, and the host is not required to re-restore it from an archive.
  if (!deactivate)
    return;

  if (auto *modification =
          dynamic_cast<PitchNetAudioModification *>(audioModification))
    if (auto *processor = getRegionCanvasProcessor())
      processor->releaseAraModificationCanvas(modification);
}

void PitchNetDocumentController::willDestroyAudioModification(
    juce::ARAAudioModification *audioModification) {
  auto *modification =
      dynamic_cast<PitchNetAudioModification *>(audioModification);
  if (modification == nullptr)
    return;

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  diagNoteModificationDestroyed(modification->wasRestoredFromArchive());
#endif

  if (currentPlaybackRegion != nullptr &&
      currentPlaybackRegion->getAudioModification() == audioModification) {
    if (previewState.previewedRegion.load() == currentPlaybackRegion)
      previewState.previewedRegion.store(nullptr);
    currentPlaybackRegion = nullptr;
  }
  currentPlaybackRegions.erase(
      std::remove_if(currentPlaybackRegions.begin(),
                     currentPlaybackRegions.end(),
                     [audioModification](auto *region) {
                       return region == nullptr ||
                              region->getAudioModification() ==
                                  audioModification;
                     }),
      currentPlaybackRegions.end());

  if (auto *processor = getRegionCanvasProcessor())
    processor->forgetAraModification(modification);
}

void PitchNetDocumentController::didAddPlaybackRegionToAudioModification(
    juce::ARAAudioModification *audioModification,
    juce::ARAPlaybackRegion *playbackRegion) {
  if (!audioModification)
    return;

  if (playbackRegion != nullptr)
    ARA_DIAG("regionAdd region=" + ARA_DIAG_PTR(playbackRegion) +
             " mod=" + ARA_DIAG_PTR(audioModification) +
             " id=" + juce::String(audioModification->getPersistentID()) +
             " startInMod=" +
             juce::String(playbackRegion->getStartInAudioModificationSamples()) +
             " playback=[" +
             juce::String(playbackRegion->getStartInPlaybackTime(), 3) + "," +
             juce::String(playbackRegion->getEndInPlaybackTime(), 3) + "]");

  auto *audioSource = audioModification->getAudioSource();
  auto *document = audioSource ? audioSource->getDocument() : currentDocument;
  clearStaleRegionSequenceFilter(document);

  // Do not use shouldProcessPlaybackRegion() here.  Once the controller has
  // any tracked regions that predicate is a membership test, and a genuinely
  // new region cannot be a member until this callback inserts it below.  That
  // circular check made every live add get ignored until reopening the editor
  // rebuilt currentPlaybackRegions from the host.
  if (playbackRegion != nullptr && currentRegionSequence != nullptr &&
      playbackRegion->getRegionSequence() != currentRegionSequence)
    return;

  currentAudioSource = audioSource;
  currentDocument = document;
  currentPlaybackRegion = playbackRegion;
  if (playbackRegion &&
      std::find(currentPlaybackRegions.begin(), currentPlaybackRegions.end(),
                playbackRegion) == currentPlaybackRegions.end())
    currentPlaybackRegions.push_back(playbackRegion);
  currentRegionSequence = playbackRegion ? playbackRegion->getRegionSequence()
                                         : currentRegionSequence;

  // A region added while the editor is open is also the region the user is
  // creating, so make it the active canvas region immediately.  Do this only
  // with a live editor: the headless add/restore path already establishes its
  // selection when the editor is constructed, and pre-selecting it here would
  // make that later selection look like a no-op.
  if (auto *processor = getRegionCanvasProcessor();
      !hostEditing && playbackRegion != nullptr && processor != nullptr &&
      processor->getMainComponent() != nullptr)
    processor->setActiveAraRegion(playbackRegion);
}

void PitchNetDocumentController::willRemovePlaybackRegionFromAudioModification(
    juce::ARAAudioModification *audioModification,
    juce::ARAPlaybackRegion *playbackRegion) {
  if (!audioModification || !playbackRegion)
    return;

  snapshotRegionState(*playbackRegion);

  if (!shouldProcessPlaybackRegion(playbackRegion))
    return;

  auto *audioSource = audioModification->getAudioSource();
  if (!audioSource)
    return;

  deferredRegionUpdates.erase(std::remove(deferredRegionUpdates.begin(),
      deferredRegionUpdates.end(), playbackRegion), deferredRegionUpdates.end());
  if (playbackRegion == currentPlaybackRegion) {
    previewState.previewedRegion.store(nullptr);
    currentPlaybackRegion = nullptr;
  }
  currentPlaybackRegions.erase(std::remove(currentPlaybackRegions.begin(),
                                           currentPlaybackRegions.end(),
                                           playbackRegion),
                               currentPlaybackRegions.end());

  // snapshotRegionState() preserves an archive for version reactivation.
  // Release the live Project and undo manager in willDestroyPlaybackRegion().
  currentDocument = audioSource->getDocument();
}

void PitchNetDocumentController::didUpdatePlaybackRegionProperties(
    juce::ARAPlaybackRegion *playbackRegion) {
  if (playbackRegion != nullptr)
    ARA_DIAG("regionProps region=" + ARA_DIAG_PTR(playbackRegion) +
             " mod=" + ARA_DIAG_PTR(playbackRegion->getAudioModification()) +
             " startInMod=" +
             juce::String(playbackRegion->getStartInAudioModificationSamples()) +
             " playback=[" +
             juce::String(playbackRegion->getStartInPlaybackTime(), 3) + "," +
             juce::String(playbackRegion->getEndInPlaybackTime(), 3) + "]" +
             " hostEditing=" + juce::String(hostEditing ? 1 : 0));
  if (!playbackRegion)
    return;

  if (hostEditing) {
    deferredRegionUpdates.push_back(playbackRegion);
    return;
  }

  const auto updatedKey = pitchnetRegionKey(*playbackRegion);
  if (!shouldProcessPlaybackRegion(playbackRegion))
    return;

  // ARA hosts may update several regions in one edit transaction. While a new
  // region is being analysed, a property update from an older region must not
  // steal its canvas. Once analysis is idle, however, some hosts report a
  // manual region drag only as a property update (without a preceding editor
  // selection notification). In that case the moved region must become active
  // here, otherwise its boundary moves while its cached notes/waveform remain
  // at the old position until the editor is reopened.
  auto *processor = getRegionCanvasProcessor();
  const bool isProcessorActiveRegion =
      processor != nullptr && updatedKey == processor->getActiveAraRegionKey();
  const bool hasNoProcessorSelection =
      processor == nullptr || processor->getActiveAraRegionKey().isEmpty();
  const bool canFollowMovedRegion =
      processor != nullptr && !isProcessorActiveRegion &&
      !processor->isAraRegionCanvasAnalysisPending();

  if (isProcessorActiveRegion || hasNoProcessorSelection ||
      canFollowMovedRegion) {
    if (auto *audioModification = playbackRegion->getAudioModification()) {
      currentAudioSource = audioModification->getAudioSource();
      currentDocument = currentAudioSource ? currentAudioSource->getDocument()
                                           : currentDocument;
      currentPlaybackRegion = playbackRegion;
      currentRegionSequence = playbackRegion->getRegionSequence();
    }
  }

  if (canFollowMovedRegion)
    processor->setActiveAraRegion(playbackRegion);
  else if (processor != nullptr)
    processor->updateActiveAraRegionProperties(playbackRegion);
}

void PitchNetDocumentController::willDestroyPlaybackRegion(
    juce::ARAPlaybackRegion *playbackRegion) {
  deferredRegionUpdates.erase(std::remove(deferredRegionUpdates.begin(),
      deferredRegionUpdates.end(), playbackRegion), deferredRegionUpdates.end());
  if (playbackRegion == currentPlaybackRegion) {
    previewState.previewedRegion.store(nullptr);
    currentPlaybackRegion = nullptr;
  }
  if (auto *processor = getRegionCanvasProcessor())
    processor->forgetAraPlaybackRegion(playbackRegion);

  // Edit state belongs to the audio modification, and this key is shared by
  // every region referencing it, so dropping it here destroyed the Project and
  // undo history of every sibling - splitting a clip and then deleting one
  // slice lost the edits on the others. It is also wrong for a modification
  // that legitimately outlives its regions, such as an inactive track version.
  // Only willDestroyAudioModification() may erase modification-owned state.
}

#endif // JucePlugin_Enable_ARA

