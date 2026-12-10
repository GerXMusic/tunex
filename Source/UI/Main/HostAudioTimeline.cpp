// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Host audio feeding, offset remapping and timeline focus, extracted from
// MainComponent.cpp without changing a coordinate conversion or ARA rule.

#include "HostTransportController.h"

#include "../MainComponent.h"
#include "../AraViewFocusPolicy.h"
#include "../CursorFollowPolicy.h"
#include "../HostTimelineStatePolicy.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/Localization.h"
#include "../../Models/Project.h"

void HostTransportController::setHostAudio(const juce::AudioBuffer<float> &buffer,
                                 double sampleRate,
                                 double timelineOffsetSeconds)
{
  if (!owner.isPluginMode())
    return;

  if (!owner.editorController)
    return;

  owner.showAnalysisProgress(0.0);

  juce::Component::SafePointer<MainComponent> safeThis(&owner);
  owner.editorController->setHostAudioAsync(
      buffer, sampleRate,
      [safeThis](double p, const juce::String &msg)
      {
        if (safeThis == nullptr)
          return;
        juce::MessageManager::callAsync([safeThis, p, msg]()
                                        {
          if (safeThis == nullptr)
            return;

          safeThis->toolbar.hideProgress();
          safeThis->showAnalysisProgress(p); });
      },
      [safeThis, timelineOffsetSeconds](const juce::AudioBuffer<float> &original)
      {
        if (safeThis == nullptr)
          return;

        if (safeThis->undoManager)
          safeThis->undoManager->clear();

        auto *project = safeThis->getProject();
        if (!project)
          return;

        project->getAudioData().timelineOffsetSeconds =
            std::max(0.0, timelineOffsetSeconds);

        safeThis->pianoRoll.setProject(project);
        safeThis->pianoRollView.setProject(project);
        safeThis->parameterPanel.setProject(project);
        safeThis->toolbar.setTotalTime(project->getAudioData().getDuration());
        safeThis->toolbar.setTransportEnabled(true);
        safeThis->applyCachedHostLoopRange();

        // 0.5.9 (D-498): sólo la primera apertura ajusta el rango vertical.
        if (!safeThis->firstVerticalFitDone) {
          safeThis->firstVerticalFitDone = true;
          safeThis->pitchViewInitialized = false;
          safeThis->fitAnalyzedPitchRangeToView(*project);
        }

        auto *vocoder = safeThis->editorController
                            ? safeThis->editorController->getVocoder()
                            : nullptr;
        if (vocoder && !vocoder->isLoaded())
        {
          auto modelPath = PlatformPaths::getVocoderModelFile();
          if (modelPath.exists())
          {
            if (!vocoder->loadModel(modelPath))
            {
              juce::AlertWindow::showMessageBoxAsync(
                  juce::AlertWindow::WarningIcon, TR("error.inference_failed"),
                  TR("error.vocoder_load_failed") + "\n" +
                      modelPath.getFullPathName() + "\n\n" +
                      TR("error.check_model_install"));
              safeThis->toolbar.hideProgress();
              return;
            }
          }
          else
          {
            juce::AlertWindow::showMessageBoxAsync(
                juce::AlertWindow::WarningIcon, TR("error.missing_model"),
                TR("error.vocoder_not_found") + "\n" +
                    modelPath.getFullPathName() + "\n\n" +
                    TR("error.install_models"));
            safeThis->toolbar.hideProgress();
            return;
          }
        }

        safeThis->repaint();

        safeThis->notifyProjectDataChanged();

        safeThis->hideAnalysisProgress();
        safeThis->toolbar.hideProgress();
      });
}

void HostTransportController::beginLiveRecording(double sampleRate,
                                       double timelineOffsetSeconds)
{
  if (!owner.isPluginMode())
    return;
  owner.liveRecordingActive = true;
  owner.pianoRoll.beginLiveRecordingWaveform(sampleRate, timelineOffsetSeconds);
}

void HostTransportController::appendLiveRecordingAudio(
    const juce::AudioBuffer<float> &buffer)
{
  if (!owner.isPluginMode())
    return;
  owner.pianoRoll.appendLiveRecordingWaveform(buffer);
}

void HostTransportController::setTimelineDisplayOffset(double seconds)
{
  // Switching active modifications changes project-time coordinates, not the
  // host transport. Preserve both the drawn cursor and any queued host update
  // in host time so the next timer tick cannot restore the old coordinates.
  const bool preserveTrackCursor = owner.pianoRoll.isTrackViewMode();
  const double cursorHostTime =
      owner.pianoRoll.projectToTimeline(owner.pianoRoll.getCursorTime());
  const double pendingHostTime =
      owner.pianoRoll.projectToTimeline(owner.pendingCursorTime.load());

  owner.pianoRoll.setTimelineDisplayOffset(seconds);

  if (preserveTrackCursor)
  {
    const double cursorTime = owner.pianoRoll.timelineToProject(cursorHostTime);
    owner.pianoRoll.setCursorTime(cursorTime);
    owner.pendingCursorTime.store(owner.pianoRoll.timelineToProject(pendingHostTime));
    owner.toolbar.setCurrentTime(cursorTime);
  }

  // owner.pianoRoll's own setter skips repainting when the offset is unchanged,
  // which a right-edge-only resize never changes (the offset is purely
  // start-derived). This is the only signal PluginProcessor sends on ANY
  // active-region property update though, so the highlighted region's
  // extent - which does change on a right-edge resize - would otherwise
  // stay stale until the region is deselected and reselected.
  owner.pianoRoll.repaint();

  // The cached loop range is host timeline seconds, mapped to project time
  // through this same offset - a moved region invalidates that mapping until
  // it is recomputed here.
  owner.applyCachedHostLoopRange();
  // Track mode places every other region through this offset.
  if (owner.pianoRoll.isTrackViewMode())
    owner.pianoRollView.refreshOverview();
}

void HostTransportController::updateHostAudioTimelineOffset(double timelineOffsetSeconds)
{
  if (!owner.isPluginMode())
    return;

  auto *project = owner.getProject();
  if (!project)
    return;

  auto &audioData = project->getAudioData();
  if (audioData.waveform.getNumSamples() == 0 || audioData.sampleRate <= 0)
  {
    audioData.timelineOffsetSeconds = std::max(0.0, timelineOffsetSeconds);
    return;
  }

  const double newOffsetSeconds = std::max(0.0, timelineOffsetSeconds);
  const double oldOffsetSeconds = std::max(0.0, audioData.timelineOffsetSeconds);
  if (std::abs(newOffsetSeconds - oldOffsetSeconds) < 0.000001)
    return;

  const int sampleRate = audioData.sampleRate;
  const int oldOffsetSamples = std::max(
      0, static_cast<int>(std::llround(oldOffsetSeconds * sampleRate)));
  const int newOffsetSamples = std::max(
      0, static_cast<int>(std::llround(newOffsetSeconds * sampleRate)));
  const int oldOffsetFrames = std::max(
      0, static_cast<int>(std::llround(oldOffsetSeconds * sampleRate /
                                       static_cast<double>(HOP_SIZE))));
  const int newOffsetFrames = std::max(
      0, static_cast<int>(std::llround(newOffsetSeconds * sampleRate /
                                       static_cast<double>(HOP_SIZE))));
  const int frameDelta = newOffsetFrames - oldOffsetFrames;

  auto repadBuffer = [&](juce::AudioBuffer<float> &buffer)
  {
    const int oldSamples = buffer.getNumSamples();
    if (oldSamples <= 0)
      return;

    const int contentStart = std::min(oldOffsetSamples, oldSamples);
    const int contentSamples = oldSamples - contentStart;
    const int newSamples = newOffsetSamples + contentSamples;
    juce::AudioBuffer<float> shifted(buffer.getNumChannels(), newSamples);
    shifted.clear();
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
      shifted.copyFrom(ch, newOffsetSamples, buffer, ch, contentStart,
                       contentSamples);
    buffer = std::move(shifted);
  };

  auto repadFloatVector = [&](std::vector<float> &values)
  {
    const int oldSize = static_cast<int>(values.size());
    const int contentStart = std::min(oldOffsetFrames, oldSize);
    std::vector<float> shifted(static_cast<size_t>(
        newOffsetFrames + std::max(0, oldSize - contentStart)));
    std::copy(values.begin() + contentStart, values.end(),
              shifted.begin() + newOffsetFrames);
    values = std::move(shifted);
  };

  auto repadBoolVector = [&](std::vector<bool> &values)
  {
    const int oldSize = static_cast<int>(values.size());
    const int contentStart = std::min(oldOffsetFrames, oldSize);
    std::vector<bool> shifted(static_cast<size_t>(
        newOffsetFrames + std::max(0, oldSize - contentStart)), false);
    for (int i = contentStart; i < oldSize; ++i)
      shifted[static_cast<size_t>(newOffsetFrames + i - contentStart)] =
          values[static_cast<size_t>(i)];
    values = std::move(shifted);
  };

  auto repadMel = [&](std::vector<std::vector<float>> &frames)
  {
    const int oldSize = static_cast<int>(frames.size());
    const int contentStart = std::min(oldOffsetFrames, oldSize);
    const size_t numMels = oldSize > 0 ? frames[static_cast<size_t>(
                                             std::min(contentStart, oldSize - 1))]
                                             .size()
                                       : 0;
    std::vector<std::vector<float>> shifted(
        static_cast<size_t>(newOffsetFrames + std::max(0, oldSize - contentStart)),
        std::vector<float>(numMels, 0.0f));
    std::move(frames.begin() + contentStart, frames.end(),
              shifted.begin() + newOffsetFrames);
    frames = std::move(shifted);
  };

  repadBuffer(audioData.waveform);
  repadBuffer(audioData.originalWaveform);
  repadMel(audioData.melSpectrogram);
  repadFloatVector(audioData.rawF0);
  repadFloatVector(audioData.cleanedF0);
  repadFloatVector(audioData.denseF0);
  repadFloatVector(audioData.f0);
  repadFloatVector(audioData.baseF0);
  repadFloatVector(audioData.basePitch);
  repadFloatVector(audioData.deltaPitch);
  repadBoolVector(audioData.voicedMask);
  repadBoolVector(audioData.vadMask);

  auto shiftFrame = [frameDelta](int frame)
  {
    return std::max(0, frame + frameDelta);
  };

  for (auto &note : project->getNotes())
  {
    note.setStartFrame(shiftFrame(note.getStartFrame()));
    note.setEndFrame(shiftFrame(note.getEndFrame()));
    note.setSrcStartFrame(shiftFrame(note.getSrcStartFrame()));
    note.setSrcEndFrame(shiftFrame(note.getSrcEndFrame()));
    note.setRenderedFrames(shiftFrame(note.getRenderedStartFrame()),
                           shiftFrame(note.getRenderedEndFrame()));
  }

  for (auto &range : audioData.segmentChunkRanges)
  {
    range.first = shiftFrame(range.first);
    range.second = shiftFrame(range.second);
  }

  for (auto &chunk : audioData.segmentDebugChunks)
  {
    chunk.startFrame = shiftFrame(chunk.startFrame);
    chunk.endFrame = shiftFrame(chunk.endFrame);
    for (auto &event : chunk.events)
    {
      event.startFrame = shiftFrame(event.startFrame);
      event.endFrame = shiftFrame(event.endFrame);
      event.attachedStartFrame = shiftFrame(event.attachedStartFrame);
    }
  }

  audioData.timelineOffsetSeconds = newOffsetSeconds;
  owner.toolbar.setTotalTime(audioData.getDuration());
  owner.pianoRoll.setProject(project);
  owner.pianoRollView.setProject(project);
  owner.parameterPanel.setProject(project);
  owner.repaint();
  owner.notifyProjectDataChanged();
}

void HostTransportController::clearHostAudio()
{
  if (!owner.isPluginMode())
    return;

  owner.clearProjectForNewLoad();
  owner.hideAnalysisProgress();
  owner.toolbar.hideProgress();
  owner.notifyProjectDataChanged();
}

void HostTransportController::focusTimelineRange(double startSeconds, double endSeconds)
{
  const double pixelsPerSecond = owner.pianoRoll.getPixelsPerSecond();
  const int visibleWidth = owner.pianoRoll.getVisibleContentWidth();
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("focusTimelineRange start=" + juce::String(startSeconds, 3) +
           " end=" + juce::String(endSeconds, 3) +
           " timelineStart=" + juce::String(owner.pianoRoll.getTimelineStart(), 3) +
           " duration=" + juce::String(owner.pianoRoll.getTimelineDuration(), 3) +
           " pps=" + juce::String(pixelsPerSecond, 3) +
           " width=" + juce::String(visibleWidth) +
           " scrollBefore=" + juce::String(owner.pianoRoll.getScrollX(), 1));
#endif
  if (pixelsPerSecond <= 0.0 || visibleWidth <= 0)
  {
    // D-176: setupARAMode applies the initial host selection before the editor
    // is sized. Keep the span and retry after the layout has run.
    owner.hasPendingTimelineFocus = true;
    owner.pendingTimelineFocusStart = startSeconds;
    owner.pendingTimelineFocusEnd = endSeconds;
    if (!owner.pendingViewRetryScheduled && owner.pendingViewRetries < 10)
    {
      owner.pendingViewRetryScheduled = true;
      juce::Component::SafePointer<MainComponent> safeThis(&owner);
      juce::Timer::callAfterDelay(200, [safeThis]() {
        if (safeThis == nullptr)
          return;
        safeThis->pendingViewRetryScheduled = false;
        ++safeThis->pendingViewRetries;
        if (safeThis->hasPendingPitchFit)
          if (auto *pendingProject = safeThis->getProject())
          {
            safeThis->hasPendingPitchFit = false;
            safeThis->fitAnalyzedPitchRangeToView(*pendingProject);
          }
        if (safeThis->hasPendingTimelineFocus)
        {
          const double pendingStart = safeThis->pendingTimelineFocusStart;
          const double pendingEnd = safeThis->pendingTimelineFocusEnd;
          safeThis->hasPendingTimelineFocus = false;
          safeThis->focusTimelineRange(pendingStart, pendingEnd);
        }
      });
    }
    return;
  }

  owner.hasPendingTimelineFocus = false;
  owner.pendingViewRetries = 0;
  const bool fromOpen = owner.pendingOpenCursorReveal;

  const double timelineStart = owner.pianoRoll.getTimelineStart();
  const double timelineDuration = owner.pianoRoll.getTimelineDuration();
  const auto focus = pitchnet::computeAraViewFocus(
      startSeconds, endSeconds, timelineStart, timelineDuration,
      pixelsPerSecond, visibleWidth);

  // D-176: cover the selected region before clamping the scroll. Otherwise a
  // region beyond the current project window is unreachable until playback
  // extends the timeline.
  if (focus.timelineEnd > timelineStart + timelineDuration)
    owner.pianoRoll.extendTimelineTo(focus.timelineEnd);

  // D-180-R: a selection focus must not hide an edit cursor that was already
  // on screen while the transport is stopped (R2).
  const double focusCursorTime = owner.pianoRoll.getCursorTime();
  const bool focusCursorWasVisible = owner.cursorIsVisible(focusCursorTime);

  bool focusCursorRestored = false;
  if (pitchnet::shouldApplyFocusScroll(owner.isPlaying))
  {
    owner.pianoRoll.setScrollX(focus.scrollX); // clamps to the timeline start/end
    if ((fromOpen && !owner.isPlaying && focusCursorTime > 0.01) ||
        pitchnet::shouldRestoreCursorAfterFocus(
            owner.isPlaying, focusCursorWasVisible,
            owner.cursorIsVisible(focusCursorTime)))
    {
      owner.pianoRoll.setScrollX(pitchnet::scrollXToRevealCursor(
          focusCursorTime, owner.pianoRoll.getScrollX(),
          static_cast<double>(owner.pianoRoll.getPixelsPerSecond()),
          owner.pianoRoll.getVisibleContentWidth(), owner.pianoRoll.getTimelineStart(),
          owner.pianoRoll.getTimelineDuration()));
      focusCursorRestored = true;
      ++owner.latencyTrace.focusRestoreCount;
    }
  }
#if PITCHNET_ARA_DIAGNOSTICS && PITCHNET_LOGGING_ENABLED
  ARA_DIAG("focusTimelineRange applied timelineEnd=" +
           juce::String(focus.timelineEnd, 3) +
           " scrollAfter=" + juce::String(owner.pianoRoll.getScrollX(), 1) +
           " cursorRestored=" + (focusCursorRestored ? "1" : "0"));
#endif
  owner.pianoRollView.repaintOverviewViewport();

  // D-180-R: measurement only. What the selection focus actually left on screen.
  owner.latencyTrace.lastFocusAtMs = owner.nowMs();
  owner.latencyTrace.lastFocusSpanStart = startSeconds;
  owner.latencyTrace.lastFocusScrollX = owner.pianoRoll.getScrollX();
  owner.latencyTrace.lastFocusCursorTime = focusCursorTime;
  owner.latencyTrace.lastFocusCursorWasVisible = focusCursorWasVisible;
  owner.latencyTrace.lastFocusCursorVisibleAfter = owner.cursorIsVisible(focusCursorTime);
  owner.latencyTrace.lastFocusCursorRestored = focusCursorRestored;

  // D-180-R5: while playing, a track switch must not suppress follow; the
  // current view stays until the next position update keeps the playhead
  // visible. Stopped selections still get the 1.2 s selection priority.
  if (pitchnet::shouldApplyFocusScroll(owner.isPlaying))
    owner.suppressPlaybackFollowUntilMs =
        juce::Time::getMillisecondCounterHiRes() + 1200.0;
  else
    owner.suppressPlaybackFollowUntilMs = 0.0;
}

void HostTransportController::updateHostTimelineState(double bpm, int numerator,
                                            int denominator)
{
  if (!owner.isPluginMode())
    return;

  owner.hasCachedHostTimelineState = true;
  owner.cachedHostTempoBpm = bpm;
  owner.cachedHostBeatNumerator = numerator;
  owner.cachedHostBeatDenominator = denominator;

  // Analysis and project restoration can replace timeline settings without a
  // host tempo change. Reapply the host values whenever a project is bound.
  //
  // R4 (D-317): with a real host tempo map the cursor BPM is display only and
  // the project keeps its saved fallback; without a map it is the fallback and
  // is stored, as it always was.
  const bool persist = shouldPersistHostCursorTempo(owner.hostTempoMap);
  if (auto *project = owner.getProject())
    applyHostTimelineStateToProject(*project, owner.hostTempoMap, bpm, numerator,
                                    denominator);
  owner.parameterPanel.setHostTimelineState(bpm, numerator, denominator, persist);
  owner.pianoRoll.setTimelineTempoBpm(bpm, persist);
  owner.pianoRoll.setTimelineBeatSignature(numerator, denominator, persist);
}

void HostTransportController::updateHostTempoMap(
    std::shared_ptr<const HostTempoMap> tempoMap)
{
  if (!owner.isPluginMode())
    return;

  // Same snapshot: nothing to owner.repaint or rebuild.
  if (owner.hostTempoMap == tempoMap)
    return;

  owner.hostTempoMap = std::move(tempoMap);
  owner.pianoRoll.setHostTempoMap(owner.hostTempoMap);
  // The ghosts are placed through the tempo map, so a new map moves them.
  owner.refreshMidiGuideUi();
}

void MainComponent::focusTimelineRangeOnFirstView(double startSeconds,
                                                  double endSeconds)
{
  if (!pitchnet::shouldFocusRegionOnActivation(!firstHorizontalFocusDone))
    return;
  firstHorizontalFocusDone = true;
  focusTimelineRange(startSeconds, endSeconds);
}

