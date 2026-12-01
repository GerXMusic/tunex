// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../PluginProcessor.h"
#include "../../Models/Project.h"
#include "../../Models/ProjectSerializer.h"
#include "../../App/Interfaces/IMainView.h"
#include "../../Utils/Core/AudioResampler.h"
#include "../../Utils/Core/Constants.h"
#include "../../Audio/DSP/MelSpectrogram.h"
#include "../../Utils/Core/Localization.h"
#include "../../Utils/Diagnostics/AraDiagnostics.h"
#include "../PitchNetAudioModification.h"
#include "../ARADocumentController.h"
#include "AraProjectCoverage.h"
#include "AraRegionSpan.h"

#include <cmath>

std::unique_ptr<Project> PitchNetAudioProcessor::copyAraRegionProject(
    const juce::String &key) const {
  if (key == activeRegionKey && canvasShowsActiveAraRegion && mainComponent)
    if (auto *project = mainComponent->getProject())
      return std::make_unique<Project>(*project);
  const auto it = araRegions.find(key);
  return it != araRegions.end() && it->second.project
             ? std::make_unique<Project>(*it->second.project) : nullptr;
}

const Project *PitchNetAudioProcessor::getAraProjectForPreview(
    PitchNetAudioModification *modification, std::uint64_t &revision,
    bool &fromCanvas) {
  revision = 0;
  fromCanvas = false;
  if (modification == nullptr)
    return nullptr;
  const auto modificationKey = pitchnetModificationKey(*modification);
  if (modificationKey == activeRegionKey && canvasShowsActiveAraRegion) {
    fromCanvas = true;
    revision = araCanvasEditSerial;
    return mainComponent != nullptr ? mainComponent->getProject() : nullptr;
  }
  auto it = araRegions.find(modificationKey);
  // Opening the editor does not select/hydrate every modification. Clones
  // and restored inactive regions can therefore have an archive but no entry
  // in this processor's project cache. Read their edit shell without changing
  // selection or launching analysis. Active analysis owns its own completion.
  if ((it == araRegions.end() || !it->second.project) &&
      modificationKey != activeRegionKey) {
    juce::MemoryBlock archive;
    if (modification->copyProjectArchive(archive)) {
      restoreAraRegionProject(modificationKey, archive.getData(), archive.getSize());
      it = araRegions.find(modificationKey);
    }
  }
  if (it == araRegions.end() || !it->second.project)
    return nullptr;

  // Host-backed project archives omit waveforms. The separately saved render
  // supplies the inactive edited waveform without reading the source or
  // computing mel. Normal activation still hydrates originalWaveform/mel.
  auto &audio = it->second.project->getAudioData();
  if (audio.waveform.getNumSamples() == 0) {
    juce::AudioBuffer<float> processed;
    double rate = 0.0;
    juce::int64 start = 0;
    if (modification->copyProcessedAudio(processed, rate, start) && start == 0) {
      const double projectRate = audio.sampleRate > 0 ? audio.sampleRate : rate;
      if (juce::approximatelyEqual(rate, projectRate))
        audio.waveform.makeCopyOf(processed);
      else
        audio.waveform = AudioResampler::resample(processed, rate, projectRate);
      audio.sampleRate = juce::roundToInt(projectRate);
      ++it->second.revision;
    }
  }
  revision = it->second.revision;
  return it->second.project.get();
}

void PitchNetAudioProcessor::installAraRegionProject(
    juce::ARAPlaybackRegion *region, std::unique_ptr<Project> project) {
  const auto key = pitchnetRegionKey(*region);
  if (pendingRegionCanvasAnalysisKey == key) {
    // Host edits can finish while the editor is closed. Installing preserved
    // state must retire a pending job even when no canvas can be attached.
    regionCanvasAnalysisGeneration.fetch_add(1);
    if (regionCanvasController)
      regionCanvasController->requestCancelLoading();
    pendingRegionCanvasAnalysisKey.clear();
    regionCanvasAnalysisPending.store(false);
  }
  auto &state = araRegions[key];
  ++state.revision;
  // Old undo actions hold pointers to the previous notes and must not survive
  // replacement of that project. The host owns undo of region split/glue.
  state.ensureUndoManager()->clear();
  for (auto& entry : trackUndoManagers) entry.second->removeContext(key);
  if (key == activeRegionKey && mainComponent && canvasShowsActiveAraRegion) {
    auto previous = mainComponent->exchangeProject(nullptr);
    canvasShowsActiveAraRegion = false;
  }
  state.project = std::move(project);
  if (key == activeRegionKey) {
    updateActiveAraRegionProperties(region);
    showAraRegionProjectIfActive(key);
  }
}

bool PitchNetAudioProcessor::serializeAraRegionProject(
    const juce::String &regionKey, juce::MemoryBlock &out) const {
  out.setSize(0);

  const Project *project = nullptr;
  if (regionKey == activeRegionKey && canvasShowsActiveAraRegion &&
      mainComponent != nullptr)
    project = mainComponent->getProject();
  // Editor already closed (or the canvas no longer owns the project): the
  // processor's snapshot is the last editor state and is fresher than the
  // region cache, which is only refreshed when the canvas is released. Without
  // this, a global switch changed just before saving was written to the VST
  // state but not to the ARA region archive (D-166).
  if (project == nullptr && regionKey == araAnalysisSnapshotRegionKey &&
      araAnalysisProjectSnapshot)
    project = araAnalysisProjectSnapshot.get();
  if (project == nullptr) {
    const auto it = araRegions.find(regionKey);
    if (it != araRegions.end())
      project = it->second.project.get();
  }
  if (project == nullptr)
    return false;

  return ProjectSerializer::toBinaryArchive(
             *project, out,
             ProjectSerializer::BinaryArchiveMode::hostBackedARA) &&
         out.getSize() > 0;
}

bool PitchNetAudioProcessor::hasAraRegionProject(
    const juce::String &regionKey) const {
  if (regionKey == activeRegionKey && canvasShowsActiveAraRegion &&
      mainComponent != nullptr && mainComponent->getProject() != nullptr)
    return true;
  const auto it = araRegions.find(regionKey);
  return it != araRegions.end() && it->second.project != nullptr;
}

bool PitchNetAudioProcessor::araRegionProjectNeedsSourceHydration(
    const juce::String &regionKey) const {
  const Project *project = nullptr;
  if (regionKey == activeRegionKey && canvasShowsActiveAraRegion &&
      mainComponent != nullptr)
    project = mainComponent->getProject();
  if (project == nullptr) {
    const auto it = araRegions.find(regionKey);
    if (it != araRegions.end())
      project = it->second.project.get();
  }

  if (project == nullptr)
    return false;

  const auto &audioData = project->getAudioData();
  return audioData.waveform.getNumSamples() <= 0 ||
         audioData.originalWaveform.getNumSamples() <= 0 ||
         audioData.melSpectrogram.empty();
}


bool PitchNetAudioProcessor::hydrateAraRegionProject(
    const juce::String &regionKey,
    const juce::AudioBuffer<float> &sourceBuffer,
    double sourceSampleRate) {
  if (regionKey.isEmpty() || sourceBuffer.getNumChannels() <= 0 ||
      sourceBuffer.getNumSamples() <= 0 || sourceSampleRate <= 0.0)
    return false;

  Project *project = nullptr;
  if (regionKey == activeRegionKey && canvasShowsActiveAraRegion &&
      mainComponent != nullptr)
    project = mainComponent->getProject();
  if (project == nullptr) {
    const auto it = araRegions.find(regionKey);
    if (it != araRegions.end())
      project = it->second.project.get();
  }
  if (project == nullptr)
    return false;

  auto &audioData = project->getAudioData();

  // A freshly split clone arrives with everything already populated, so
  // hydration is a no-op for it.
  const bool takesEarlyOut = audioData.waveform.getNumSamples() > 0 &&
                             audioData.originalWaveform.getNumSamples() > 0 &&
                             !audioData.melSpectrogram.empty();
  if (takesEarlyOut)
    return true;

  // Region analysis is stored at PitchNet's working rate, which can differ
  // from the ARA source rate. Recreate the same resampled pristine buffer that
  // EditorController produced during the original analysis.
  const double projectSampleRate =
      audioData.sampleRate > 0 ? static_cast<double>(audioData.sampleRate)
                               : sourceSampleRate;
  juce::AudioBuffer<float> resampledSource;
  const juce::AudioBuffer<float> *hydratedSource = &sourceBuffer;
  if (!juce::approximatelyEqual(projectSampleRate, sourceSampleRate)) {
    resampledSource = AudioResampler::resample(
        sourceBuffer, sourceSampleRate, projectSampleRate);
    if (resampledSource.getNumSamples() <= 0)
      return false;
    hydratedSource = &resampledSource;
  }

  // A timeline-era length check lived here: it compared the end of
  // playbackRegionRanges against the source buffer length, on the assumption
  // that both ran from timeline zero. Ranges are now in modification time and
  // the buffer is always the whole modification, so that comparison only
  // passed when a region happened to end at the end of the take - and sent
  // every other region into a needless full re-analysis, discarding its edits.

  audioData.sampleRate = juce::roundToInt(projectSampleRate);
  if (audioData.originalWaveform.getNumSamples() <= 0)
    audioData.originalWaveform.makeCopyOf(*hydratedSource);

  if (audioData.melSpectrogram.empty()) {
    const auto &sourceWaveform = audioData.originalWaveform;
    MelSpectrogram melComputer(audioData.sampleRate, N_FFT, HOP_SIZE,
                               NUM_MELS, FMIN, FMAX);
    audioData.melSpectrogram = melComputer.compute(
        sourceWaveform.getReadPointer(0), sourceWaveform.getNumSamples());
    if (audioData.melSpectrogram.empty()) {
      ARA_DIAG("hydrateFailed key=" + regionKey + " reason=melComputeFailed");
      return false;
    }
  }

  // Prefer the separately persisted render as the authoritative waveform: it
  // already contains every saved edit, including global processing. Start from
  // the pristine source - the whole modification, in modification time, with no
  // timeline padding - and let the processed audio replace it where present.
  if (audioData.waveform.getNumSamples() <= 0) {
    audioData.waveform.makeCopyOf(*hydratedSource);

    if (regionKey == activeRegionKey && activeModification != nullptr) {
      juce::AudioBuffer<float> processedAudio;
      double processedRate = 0.0;
      juce::int64 processedStartInModification = 0;
      const bool hasProcessedAudio = activeModification->copyProcessedAudio(
          processedAudio, processedRate, processedStartInModification);

      // Processed audio is modification-scoped and stored at offset zero, so
      // it already IS the edited waveform for the whole take. The previous
      // timeline splice rebuilt the buffer starting at the region's offset
      // into the modification, which then got published at offset zero - so
      // every region read its own offset into an already-offset buffer and
      // played the wrong part of the take.
      if (hasProcessedAudio && processedAudio.getNumSamples() > 0) {
        jassert(processedStartInModification == 0);
        if (!juce::approximatelyEqual(processedRate, projectSampleRate)) {
          auto converted = AudioResampler::resample(
              processedAudio, processedRate, projectSampleRate);
          if (converted.getNumSamples() > 0)
            audioData.waveform.makeCopyOf(converted);
        } else {
          audioData.waveform.makeCopyOf(processedAudio);
        }
      }
    }
  }

  // Untouched regions and processed renders that no longer cover a
  // trimmed/extended region remain source-backed. There is intentionally no
  // per-note waveform reconstruction path: the composite render is now the
  // sole persisted edited-audio representation.
  if (pendingRegionCanvasAnalysisKey == regionKey) {
    pendingRegionCanvasAnalysisKey.clear();
    regionCanvasAnalysisPending.store(false);
  }
  return true;
}

bool PitchNetAudioProcessor::araRegionProjectAppearsToCover(
    const juce::String &regionKey, double regionStart, double regionEnd) const {
  const Project *project = nullptr;
  if (regionKey == activeRegionKey && canvasShowsActiveAraRegion &&
      mainComponent != nullptr)
    project = mainComponent->getProject();
  if (project == nullptr) {
    const auto it = araRegions.find(regionKey);
    if (it != araRegions.end())
      project = it->second.project.get();
  }
  return project != nullptr &&
         projectAppearsToCoverRegion(*project, regionStart, regionEnd);
}

bool PitchNetAudioProcessor::restoredAraProjectAppearsToCover(
    double regionStart, double regionEnd) const {
  return araAnalysisProjectSnapshot != nullptr &&
         projectAppearsToCoverRegion(*araAnalysisProjectSnapshot, regionStart,
                                     regionEnd);
}

void PitchNetAudioProcessor::restoreAraRegionProject(const juce::String &regionKey,
                                                     const void *data,
                                                     size_t sizeInBytes) {
  ARA_DIAG("restoreProject key=" + regionKey + " bytes=" +
           juce::String((int)sizeInBytes) + " activeKey=" + activeRegionKey);
  if (regionKey.isEmpty() || data == nullptr || sizeInBytes == 0)
    return;

  auto installRestoredProject = [this, &regionKey](
                                    std::unique_ptr<Project> project) {
    attachMacroParameters(*project);
    applyDocumentSynthesisEngine(*project);
    applySharedDocumentEngine(*project);

    // Restored state is filed under the live key by the document controller, so
    // there is no archived-to-live migration left to do. What stood here
    // matched an incoming archived key against the active region's archived key
    // and moved the Project across; both keys are now the same family.
    //
    // The active region may still have started a fresh analysis before its
    // archive arrived, so that analysis is invalidated below to stop its
    // original notes overwriting the restored edits.
    const juce::String liveKey =
        regionKey == activeRegionKey ? activeRegionKey : juce::String();

    ARA_DIAG("restoreInstall key=" + regionKey +
             " live=" + juce::String(liveKey.isEmpty() ? 0 : 1) +
             " editor=" + juce::String(mainComponent != nullptr ? 1 : 0));

    auto &archivedState = araRegions[regionKey];
    // N10 (D-350): a replacement destroys the previous Project; drop whatever
    // the editor published from it first.
    if (mainComponent != nullptr && archivedState.project &&
        archivedState.project.get() != project.get())
      mainComponent->releaseBorrowedProject(archivedState.project.get());
    archivedState.project = std::move(project);
    archivedState.ensureUndoManager()->clear();
    for (auto& entry : trackUndoManagers) entry.second->removeContext(regionKey);

    if (liveKey.isEmpty())
      return;

    regionCanvasAnalysisGeneration.fetch_add(1);
    if (regionCanvasController)
      regionCanvasController->requestCancelLoading();
    if (pendingRegionCanvasAnalysisKey == liveKey)
      pendingRegionCanvasAnalysisKey.clear();
    regionCanvasAnalysisPending.store(false);

    auto &liveState = araRegions[liveKey];
    auto *liveUndoManager = liveState.ensureUndoManager();
    liveUndoManager->clear();

    if (mainComponent == nullptr || liveKey != activeRegionKey)
      return;

    ARA_DIAG("restoreShell key=" + liveKey + " hasProject=" +
             juce::String(liveState.project != nullptr ? 1 : 0) +
             " wf=" +
             juce::String(liveState.project != nullptr
                              ? (int)liveState.project->getAudioData()
                                    .waveform.getNumSamples()
                              : -1) +
             " mel=" +
             juce::String(liveState.project != nullptr
                              ? (int)liveState.project->getAudioData()
                                    .melSpectrogram.size()
                              : -1) +
             " activeMod=" +
             juce::String(activeModification != nullptr ? 1 : 0));

    if (liveState.project != nullptr &&
        (liveState.project->getAudioData().waveform.getNumSamples() <= 0 ||
         liveState.project->getAudioData().originalWaveform.getNumSamples() <=
             0 ||
         liveState.project->getAudioData().melSpectrogram.empty())) {
      // Keep the restored analysis shell out of the editor until its immutable
      // source, source-derived mel, and rendered waveform have been rebuilt.
      // Otherwise an edit could synthesize without all required inputs.
      if (mainComponent->getProject() != nullptr) {
        auto displaced = mainComponent->exchangeProject(nullptr);
        juce::ignoreUnused(displaced);
      }
      bindAraUndoManager(liveUndoManager);
      canvasShowsActiveAraRegion = false;
      pendingRegionCanvasAnalysisKey.clear();
      regionCanvasAnalysisPending.store(false);
      mainComponent->setStatusMessage(TR("progress.analyzing"));
      mainComponent->showAnalysisProgress(0.0);

      if (araDocumentController != nullptr && activeModification != nullptr) {
        for (auto *region : activeModification->getPlaybackRegions<
                 juce::ARAPlaybackRegion>()) {
          if (region == nullptr || pitchnetRegionKey(*region) != liveKey)
            continue;
          pendingRegionCanvasAnalysisKey = liveKey;
          regionCanvasAnalysisPending.store(true);
          araDocumentController->setCurrentPlaybackRegion(region);
          araDocumentController->requestRegionCanvasAnalysis(region);
          break;
        }
      }
      return;
    }

    auto displaced =
        mainComponent->exchangeProject(std::move(liveState.project));
    juce::ignoreUnused(displaced);
    bindAraUndoManager(liveUndoManager);
    mainComponent->updateHostAudioTimelineOffset(0.0);
    pushTimelineDisplayOffset();
    if (auto *shown = mainComponent->getProject())
      stampActiveRegionSpan(*shown);
    const double bindStartMs = juce::Time::getMillisecondCounterHiRes();
    mainComponent->bindRealtimeProcessor(realtimeProcessor);
    lastActivationBindMs.store(
        juce::Time::getMillisecondCounterHiRes() - bindStartMs);
    canvasShowsActiveAraRegion = true;
    mainComponent->hideAnalysisProgress();
    {
      const auto span = activeRegionSpanInModificationTime();
      const double focusStartMs = juce::Time::getMillisecondCounterHiRes();
      mainComponent->focusTimelineRange(span.first, span.second);
      lastActivationFocusMs.store(
          juce::Time::getMillisecondCounterHiRes() - focusStartMs);
    }
  };

  auto project = std::make_unique<Project>();
  // D-180: measurement only. Includes the mel rebuild that v10+ archives do on
  // load; that is the cost the message thread pays before the new track appears.
  const double restoreStartMs = juce::Time::getMillisecondCounterHiRes();
  const bool binaryRestored =
      ProjectSerializer::fromBinaryArchive(*project, data, sizeInBytes) &&
      projectHasRestorableAnalysisData(*project);
  ARA_DIAG("restoreParse key=" + regionKey + " bin=" +
           juce::String(binaryRestored ? 1 : 0) + " f0=" +
           juce::String((int)project->getAudioData().f0.size()) + " notes=" +
           juce::String((int)project->getNotes().size()) + " wf=" +
           juce::String((int)project->getAudioData().waveform.getNumSamples()) +
           " mel=" +
           juce::String((int)project->getAudioData().melSpectrogram.size()));
  if (binaryRestored) {
    const double parseMs =
        juce::Time::getMillisecondCounterHiRes() - restoreStartMs;
    lastArchiveRestoreMs.store(parseMs);
    lastActivationParseMs.store(parseMs);
    const double installStartMs =
        juce::Time::getMillisecondCounterHiRes();
    installRestoredProject(std::move(project));
    lastActivationInstallMs.store(
        juce::Time::getMillisecondCounterHiRes() - installStartMs);
    return;
  }

  const juce::String json(juce::CharPointer_UTF8(static_cast<const char *>(data)),
                          sizeInBytes);
  const auto parsed = juce::JSON::parse(json);
  project = std::make_unique<Project>();
  const bool jsonRestored =
      parsed.isObject() && ProjectSerializer::fromJson(*project, parsed) &&
      projectHasRestorableAnalysisData(*project);
  const double parseMs =
      juce::Time::getMillisecondCounterHiRes() - restoreStartMs;
  lastArchiveRestoreMs.store(parseMs);
  lastActivationParseMs.store(parseMs);
  if (jsonRestored) {
    const double installStartMs =
        juce::Time::getMillisecondCounterHiRes();
    installRestoredProject(std::move(project));
    lastActivationInstallMs.store(
        juce::Time::getMillisecondCounterHiRes() - installStartMs);
  }
}
