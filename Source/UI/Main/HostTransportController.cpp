// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Transport commands and host playback/loop state, extracted from
// MainComponent.cpp without changing any transport decision.

#include "HostTransportController.h"

#include "../MainComponent.h"
#include "../CursorFollowPolicy.h"

void HostTransportController::play()
{
  owner.auditionOutput.yieldToTransport(); // the user's transport choice wins
  owner.suppressPendingDragAudition(); // a drag rendering still in flight
  auto *project = owner.getProject();

  // In plugin mode, playback is controlled by the host. Update immediately for
  // responsiveness; host/ARA callbacks will keep the state in sync.
  if (owner.isPluginMode())
  {
    if (owner.onRequestHostPlayState)
      owner.onRequestHostPlayState(true);
    owner.isPlaying = true;
    owner.toolbar.setPlaying(true);
    owner.pianoRoll.setPlaybackActive(true);
    return;
  }

  if (!project || project->getAudioData().waveform.getNumSamples() == 0)
  {
    owner.isPlaying = false;
    owner.toolbar.setPlaying(false);
    owner.pianoRoll.setPlaybackActive(false);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;

  const auto &loopRange = project->getLoopRange();
  if (loopRange.isValid())
  {
    double position = audioEngine->getPosition();
    if (position < loopRange.startSeconds || position >= loopRange.endSeconds)
    {
      audioEngine->seek(loopRange.startSeconds);
      owner.pianoRoll.setCursorTime(loopRange.startSeconds);
      owner.toolbar.setCurrentTime(loopRange.startSeconds);
    }
  }

  owner.isPlaying = true;
  owner.toolbar.setPlaying(true);
  owner.pianoRoll.setPlaybackActive(true);
  audioEngine->play();
}

void HostTransportController::pause()
{
  owner.auditionOutput.yieldToTransport(); // the user's transport choice wins
  owner.suppressPendingDragAudition();
  if (owner.previewRegionActive)
  {
    owner.finishPreviewRegion(true);
    return;
  }

  // In plugin mode, playback is controlled by the host
  if (owner.isPluginMode())
  {
    if (owner.onRequestHostPlayState)
      owner.onRequestHostPlayState(false);
    owner.isPlaying = false;
    owner.toolbar.setPlaying(false);
    owner.pianoRoll.setPlaybackActive(false);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  owner.isPlaying = false;
  owner.toolbar.setPlaying(false);
  owner.pianoRoll.setPlaybackActive(false);
  audioEngine->pause();
}

void HostTransportController::stop()
{
  owner.auditionOutput.yieldToTransport(); // the user's transport choice wins
  owner.suppressPendingDragAudition();
  if (owner.previewRegionActive)
  {
    owner.finishPreviewRegion(false);
  }

  // In plugin mode, playback is controlled by the host
  if (owner.isPluginMode())
  {
    if (owner.onRequestHostStop)
      owner.onRequestHostStop();
    owner.isPlaying = false;
    owner.toolbar.setPlaying(false);
    owner.pianoRoll.setPlaybackActive(false);
    owner.seek(0.0);
    return;
  }

  // Standalone mode: use AudioEngine for playback
  auto *audioEngine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  owner.isPlaying = false;
  owner.toolbar.setPlaying(false);
  owner.pianoRoll.setPlaybackActive(false);
  audioEngine->stop();
  // With Auto Scroll off, don't jump the view back to the start.
  owner.seek(0.0, owner.toolbar.isFollowPlayback());
}

void HostTransportController::seek(double time, bool scrollToCursor)
{
  // In plugin mode, request a host seek when the host supports it and update
  // the UI cursor immediately for responsiveness.
  if (owner.isPluginMode())
  {
    // 'time' is project time; the host expects its own timeline.
    if (owner.onRequestHostSeek)
      owner.onRequestHostSeek(owner.pianoRoll.projectToTimeline(time));
    owner.pendingCursorTime.store(time);
    owner.pianoRoll.setCursorTime(time);
    owner.toolbar.setCurrentTime(time);
    return;
  }

  // Standalone mode: use AudioEngine for seeking
  auto *audioEngine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr;
  if (!audioEngine)
    return;
  audioEngine->seek(time);
  owner.pendingCursorTime.store(time);
  owner.pianoRoll.setCursorTime(time);
  owner.toolbar.setCurrentTime(time);

  if (!scrollToCursor)
    return;

  // Scroll view to make cursor visible
  float cursorX = static_cast<float>(time * owner.pianoRoll.getPixelsPerSecond());
  float viewWidth = static_cast<float>(owner.pianoRoll.getVisibleContentWidth());
  float scrollX = static_cast<float>(owner.pianoRoll.getScrollX());

  // If cursor is outside visible area, scroll to show it
  if (cursorX < scrollX || cursorX > scrollX + viewWidth)
  {
    // Center cursor in view, or scroll to start if time is 0
    double newScrollX;
    if (time < 0.001)
    {
      newScrollX = 0.0; // Go to start
    }
    else
    {
      newScrollX =
          std::max(0.0, static_cast<double>(cursorX - viewWidth * 0.3));
    }
    owner.pianoRoll.setScrollX(newScrollX);
  }
}

void HostTransportController::jumpTransport(bool forward)
{
  auto *project = owner.getProject();
  if (!project)
    return;

  double currentTime = owner.pendingCursorTime.load();
  if (!owner.isPluginMode())
  {
    if (auto *audioEngine = owner.editorController ? owner.editorController->getAudioEngine() : nullptr)
      currentTime = audioEngine->getPosition();
  }

  const double duration = project->getAudioData().getDuration();
  double targetTime = currentTime;

  if (project->getTimelineDisplayMode() == TimelineDisplayMode::Beats)
  {
    const double bpm = juce::jlimit(20.0, 300.0, project->getTimelineTempoBpm());
    const int numerator = juce::jmax(1, project->getTimelineBeatNumerator());
    const int denominator = juce::jmax(1, project->getTimelineBeatDenominator());
    const double beatSeconds = (60.0 / bpm) * (4.0 / static_cast<double>(denominator));
    const double barSeconds = beatSeconds * static_cast<double>(numerator);

    if (barSeconds > 1.0e-6)
    {
      constexpr double epsilon = 1.0e-6;
      const double barPosition = currentTime / barSeconds;
      targetTime = forward
                       ? (std::floor(barPosition + epsilon) + 1.0) * barSeconds
                       : (std::ceil(barPosition - epsilon) - 1.0) * barSeconds;
    }
  }
  else
  {
    constexpr double epsilon = 1.0e-6;
    targetTime = forward
                     ? (std::floor(currentTime / 2.0 + epsilon) + 1.0) * 2.0
                     : (std::ceil(currentTime / 2.0 - epsilon) - 1.0) * 2.0;
  }

  owner.seek(juce::jlimit(0.0, duration, targetTime));
}

void HostTransportController::updatePlaybackPosition(double timeSeconds)
{
  if (!owner.isPluginMode())
    return;

  owner.lastHostPlaybackSeconds = timeSeconds;

  // The host reports transport position on ITS timeline; everything below is
  // in project time. Convert here, at the boundary. Do not clamp before the
  // conversion - with a negative display offset a valid host position maps to
  // a valid project position that a zero clamp would destroy.
  // Track mode may show host time before the active take's own zero, i.e. a
  // negative project time; the canvas's timeline start is the true floor.
  double displayTime = std::max(owner.pianoRoll.getTimelineStart(),
                                owner.pianoRoll.timelineToProject(timeSeconds));

  // The host playhead can continue past the active ARA region. Retain that
  // furthest position as part of the timeline so follow-playback can scroll
  // there instead of stopping at the region's audio end.
  if (owner.pianoRoll.extendTimelineTo(displayTime))
    owner.pianoRollView.refreshOverview();

  // D-180: measurement only. Split a stopped seek from playback so the first
  // paint after each can be timed separately. owner.pendingStoppedHostSeek is the
  // behaviour flag: the view follows a host seek even with the transport
  // stopped.
  if (!owner.isPlaying)
  {
    const bool newSeek =
        owner.latencyTrace.stoppedSeekMs == 0.0 ||
        std::abs(displayTime - owner.latencyTrace.stoppedSeekTarget) > 0.05;
    if (newSeek)
    {
      if (owner.latencyTrace.stoppedSeekAppliedMs != 0.0 ||
          owner.latencyTrace.stoppedSeekMs == 0.0)
      {
        owner.latencyTrace.stoppedSeekMs = owner.nowMs();
        owner.latencyTrace.stoppedSeekAppliedMs = 0.0;
        owner.latencyTrace.stoppedSeekFirstPaintMs = 0.0;
        owner.latencyTrace.stoppedSeekCursorVisible = false;
        owner.latencyTrace.stoppedSeekPaintBase = owner.pianoRoll.getPaintCount();
      }
      owner.latencyTrace.stoppedSeekTarget = displayTime;
      owner.pendingStoppedHostSeek = true;
    }
  }
  else if (owner.latencyTrace.playStateMs > 0.0 &&
           owner.latencyTrace.playCursorMs == 0.0)
  {
    owner.latencyTrace.playCursorMs = owner.nowMs();
    owner.latencyTrace.playCursorPaintBase = owner.pianoRoll.getPaintCount();
  }

  // Update cursor position using the same mechanism as AudioEngine
  owner.pendingCursorTime.store(displayTime);
  owner.hasPendingCursorUpdate.store(true);
}

void HostTransportController::updateHostPlaybackState(bool hostIsPlaying)
{
  if (!owner.isPluginMode())
    return;

  // D-180: measurement only. A stopped -> playing transition starts the clock
  // for the first frame with playback.
  if (!owner.isPlaying && hostIsPlaying)
  {
    // D-180: a selection near the play start must not hide the playhead for
    // the 1.2 s suppression window. Starting the transport is an explicit
    // request to see where it is playing.
    if (pitchnet::shouldClearFollowSuppression(owner.isPlaying, hostIsPlaying))
      owner.suppressPlaybackFollowUntilMs = 0.0;
    owner.latencyTrace.playStateMs = owner.nowMs();
    owner.latencyTrace.playFirstPaintMs = 0.0;
    owner.latencyTrace.playPaintBase = owner.pianoRoll.getPaintCount();
    owner.latencyTrace.playCursorMs = 0.0;
    owner.latencyTrace.playCursorFirstPaintMs = 0.0;
    owner.latencyTrace.playCursorVisible = false;
  }

  // 0.4.0 (V2): a host Play cancels the selection preview (it only sounds
  // while the transport is stopped).
  if (hostIsPlaying)
    owner.cancelSelectionAudition();

  owner.isPlaying = hostIsPlaying;
  owner.toolbar.setPlaying(hostIsPlaying);
  owner.pianoRoll.setPlaybackActive(hostIsPlaying);
  // D-288: un cambio de motor re-renderiza todo el proyecto; con el transporte
  // sonando la publicacion por bloque mezclaria dos motores durante un rato
  // (medido en vivo: 10 notas en Pitchcore y el resto en Vocoder). Se bloquea el
  // selector del rail mientras suena y se explica en el propio rail.
  owner.enginePanel.setEngineEditingEnabled(!hostIsPlaying);
}

void HostTransportController::notifyHostStopped()
{
  if (!owner.isPluginMode())
    return;

  // D-489: el preview de nota no puede dejar el transporte clavado en
  // "sonando". Se actualiza el estado aunque haya preview; updateHostPlaybackState
  // no toca el cursor (el preview lo mueve su propio camino).
  owner.updateHostPlaybackState(false);
}

void HostTransportController::updateHostLoopRange(double startSeconds, double endSeconds,
                                        bool enabled, bool hasRange)
{
  owner.hasCachedHostLoopRange = true;
  owner.cachedHostLoopStartSeconds = startSeconds;
  owner.cachedHostLoopEndSeconds = endSeconds;
  owner.cachedHostLoopEnabled = enabled;
  owner.cachedHostLoopHasRange = hasRange;

  owner.applyCachedHostLoopRange();
}

void HostTransportController::applyCachedHostLoopRange()
{
  if (!owner.hasCachedHostLoopRange)
    return;

  auto *project = owner.getProject();
  if (!project)
    return;

  if (owner.cachedHostLoopHasRange &&
      owner.cachedHostLoopEndSeconds > owner.cachedHostLoopStartSeconds)
  {
    // Cached values are host timeline seconds; the project's loop range is
    // stored in project (modification) time, same as everything else drawn.
    project->setLoopRange(
        owner.pianoRoll.timelineToProject(owner.cachedHostLoopStartSeconds),
        owner.pianoRoll.timelineToProject(owner.cachedHostLoopEndSeconds));
    project->setLoopEnabled(owner.cachedHostLoopEnabled);
  }
  else
  {
    if (owner.cachedHostLoopHasRange)
      project->clearLoopRange();
    else
      project->setLoopEnabled(false);
  }

  owner.toolbar.setLoopEnabled(owner.cachedHostLoopEnabled);
  owner.pianoRoll.repaint();
}
