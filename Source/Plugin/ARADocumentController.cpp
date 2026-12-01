#include "ARADocumentController.h"
#include "../Utils/Core/AudioResampler.h"

#if JucePlugin_Enable_ARA

#include "../Models/ProjectSerializer.h"
#include "../Utils/Core/Constants.h"
#include "AraSourceIdentity.h"
#include "PluginProcessor.h"
#include "PitchNetAudioModification.h"
#include "../App/Interfaces/IMainView.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "../Utils/Diagnostics/AraDiagnostics.h"

juce::String
pitchnetModificationKey(const juce::ARAAudioModification &modification) {
  // The modification mints a process-local serial at construction and owns it
  // for its lifetime. Deliberately not getPersistentID(): that string is an
  // archive-reconnection token which hosts are permitted to change on a live
  // object, and REAPER does so on a project's first save.
  if (const auto *pitchModification =
          dynamic_cast<const PitchNetAudioModification *>(&modification))
    return pitchModification->getLiveKey();
  return {};
}

juce::String pitchnetRegionKey(const juce::ARAPlaybackRegion &region) {
  const auto *modification = region.getAudioModification();
  if (modification == nullptr)
    return {};

  // Every region referencing a modification is a window onto the same edit
  // layer, so they all resolve to one key. Splitting a clip therefore costs
  // nothing - the new regions already find the edits through the modification
  // they share.
  return pitchnetModificationKey(*modification);
}

juce::String pitchnetRegionSelector(const juce::ARAPlaybackRegion &region) {
  const auto *modification = region.getAudioModification();
  if (modification == nullptr)
    return {};

  // Modification live key first so siblings group together in a log; the
  // region's live serial distinguishes them. No persistent ID here either - the
  // selector would inherit the same instability. Every region is created by
  // doCreatePlaybackRegion(), so the cast only fails for a region we did not
  // make, which then has no selector rather than a reusable one.
  const auto *pitchRegion =
      dynamic_cast<const PitchNetPlaybackRegion *>(&region);
  if (pitchRegion == nullptr)
    return {};
  return pitchnetModificationKey(*modification) + "#" +
         juce::String(pitchRegion->getLiveSerial());
}

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
// D-137: the bypass parameter of the project (the intent of the render),
// written by the processor that renders before every block.
std::atomic<float>
    PitchNetDocumentController::bypassIntentForDiagnostics{-1.0f};
std::atomic<juce::int64>
    PitchNetDocumentController::bypassIntentWriterThread{-1};
#endif

PitchNetDocumentController::~PitchNetDocumentController() {
  mainComponent = nullptr;
  editorProcessor = nullptr;
  realtimeProcessor = nullptr;
  currentAudioSource = nullptr;
  // Final teardown joins directly instead of starting another joiner thread.
  if (analysisState)
    analysisState->cancel.store(true);
  if (analysisThread.joinable())
    analysisThread.join();
  if (analysisJoinerThread.joinable())
    analysisJoinerThread.join();
}

void PitchNetDocumentController::setMainComponent(IMainView *mc) {
  // R5d (D-358): the guide store is the document's. A closing editor withdraws
  // its borrow (it must not keep a pointer after it dies); an opening one is
  // handed the store, guides included, so no re-sync is needed.
  if (mainComponent != nullptr && mainComponent != mc)
    mainComponent->setMidiGuideStore(nullptr);

  if (mc == nullptr && mainComponent != nullptr) {
    stopAnalysisThread();
    currentAudioSource = nullptr;
  }

  mainComponent = mc;
  if (mainComponent != nullptr)
    mainComponent->setMidiGuideStore(&midiGuideStore);
  if (mainComponent && pendingRestoredProjectData.getSize() > 0 &&
      !restoreProjectStateCallback) {
    juce::String jsonString(
        juce::CharPointer_UTF8(
            static_cast<const char *>(pendingRestoredProjectData.getData())),
        pendingRestoredProjectData.getSize());
    mainComponent->restoreProjectJson(jsonString);
  }
}

RealtimePitchProcessor *PitchNetDocumentController::getRealtimeProcessor() {
  // Prefer the live (editor/processor) realtime processor, but ONLY when it is
  // actually ready. Headless — before any editor has bound its project — the
  // processor's realtime processor is attached but not ready, because the
  // restored project landed in documentProjectSnapshot. Returning the not-ready
  // processor here would force the playback renderer into its raw-ARA-source
  // fallback, so headless playback would lose all edits and differ from what
  // the editor shows. In that case use the document's own realtime processor,
  // which is restored from the saved project and prepared at the host rate.
  if (realtimeProcessor && realtimeProcessor->isReady())
    return realtimeProcessor;
  if (documentProjectSnapshot)
    return &documentRealtimeProcessor;
  return realtimeProcessor;
}

void PitchNetDocumentController::setOwningProcessor(
    PitchNetAudioProcessor *processor) {
  if (processor == nullptr) {
    owningProcessor = nullptr;
    setRealtimeProcessor(nullptr);
    setPersistenceCallbacks(nullptr, nullptr);
    return;
  }

#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("D141 bind owning: instance=" +
           juce::String(processor->getDiagInstanceId()) + " dc=" +
           ARA_DIAG_PTR(this));
#endif
  owningProcessor = processor;
  ensureHeadlessPlaybackBinding();
  flushPendingAraRegionProjects();
}

void PitchNetDocumentController::releaseOwningProcessor(
    PitchNetAudioProcessor *processor) {
  if (processor == nullptr || owningProcessor != processor)
    return;

#if JUCE_WINDOWS
  retireReaperGuideRoute(*processor);
#endif
  if (realtimeProcessor == &processor->getRealtimeProcessor())
    setRealtimeProcessor(nullptr);

  owningProcessor = nullptr;
  setPersistenceCallbacks(nullptr, nullptr);
}

void PitchNetDocumentController::setEditorProcessor(
    PitchNetAudioProcessor *processor) {
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  if (processor != nullptr)
    ARA_DIAG("D141 bind editor: instance=" +
             juce::String(processor->getDiagInstanceId()) + " dc=" +
             ARA_DIAG_PTR(this));
#endif
  editorProcessor = processor;
  flushPendingAraRegionProjects();
}

void PitchNetDocumentController::releaseEditorProcessor(
    PitchNetAudioProcessor *processor) {
  if (processor != nullptr && editorProcessor == processor)
    editorProcessor = nullptr;
}

PitchNetAudioProcessor *
PitchNetDocumentController::getRegionCanvasProcessor() const {
  if (editorProcessor != nullptr &&
      editorProcessor->getMainComponent() != nullptr)
    return editorProcessor;
  return owningProcessor;
}

void PitchNetDocumentController::ensureHeadlessPlaybackBinding() {
  if (!owningProcessor)
    return;

  setRealtimeProcessor(&owningProcessor->getRealtimeProcessor());
  setPersistenceCallbacks(
      [processor = owningProcessor](juce::MemoryBlock &destData) {
        return processor->serializePersistentProjectState(destData, true);
      },
      [processor = owningProcessor](const void *data, size_t sizeInBytes) {
        return processor->restorePersistentProjectState(data, sizeInBytes);
      });
}

void PitchNetDocumentController::prepareDocumentPlayback(double sampleRate,
                                                         int maxBlockSize) {
  documentRealtimeProcessor.prepareToPlay(sampleRate, maxBlockSize);
  if (documentProjectSnapshot)
    documentRealtimeProcessor.setProject(documentProjectSnapshot.get());
}

void PitchNetDocumentController::notifyAudioModificationContentChanged(
    bool notifyHost) {
  auto notifyModification = [notifyHost](juce::ARAAudioModification *mod) {
    if (!mod)
      return;
    mod->notifyContentChanged(
        juce::ARAContentUpdateScopes::samplesAreAffected(), notifyHost);
    for (auto *region : mod->getPlaybackRegions())
      if (region)
        region->notifyContentChanged(
            juce::ARAContentUpdateScopes::samplesAreAffected(), notifyHost);
  };

  if (currentDocument) {
    for (auto *source : currentDocument->getAudioSources<juce::ARAAudioSource>()) {
      if (!source)
        continue;
      for (auto *modification : source->getAudioModifications()) {
        if (!modification)
          continue;

        bool belongsToCurrentSequence = currentRegionSequence == nullptr;
        for (auto *region : modification->getPlaybackRegions()) {
          if (region && region->getRegionSequence() == currentRegionSequence) {
            belongsToCurrentSequence = true;
            break;
          }
        }

        if (belongsToCurrentSequence)
          notifyModification(modification);
      }
    }
    return;
  }

  if (currentPlaybackRegion)
    notifyModification(currentPlaybackRegion->getAudioModification());
}

void PitchNetDocumentController::stopAnalysisThread() {
  if (analysisState)
    analysisState->cancel.store(true);
  if (analysisThread.joinable()) {
    if (analysisJoinerThread.joinable())
      analysisJoinerThread.join();
    auto old = std::move(analysisThread);
    analysisJoinerThread = std::thread([t = std::move(old)]() mutable {
      if (t.joinable())
        t.join();
    });
  }
}
void PitchNetDocumentController::clearMainComponentHostAudio() {
  if (!mainComponent)
    return;

  stopAnalysisThread();
  currentAudioSource = nullptr;
  currentPlaybackRegions.clear();

  juce::Component::SafePointer<juce::Component> safeMain(
      mainComponent->getComponent());
  juce::MessageManager::callAsync([safeMain]() {
    if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
      view->clearHostAudio();
  });
}

void PitchNetDocumentController::clearStaleRegionSequenceFilter(
    juce::ARADocument *document) {
  if (!document)
    return;

  if (!currentPlaybackRegions.empty()) {
    std::vector<juce::ARAPlaybackRegion *> liveRegions;
    for (auto *source : document->getAudioSources<juce::ARAAudioSource>()) {
      if (!source)
        continue;
      for (auto *modification : source->getAudioModifications()) {
        if (!modification)
          continue;
        for (auto *region : modification->getPlaybackRegions()) {
          if (std::find(currentPlaybackRegions.begin(),
                        currentPlaybackRegions.end(),
                        region) != currentPlaybackRegions.end())
            liveRegions.push_back(region);
        }
      }
    }

    currentPlaybackRegions = std::move(liveRegions);
    if (currentPlaybackRegions.empty())
      currentPlaybackRegion = nullptr;
  }

  if (!currentRegionSequence)
    return;

  for (auto *regionSequence :
       document->getRegionSequences<juce::ARARegionSequence>()) {
    if (regionSequence == currentRegionSequence)
      return;
  }

  // Pro Tools can keep the document controller alive while replacing the ARA
  // model objects during plugin unload/reload. If we keep filtering by the old
  // sequence pointer, every restored region is ignored.
  currentRegionSequence = nullptr;
  currentPlaybackRegion = nullptr;
}

bool PitchNetDocumentController::shouldProcessPlaybackRegion(
    juce::ARAPlaybackRegion *region) const {
  if (!region)
    return false;

  // The editor selection is more recent and more specific than the renderer's
  // cached region list. Some hosts do not rebuild that list when selection
  // moves between already-existing regions, so rejecting currentPlaybackRegion
  // here drops its subsequent position updates until the editor is reopened.
  if (region == currentPlaybackRegion)
    return true;

  if (!currentPlaybackRegions.empty())
    return std::find(currentPlaybackRegions.begin(),
                     currentPlaybackRegions.end(),
                     region) != currentPlaybackRegions.end();

  return !currentRegionSequence ||
         region->getRegionSequence() == currentRegionSequence;
}

juce::ScopedTryReadLock PitchNetDocumentController::getProcessingLock() {
  return juce::ScopedTryReadLock{processBlockLock};
}

juce::ARAPlaybackRenderer *
PitchNetDocumentController::doCreatePlaybackRenderer() noexcept {
  ensureHeadlessPlaybackBinding();
  return new PitchNetPlaybackRenderer(
      ARADocumentControllerSpecialisation::getDocumentController());
}

juce::ARAEditorRenderer *PitchNetDocumentController::doCreateEditorRenderer() {
  return new PitchNetEditorRenderer(
      ARADocumentControllerSpecialisation::getDocumentController());
}

juce::ARAPlaybackRegion *PitchNetDocumentController::doCreatePlaybackRegion(
    juce::ARAAudioModification *modification,
    ARA::ARAPlaybackRegionHostRef hostRef) {
  return new PitchNetPlaybackRegion(modification, hostRef);
}

juce::ARAAudioModification *PitchNetDocumentController::doCreateAudioModification(
    juce::ARAAudioSource *audioSource,
    ARA::ARAAudioModificationHostRef hostRef,
    const juce::ARAAudioModification *optionalModificationToClone) {
  if (optionalModificationToClone != nullptr)
    for (auto *region : optionalModificationToClone
                            ->getPlaybackRegions<juce::ARAPlaybackRegion>())
      if (region != nullptr)
        snapshotRegionState(*region);

  auto *created = new PitchNetAudioModification(audioSource, hostRef,
                                               optionalModificationToClone);
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  diagNoteModificationCreated();
#endif
  ARA_DIAG("createMod mod=" + ARA_DIAG_PTR(created) +
           " src=" + ARA_DIAG_PTR(audioSource) + " clonedFrom=" +
           (optionalModificationToClone
                ? ARA_DIAG_PTR(optionalModificationToClone) + " cloneSrcId=" +
                      juce::String(
                          optionalModificationToClone->getPersistentID())
                : juce::String("none")) +
           " idAtCreate=" + juce::String(created->getPersistentID()));
  return created;
}


#endif // JucePlugin_Enable_ARA
