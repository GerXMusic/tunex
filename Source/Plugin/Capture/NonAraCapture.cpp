// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../PluginProcessor.h"
#include "../../Models/Project.h"
#include "../../Models/Note.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/Localization.h"

#if JucePlugin_Enable_ARA
#include "../ARADocumentController.h"
#endif

#include <algorithm>
#include <cmath>

// V4 (D-404): the audio thread publishes state and never posts work.
//
// Before this phase every cursor tick, hold notice, recording notice, capture
// chunk and finalize called juce::MessageManager::callAsync() from
// processBlock(). callAsync allocates and takes the message queue lock, and the
// queued lambdas held a processor pointer and a controller shared_ptr. Now the
// audio thread only stores atomics; serviceHostUiNotices() runs on the message
// thread from the editor's 60 Hz timer and is the single place that touches
// IMainView.

void PitchNetAudioProcessor::processNonARAMode(
    juce::AudioBuffer<float> &buffer,
    const juce::AudioPlayHead::PositionInfo &posInfo, bool isRealtime) {
  const bool hostIsPlaying = posInfo.getIsPlaying();

  // Analyzed state published by the message thread. The audio thread must not
  // dereference the editor (or its Project) to ask this.
  const bool hasProject =
      uiAnalyzed.load(std::memory_order_acquire) ||
      playbackSnapshotReady.load(std::memory_order_acquire);

  // UI cursor position from host playback position (only when we have analyzed
  // audio). Publication only: the drain calls updatePlaybackPosition().
  if (isRealtime && uiPresent.load(std::memory_order_relaxed)) {
    auto state = hostUiSyncState;
    if (hostIsPlaying && hasProject) {
      // Only sync cursor after capture is complete and analyzed
      double timeInSeconds = 0.0;
      if (auto samples = posInfo.getTimeInSamples())
        timeInSeconds = static_cast<double>(*samples) / hostSampleRate;
      else if (auto time = posInfo.getTimeInSeconds())
        timeInSeconds = *time;

      state->latestSeconds.store(timeInSeconds, std::memory_order_relaxed);
      state->posPending.store(true, std::memory_order_release);
    } else if (!hostIsPlaying && hasProject) {
      state->stoppedPending.store(true, std::memory_order_release);
    }
  }

  if (!hostIsPlaying) {
    // Still let the capture state machine observe transport stop so it can
    // finalize; the message-thread drain runs finalizeCapture().
    captureController->processBlock(buffer, false);

    // Audition the synthesized edit for the selected range while stopped.
    // Only fires when a project is analyzed and ready, so it never interferes
    // with capture finalization above.
    if (processPluginPreview(buffer))
      return;

    buffer.clear();
    return;
  }

  if (!isCaptureArmed() && hasProject) {
    if (!realtimeProcessor.isReady())
      return;

    // Save dry copy for dry/wet mixing, into a buffer prepared up front: the
    // host buffer is written in place instead of staging a second full block.
    const float dryWet = dryWetParamValue->load();
    juce::AudioBuffer<float> *dry = nullptr;
    if (dryWet < 99.9f)
      dry = &nonAraDryScratch.captureDry(buffer);

    // Real-time pitch correction mode. Input and output are the same host
    // buffer: processBlock() reads the input only for passthrough cases, and
    // the dry copy above already holds what the mix needs.
    if (realtimeProcessor.processBlock(buffer, buffer, &posInfo)) {
      if (dry != nullptr)
        applyOutputProcessing(buffer, *dry);
      else {
        juce::AudioBuffer<float> noDry;
        applyOutputProcessing(buffer, noDry);
      }
    }
    return;
  }

  // Capture mode
  const auto stateBeforeCapture = captureController->getState();
  if (stateBeforeCapture == NonAraCaptureController::State::WaitingForAudio) {
    double offset = 0.0;
    if (auto samples = posInfo.getTimeInSamples())
      offset = std::max(0.0, static_cast<double>(*samples) / hostSampleRate);
    else if (auto seconds = posInfo.getTimeInSeconds())
      offset = std::max(0.0, *seconds);
    captureTimelineOffsetSeconds.store(offset, std::memory_order_relaxed);
    liveCaptureUiState->timelineOffsetSeconds.store(
        offset, std::memory_order_relaxed);
  }

  std::optional<juce::int64> captureHostPosition;
  if (auto samples = posInfo.getTimeInSamples())
    captureHostPosition = *samples;
  else if (auto seconds = posInfo.getTimeInSeconds())
    captureHostPosition = static_cast<juce::int64>(
        std::llround(*seconds * hostSampleRate));
  captureController->processBlock(buffer, hostIsPlaying, captureHostPosition);

  auto captureUi = liveCaptureUiState;
  const auto hold = captureController->getHoldReason();
  if (hold != lastCaptureHoldReason) {
    lastCaptureHoldReason = hold;
    if (hold != NonAraCaptureController::HoldReason::None)
      captureUi->holdReason.store(static_cast<int>(hold),
                                  std::memory_order_release);
  }

  const auto currentState = captureController->getState();
  if (currentState == NonAraCaptureController::State::Capturing &&
      lastCaptureUiState != NonAraCaptureController::State::Capturing)
    captureUi->recordingPending.store(true, std::memory_order_release);
  lastCaptureUiState = currentState;

  const int latest = captureController->getCapturedSampleCount();
  if (latest > captureUi->latestSamples.load(std::memory_order_relaxed)) {
    captureUi->latestSamples.store(latest, std::memory_order_release);
    captureUi->pending.store(true, std::memory_order_release);
  }

  // Passthrough during capture
}

// ============================================================================
// Non-ARA Capture Control
// ============================================================================

void PitchNetAudioProcessor::handleAsyncUpdate() {
  if (wrapperType == wrapperType_AudioUnit)
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}
                          .withTailLengthChanged(true));
}

void PitchNetAudioProcessor::startCapture() {
  auto state = liveCaptureUiState;
  state->generation.fetch_add(1);
  state->pending.store(false);
  state->recordingPending.store(false);
  state->holdReason.store(-1);
  state->latestSamples.store(0);
  state->sentSamples.store(0);
  state->timelineOffsetSeconds.store(0.0);
  captureTimelineOffsetSeconds.store(0.0);
  lastCaptureHoldReason = NonAraCaptureController::HoldReason::None;
  captureController->resetToWaiting();
  handleAsyncUpdate();
}

void PitchNetAudioProcessor::stopCapture() {
  captureController->stop();
  handleAsyncUpdate();
}

void PitchNetAudioProcessor::flushLiveCaptureUpdateToUi() {
  auto state = liveCaptureUiState;
  if (!state->pending.exchange(false))
    return;

  const int start = state->sentSamples.load();
  const int end = state->latestSamples.load();
  if (end <= start)
    return;

  auto chunk = captureController->copyCapturedAudioRange(start, end - start);
  if (mainComponent == nullptr)
    return;
  if (start == 0)
    mainComponent->beginLiveRecording(hostSampleRate,
                                      state->timelineOffsetSeconds.load());
  mainComponent->appendLiveRecordingAudio(chunk);
  state->sentSamples.store(end);
}

void PitchNetAudioProcessor::serviceHostUiNotices() {
  // Message thread: the editor's 60 Hz timer. This is the only place that reads
  // the audio thread's publications and calls into IMainView.
  if (mainComponent == nullptr)
    return;

  // Publish what the render path may consult without touching the editor.
  uiAnalyzed.store(mainComponent->hasAnalyzedProject(),
                   std::memory_order_release);
  playbackSnapshotReady.store(
      araAnalysisReady && araAnalysisProjectSnapshot != nullptr,
      std::memory_order_release);

  auto state = hostUiSyncState;
  if (state->posPending.exchange(false))
    mainComponent->updatePlaybackPosition(
        state->latestSeconds.load(std::memory_order_relaxed));
  if (state->stoppedPending.exchange(false))
    mainComponent->notifyHostStopped();

  // Host automation of the macro parameters (pitch offset / formant shift).
  if (paramSyncState->needsResynth.exchange(false)) {
    if (auto *project = mainComponent->getProject()) {
      const float po = paramSyncState->pitchOffset.load();
      const float fs = paramSyncState->formantShift.load();
      bool changed = false;
      if (std::abs(project->getGlobalPitchOffset() - po) > 0.001f) {
        project->setGlobalPitchOffset(po);
        changed = true;
      }
      if (std::abs(project->getFormantShift() - fs) > 0.001f) {
        project->setFormantShift(fs);
        changed = true;
      }
      if (changed)
        mainComponent->triggerResynthesis();
    }
  }

  // Capture notices.
  auto captureUi = liveCaptureUiState;
  if (const int hold = captureUi->holdReason.exchange(-1); hold != -1)
    mainComponent->setStatusMessage(
        TR(hold == static_cast<int>(
                        NonAraCaptureController::HoldReason::Capacity)
               ? "progress.capture_limit"
               : "progress.capture_timeline_jump"));
  if (captureUi->recordingPending.exchange(false))
    mainComponent->setStatusMessage(TR("progress.recording"));

  flushLiveCaptureUpdateToUi();

  if (captureController->shouldFinalize()) {
    NonAraCaptureController::FinalizeResult result;
    if (captureController->finalizeCapture(hostSampleRate, result)) {
      auto trimmed = captureController->copyCapturedAudio(result.numSamples);
      captureController->onAnalysisDispatched();
      requestCapturedAudioAnalysis(
          trimmed, result.sampleRate,
          captureTimelineOffsetSeconds.load(std::memory_order_relaxed));
    }
  }

  const auto captureState = captureController->getState();
  const bool armed = captureState == NonAraCaptureController::State::WaitingForAudio ||
                     captureState == NonAraCaptureController::State::Capturing;
  if (armed != uiCaptureArmed) {
    uiCaptureArmed = armed;
    mainComponent->updateRecordArmState(armed);
    // AU tail time notification (never from the audio thread).
    triggerAsyncUpdate();
  }

  transportController.drainUiNotifications();
#if JucePlugin_Enable_ARA
  if (araDocumentController != nullptr)
    araDocumentController->drainRendererUiNotices(mainComponent);
#endif
}

void PitchNetAudioProcessor::requestCapturedAudioAnalysis(
    const juce::AudioBuffer<float> &buffer, double sampleRate,
    double timelineOffsetSeconds) {
  if (buffer.getNumSamples() <= 0 || sampleRate <= 0.0)
    return;

  // Analysis is asynchronous. Preserve the completed regions now rather than
  // trying to recover them from mutable UI/controller state in the callback.
  std::shared_ptr<Project> previousCapturedProject;
  if (mainComponent) {
    if (auto *current = mainComponent->getProject();
        current && current->getAudioData().waveform.getNumSamples() > 0)
      previousCapturedProject = std::make_shared<Project>(*current);
  }
  if (!previousCapturedProject && araAnalysisProjectSnapshot &&
      araAnalysisProjectSnapshot->getAudioData().waveform.getNumSamples() > 0)
    previousCapturedProject =
        std::make_shared<Project>(*araAnalysisProjectSnapshot);

  undoManager->clear();

  if (!araAnalysisController)
    araAnalysisController = makeRenderController();

  araAnalysisSourceKey = 0;
  araAnalysisLoading = true;
  araAnalysisReady = false;
  playbackSnapshotReady.store(false, std::memory_order_release);
  araAnalysisTimelineOffsetSeconds = std::max(0.0, timelineOffsetSeconds);
  araAnalysisProjectSnapshot.reset();
  invalidateAraAnalysisProjectJson();

  if (mainComponent) {
    mainComponent->setStatusMessage(TR("progress.analyzing"));
    mainComponent->showAnalysisProgress(0.0);
  }

  araAnalysisController->setHostAudioAsync(
      buffer, sampleRate,
      [this](double progress, const juce::String &msg) {
        juce::Component::SafePointer<juce::Component> safeMain(
            mainComponent ? mainComponent->getComponent() : nullptr);
        juce::MessageManager::callAsync([safeMain, progress, msg]() {
          if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent())) {
            view->setStatusMessage(msg);
            view->showAnalysisProgress(progress);
          }
        });
      },
      [this, timelineOffsetSeconds,
       previousCapturedProject](const juce::AudioBuffer<float> &) {
        if (!araAnalysisController)
          return;

        auto *analyzedProject = araAnalysisController->getProject();
        if (!analyzedProject)
          return;

        attachMacroParameters(*analyzedProject);

        std::unique_ptr<Project> completedProject;
        const bool hasPreviousCapture =
            previousCapturedProject &&
            previousCapturedProject->getAudioData().waveform.getNumSamples() >
                0;

        if (hasPreviousCapture) {
          completedProject =
              std::make_unique<Project>(*previousCapturedProject);
          auto &dst = completedProject->getAudioData();
          const auto &src = analyzedProject->getAudioData();
          const int dstRate = std::max(1, dst.sampleRate);
          const int sampleOffset = std::max(
              0, static_cast<int>(std::llround(timelineOffsetSeconds *
                                               dstRate)));
          const int frameOffset = std::max(
              0, static_cast<int>(std::llround(
                     timelineOffsetSeconds * dstRate /
                     static_cast<double>(HOP_SIZE))));
          const int captureFrames = std::max(
              1, static_cast<int>(std::ceil(
                     src.waveform.getNumSamples() /
                     static_cast<double>(HOP_SIZE))));
          const int captureEndFrame = frameOffset + captureFrames;

          auto mergeBuffer = [sampleOffset](juce::AudioBuffer<float> &to,
                                             const juce::AudioBuffer<float> &from) {
            const int channels =
                std::max(to.getNumChannels(), from.getNumChannels());
            const int required = sampleOffset + from.getNumSamples();
            if (to.getNumChannels() < channels ||
                to.getNumSamples() < required)
              to.setSize(channels, std::max(to.getNumSamples(), required),
                         true, true, false);
            for (int ch = 0; ch < from.getNumChannels(); ++ch)
              to.copyFrom(ch, sampleOffset, from, ch, 0,
                          from.getNumSamples());
          };
          mergeBuffer(dst.waveform, src.waveform);
          mergeBuffer(dst.originalWaveform, src.originalWaveform);

          auto mergeFloats = [frameOffset](std::vector<float> &to,
                                            const std::vector<float> &from) {
            to.resize(std::max(to.size(), static_cast<size_t>(frameOffset) +
                                             from.size()),
                      0.0f);
            std::copy(from.begin(), from.end(), to.begin() + frameOffset);
          };
          auto mergeBools = [frameOffset](std::vector<bool> &to,
                                           const std::vector<bool> &from) {
            to.resize(std::max(to.size(), static_cast<size_t>(frameOffset) +
                                             from.size()),
                      false);
            for (size_t i = 0; i < from.size(); ++i)
              to[static_cast<size_t>(frameOffset) + i] = from[i];
          };
          mergeFloats(dst.rawF0, src.rawF0);
          mergeFloats(dst.cleanedF0, src.cleanedF0);
          mergeFloats(dst.denseF0, src.denseF0);
          mergeFloats(dst.f0, src.f0);
          mergeFloats(dst.baseF0, src.baseF0);
          mergeFloats(dst.basePitch, src.basePitch);
          mergeFloats(dst.deltaPitch, src.deltaPitch);
          mergeBools(dst.voicedMask, src.voicedMask);
          mergeBools(dst.vadMask, src.vadMask);
          dst.melSpectrogram.resize(
              std::max(dst.melSpectrogram.size(),
                       static_cast<size_t>(frameOffset) +
                           src.melSpectrogram.size()));
          std::copy(src.melSpectrogram.begin(), src.melSpectrogram.end(),
                    dst.melSpectrogram.begin() + frameOffset);

          auto &notes = completedProject->getNotes();
          notes.erase(
              std::remove_if(notes.begin(), notes.end(),
                             [frameOffset, captureEndFrame](const Note &note) {
                               return note.getSrcStartFrame() < captureEndFrame &&
                                      note.getSrcEndFrame() > frameOffset;
                             }),
              notes.end());
          for (auto note : analyzedProject->getNotes()) {
            note.setStartFrame(note.getStartFrame() + frameOffset);
            note.setEndFrame(note.getEndFrame() + frameOffset);
            note.setSrcStartFrame(note.getSrcStartFrame() + frameOffset);
            note.setSrcEndFrame(note.getSrcEndFrame() + frameOffset);
            note.setRenderedFrames(note.getRenderedStartFrame() + frameOffset,
                                   note.getRenderedEndFrame() + frameOffset);
            completedProject->addNote(std::move(note));
          }

          dst.segmentChunkRanges.erase(
              std::remove_if(dst.segmentChunkRanges.begin(),
                             dst.segmentChunkRanges.end(),
                             [frameOffset, captureEndFrame](const auto &range) {
                               return range.first < captureEndFrame &&
                                      range.second > frameOffset;
                             }),
              dst.segmentChunkRanges.end());
          for (auto range : src.segmentChunkRanges)
            dst.segmentChunkRanges.emplace_back(range.first + frameOffset,
                                                range.second + frameOffset);

          dst.segmentDebugChunks.erase(
              std::remove_if(dst.segmentDebugChunks.begin(),
                             dst.segmentDebugChunks.end(),
                             [frameOffset, captureEndFrame](const auto &chunk) {
                               return chunk.startFrame < captureEndFrame &&
                                      chunk.endFrame > frameOffset;
                             }),
              dst.segmentDebugChunks.end());
          for (auto chunk : src.segmentDebugChunks) {
            chunk.startFrame += frameOffset;
            chunk.endFrame += frameOffset;
            for (auto &event : chunk.events) {
              event.startFrame += frameOffset;
              event.endFrame += frameOffset;
              event.attachedStartFrame += frameOffset;
            }
            dst.segmentDebugChunks.push_back(std::move(chunk));
          }

          dst.timelineOffsetSeconds =
              std::min(std::max(0.0, dst.timelineOffsetSeconds),
                       std::max(0.0, timelineOffsetSeconds));
        } else {
          completedProject = std::make_unique<Project>(*analyzedProject);
        }

        araAnalysisProjectSnapshot =
            std::make_unique<Project>(*completedProject);
        invalidateAraAnalysisProjectJson();
        araAnalysisLoading = false;
        araAnalysisReady = araAnalysisProjectSnapshot != nullptr;

        if (mainComponent && araAnalysisReady) {
          mainComponent->restoreProjectSnapshot(*araAnalysisProjectSnapshot);
          // The first capture is local to zero and still needs positioning.
          // Later captures are merged directly at their absolute DAW offset.
          if (!hasPreviousCapture)
            mainComponent->updateHostAudioTimelineOffset(
                araAnalysisTimelineOffsetSeconds);
          // Keep the processor-owned snapshot in the same absolute timeline
          // representation as the UI project for the next capture.
          if (auto *positionedProject = mainComponent->getProject()) {
            araAnalysisProjectSnapshot =
                std::make_unique<Project>(*positionedProject);
            invalidateAraAnalysisProjectJson();
          }
          if (araAnalysisProjectSnapshot)
            publishPersistentProjectSnapshot(*araAnalysisProjectSnapshot);
          mainComponent->bindRealtimeProcessor(realtimeProcessor);
          mainComponent->hideAnalysisProgress();
        } else if (mainComponent) {
          mainComponent->hideAnalysisProgress();
        } else if (araAnalysisProjectSnapshot) {
          // Capture analysis may outlive the editor that started it. Keep
          // headless playback current without doing any project-sized work in
          // processBlock().
          publishPersistentProjectSnapshot(*araAnalysisProjectSnapshot);
          bindRealtimeProcessorHeadless();
        }
        playbackSnapshotReady.store(
            araAnalysisReady && araAnalysisProjectSnapshot != nullptr,
            std::memory_order_release);
        uiAnalyzed.store(araAnalysisReady || (mainComponent != nullptr &&
                                              mainComponent->hasAnalyzedProject()),
                         std::memory_order_release);
      });
}
