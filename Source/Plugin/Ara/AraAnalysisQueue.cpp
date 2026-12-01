// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../PluginProcessor.h"
#include "../../Models/Project.h"
#include "../../Models/ProjectSerializer.h"
#include "../../App/Interfaces/IMainView.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/Localization.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"
#include "../../Utils/Diagnostics/RestoreProbe.h"
#include "../PitchNetAudioModification.h"
#include "../ARADocumentController.h"
#include "AraProjectCoverage.h"
#include "AraRegionSpan.h"

#include <algorithm>
#include <cmath>
#include <set>

bool PitchNetAudioProcessor::isAraCanvasWorkerRunning() const {
  return regionCanvasAnalysisPending.load() && regionCanvasController &&
         regionCanvasController->isLoading();
}

void PitchNetAudioProcessor::cancelAraTrackAnalysisQueue() {
  if (trackAnalysisRunning) {
    regionCanvasAnalysisGeneration.fetch_add(1);
    if (regionCanvasController)
      regionCanvasController->requestCancelLoading();
    pendingRegionCanvasAnalysisKey.clear();
    regionCanvasAnalysisPending.store(false);
    if (mainComponent) {
      mainComponent->hideAnalysisProgress();
    }
  }
  trackAnalysisRunning = false;
  trackAnalysisCancelled = true;
}

void PitchNetAudioProcessor::updateAraTrackAnalysisQueue(
    const std::vector<juce::ARAPlaybackRegion *> &regions) {
  if (!mainComponent || !mainComponent->isTrackViewMode()) {
    cancelAraTrackAnalysisQueue();
    trackAnalysisCancelled = false;
    trackAnalysisAttempted.clear();
    return;
  }
  if (trackAnalysisCancelled || !araDocumentController ||
      araDocumentController->isHostEditing())
    return;

  juce::ARARegionSequence *sequence = nullptr;
  for (auto *region : regions)
    if (region && pitchnetRegionSelector(*region) == activeRegionSelector)
      sequence = region->getRegionSequence();
  if (!sequence) {
    cancelAraTrackAnalysisQueue();
    trackAnalysisCancelled = false;
    return;
  }

  // Resolve only live host objects on each tick. Split/copy siblings share a
  // modification and therefore one analysis, while independent takes do not.
  std::set<juce::String> seen;
  std::vector<juce::ARAPlaybackRegion *> missing;
  for (auto *region : regions) {
    if (!region || region->getRegionSequence() != sequence)
      continue;
    const auto key = pitchnetRegionKey(*region);
    if (!seen.insert(key).second || trackAnalysisAttempted.count(key))
      continue;
    std::uint64_t revision = 0;
    bool fromCanvas = false;
    if (getAraProjectForPreview(
            region->getAudioModification<PitchNetAudioModification>(),
            revision, fromCanvas))
      continue; // Includes restored edit archives: never replace their edits.
    auto *source = region->getAudioModification()->getAudioSource();
    if (!source || !source->isSampleAccessEnabled() || source->getSampleRate() <= 0)
      continue; // Retry when the host makes samples available.
    if (key == activeRegionKey)
      missing.insert(missing.begin(), region);
    else
      missing.push_back(region);
  }

  const bool busy = isAraCanvasWorkerRunning();
  // Rendering uses this controller's Project too. Let existing synthesis and
  // model reloads finish before starting a job that replaces that Project.
  if (!busy && regionCanvasController && regionCanvasController->isInferenceBusy())
    return;
  if (!trackAnalysisRunning && (busy || !missing.empty())) {
    trackAnalysisRunning = true;
    trackAnalysisFinished = 0;
    trackAnalysisFailed = 0;
  }
  if (!trackAnalysisRunning)
    return;
  if (busy) {
    trackAnalysisAttempted.insert(pendingRegionCanvasAnalysisKey);
    missing.erase(std::remove_if(missing.begin(), missing.end(), [this](auto *region) {
      return pitchnetRegionKey(*region) == pendingRegionCanvasAnalysisKey;
    }), missing.end());
  }
  trackAnalysisTotal = trackAnalysisFinished + (busy ? 1 : 0) + (int)missing.size();
  if (!busy && missing.empty()) {
    trackAnalysisRunning = false;
    mainComponent->hideAnalysisProgress();
    if (trackAnalysisFailed > 0)
      mainComponent->setStatusMessage(TR("error.inference_failed") + " (" +
          juce::String(trackAnalysisFailed) + ")");
    return;
  }
  if (busy)
    return;

  auto *next = missing.front();
  trackAnalysisAttempted.insert(pitchnetRegionKey(*next));
  mainComponent->showAnalysisProgress((double)trackAnalysisFinished /
                                      std::max(1, trackAnalysisTotal));
  araDocumentController->requestRegionCanvasAnalysis(next);
  if (!isAraCanvasWorkerRunning()) {
    ++trackAnalysisFinished; // A read failure must not stall the entire queue.
    if (!hasAraRegionProject(pitchnetRegionKey(*next))) {
      ++trackAnalysisFailed;
      pendingRegionCanvasAnalysisKey.clear();
      regionCanvasAnalysisPending.store(false);
    }
  }
}

void PitchNetAudioProcessor::analyzeAraRegionForCanvas(
    const juce::String &regionKey, PitchNetAudioModification *modification,
    juce::int64 startSampleInModification, double timelineOffsetSeconds,
    const juce::AudioBuffer<float> &buffer, double sampleRate) {
  if (regionKey.isEmpty() || buffer.getNumSamples() <= 0 || sampleRate <= 0.0)
    return;

  restoreProbe("analyze enter key=" + regionKey +
               " samples=" + juce::String(buffer.getNumSamples()) +
               " rate=" + juce::String(sampleRate));

  // No audio is published at analysis time (unedited regions play their raw
  // source), but the editable analysis project is cached on the ARA
  // modification so Cubase can archive it using the same object-level model as
  // JUCE's ARAPluginDemo/VocalNet.
  if (!regionCanvasController)
    regionCanvasController = makeRenderController();

  const bool backgroundAnalysis = regionKey != activeRegionKey;
  const auto analysisGeneration =
      regionCanvasAnalysisGeneration.fetch_add(1) + 1;
  pendingRegionCanvasAnalysisKey = regionKey;
  regionCanvasAnalysisPending.store(true);

  if (mainComponent) {
    mainComponent->setStatusMessage(TR("progress.analyzing"));
    mainComponent->showAnalysisProgress(trackAnalysisRunning
        ? (double)trackAnalysisFinished / std::max(1, trackAnalysisTotal) : 0.0);
  }

  regionCanvasController->setHostAudioAsync(
      buffer, sampleRate,
      [this, analysisGeneration](double progress, const juce::String &msg) {
        if (regionCanvasAnalysisGeneration.load() != analysisGeneration)
          return;
        juce::MessageManager::callAsync(
            [this, analysisGeneration, progress, msg]() {
              if (regionCanvasAnalysisGeneration.load() !=
                      analysisGeneration ||
                  !regionCanvasAnalysisPending.load() ||
                  mainComponent == nullptr)
                return;

              // Resolve the current editor only after reaching the message
              // thread. The editor that launched this job may have been
              // replaced by the host, but mainComponent now points at the live
              // replacement and cannot be destroyed concurrently here.
              mainComponent->setStatusMessage(msg);
              mainComponent->showAnalysisProgress(trackAnalysisRunning
                  ? (trackAnalysisFinished + progress) / std::max(1, trackAnalysisTotal)
                  : progress);
            });
      },
      [this, regionKey, modification, startSampleInModification,
       analysisGeneration, sampleRate, backgroundAnalysis,
       timelineOffsetSeconds](const juce::AudioBuffer<float> &) {
        if (!regionCanvasController ||
            regionCanvasAnalysisGeneration.load() != analysisGeneration)
          return;
        auto *project = regionCanvasController->getProject();
        if (!project || !projectHasRestorableAnalysisData(*project)) {
          restoreProbe("analyze FAIL noProject key=" + regionKey +
                       " notes=" +
                       juce::String(project != nullptr
                                        ? (int)project->getNotes().size()
                                        : -1));
          pendingRegionCanvasAnalysisKey.clear();
          regionCanvasAnalysisPending.store(false);
          if (trackAnalysisRunning) {
            ++trackAnalysisFinished;
            ++trackAnalysisFailed;
          }
          else if (mainComponent)
            mainComponent->hideAnalysisProgress();
          return;
        }

        // Analysis is modification-scoped now: the project covers the
        // whole modification and the caller passes zero for the offset.
        juce::ignoreUnused(timelineOffsetSeconds);
        // Length, not absolute end: the span starts at the region's offset
        // into the modification, so pass what remains of the take from there.
        stampSpanInModificationTime(
            *project, startSampleInModification,
            std::max(0.0, project->getAudioData().getDuration() -
                              static_cast<double>(startSampleInModification) /
                                  std::max(1.0, sampleRate)),
            sampleRate);

        attachMacroParameters(*project);

        // Cache this region's analysis so re-selecting it is instant and its
        // edits persist across switches.
        auto &regionState = araRegions[regionKey];
        regionState.project = std::make_unique<Project>(*project);
        auto *regionUndoManager = regionState.ensureUndoManager();
        regionUndoManager->clear();
        const bool completedPendingRegion =
            pendingRegionCanvasAnalysisKey == regionKey;

        // State/editor reconstruction can clear activeRegionKey while leaving
        // this exact region analysis pending.  In that case the pending key is
        // still the authoritative selection, so restore its active placement
        // before deciding whether to attach the completed Project.
        if (!backgroundAnalysis && completedPendingRegion && activeRegionKey.isEmpty()) {
          activeRegionKey = regionKey;
          activeModification = modification;
          // Placement is the live region's, in host time, exactly as
          // setActiveAraRegion() records it. The analysis offset is always
          // zero and the project spans the whole modification, so neither can
          // stand in for the region's position or length.
          juce::ARAPlaybackRegion *placement = nullptr;
          if (araDocumentController != nullptr) {
            auto *current = araDocumentController->getCurrentPlaybackRegion();
            if (current != nullptr && pitchnetRegionKey(*current) == regionKey)
              placement = current;
          }
          if (placement == nullptr && modification != nullptr) {
            const auto &regions =
                modification->getPlaybackRegions<juce::ARAPlaybackRegion>();
            if (!regions.empty())
              placement = regions.front();
          }
          if (placement != nullptr) {
            activeRegionSelector = pitchnetRegionSelector(*placement);
            activeRegionStartSeconds =
                std::max(0.0, placement->getStartInPlaybackTime());
            activeRegionEndSeconds = std::max(
                activeRegionStartSeconds, placement->getEndInPlaybackTime());
            activeStartSampleInModification =
                placement->getStartInAudioModificationSamples();
          } else {
            activeRegionStartSeconds = 0.0;
            activeRegionEndSeconds = project->getAudioData().getDuration();
            activeStartSampleInModification = startSampleInModification;
          }
        }

        // Paint it onto the canvas if it is still the active region.
        restoreProbe("analyze done key=" + regionKey + " active=" +
                     juce::String(regionKey == activeRegionKey ? 1 : 0) +
                     " editor=" + juce::String(mainComponent != nullptr ? 1 : 0) +
                     " notes=" + juce::String((int)project->getNotes().size()));
        if (regionKey == activeRegionKey && mainComponent) {
          // The canvas is in modification time; the placement is host time.
          const auto latestSpan = activeRegionSpanInModificationTime();
          auto displaced = mainComponent->exchangeProject(
              std::move(araRegions[regionKey].project));
          juce::ignoreUnused(displaced);
          bindAraUndoManager(regionUndoManager);
          // The host may move the region while analysis is running. The
          // analyzed Project is anchored at the position captured at launch;
          // repad every waveform/F0/note array to the latest host position
          // before exposing it, so content and boundary move together.
          mainComponent->updateHostAudioTimelineOffset(0.0);
          pushTimelineDisplayOffset();
          if (auto *positionedProject = mainComponent->getProject())
            stampActiveRegionSpan(*positionedProject);
          mainComponent->bindRealtimeProcessor(realtimeProcessor);
          canvasShowsActiveAraRegion = true;

          // Once the newly analysed project is on the canvas, bring its ARA
          // region into view instead of leaving the viewport at the prior one.
          mainComponent->focusTimelineRange(latestSpan.first, latestSpan.second);
        }

        if (modification != nullptr) {
          juce::MemoryBlock projectArchive;
          if (serializeAraRegionProject(regionKey, projectArchive))
            modification->setProjectArchive(projectArchive.getData(),
                                            projectArchive.getSize());
        }

        // No audio is published on analysis: an unedited region plays its raw
        // ARA source (VocalNet's model). resynth-on-edit publishes processed
        // audio only for regions the user actually edits — no full re-synthesis
        // of unchanged audio.
        if (completedPendingRegion) {
          pendingRegionCanvasAnalysisKey.clear();
          regionCanvasAnalysisPending.store(false);
        }
        if (trackAnalysisRunning)
          ++trackAnalysisFinished;
        if (mainComponent && !trackAnalysisRunning &&
            (regionKey == activeRegionKey || completedPendingRegion))
          mainComponent->hideAnalysisProgress();
      });
}

void PitchNetAudioProcessor::releaseAraModificationCanvas(
    PitchNetAudioModification *modification) {
  if (modification == nullptr || activeModification != modification)
    return;

  if (mainComponent != nullptr && canvasShowsActiveAraRegion &&
      activeRegionKey.isNotEmpty()) {
    // Deactivation is reversible - redo can reactivate this same object - so
    // the edited project has to survive in the region cache. Discarding it here
    // lost every edit made since the last save whenever a track version was
    // deactivated.
    araRegions[activeRegionKey].project =
        mainComponent->exchangeProject(nullptr);
    mainComponent->bindUndoManager(activeUndoTrackKey.isNotEmpty()
        ? getTrackUndoManager(activeUndoTrackKey) : undoManager.get());
  }

  // P1b: al desactivar la region no debe quedar muda para siempre.
  if (activeModification != nullptr)
    activeModification->renderPending.store(false, std::memory_order_release);
  activeModification = nullptr;
  activeRegionKey.clear();
  activeRegionSelector.clear();
  canvasShowsActiveAraRegion = false;
}
