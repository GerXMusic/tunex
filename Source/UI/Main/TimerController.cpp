// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// The editor's 60 Hz tick, extracted from MainComponent.cpp without
// changing its order of work, its early returns or what it refreshes.

#include "TimerController.h"

#include "../MainComponent.h"
#include "../CursorFollowPolicy.h"
#include "../EngineLockPolicy.h"
#include "../../Utils/Core/AppLogger.h"

void TimerController::tick()
{
  // D-180: measurement only. A 60 Hz tick that arrives late means the message
  // thread was blocked, which is different from a late state change.
  {
    const double timerNowMs = owner.nowMs();
    if (owner.latencyTrace.lastTimerMs > 0.0)
      owner.latencyTrace.maxTimerGapMs =
          std::max(owner.latencyTrace.maxTimerGapMs,
                   timerNowMs - owner.latencyTrace.lastTimerMs);
    owner.latencyTrace.lastTimerMs = timerNowMs;
  }

  // D-180-R: measurement only. Detect a scroll that collapses to the start
  // between ticks, independently of who caused it.
  {
    const double observedScroll = owner.pianoRoll.getScrollX();
    if (owner.latencyTrace.lastObservedScrollX > 100.0 &&
        observedScroll < 1.0 &&
        std::abs(owner.pianoRoll.getCursorTime()) > 10.0)
    {
      ++owner.latencyTrace.scrollResetCount;
      owner.latencyTrace.scrollResetFrom = owner.latencyTrace.lastObservedScrollX;
      owner.latencyTrace.scrollResetTo = observedScroll;
      owner.latencyTrace.scrollResetAtMs = owner.nowMs();
    }
    owner.latencyTrace.lastObservedScrollX = observedScroll;
  }

  if (owner.latencyTrace.layoutScrollGuardActive &&
      owner.nowMs() > owner.latencyTrace.layoutScrollGuardUntilMs)
    owner.latencyTrace.layoutScrollGuardActive = false;

  owner.pollMcpControl();
  owner.serviceEditRender();

  // D-489/D-529: la UI sigue al host y el bloqueo de motor sigue a la UI.
  // `playing` ya exige un latido reciente del hilo de audio, asi que una pausa
  // de REAPER (que deja de llamar a processBlock sin avisar "parado") ya no
  // puede dejar el selector clavado. Un host vivo manda en los dos sentidos;
  // sin latido solo se corrige una UI que se quedo en "sonando", y solo tras la
  // ventana de confirmacion para no parar la UI a mitad de una reproduccion
  // real. La cadena de Play/flush manda sobre todo lo demas.
  {
    const HostTransportSnapshot host =
        owner.onQueryHostPlaying ? owner.onQueryHostPlaying()
                                 : HostTransportSnapshot{};
    const bool hostFresh = owner.isPluginMode() && host.fresh;
    const bool hostPlaying = owner.isPluginMode() && host.playing;
    const bool transportBusy =
        owner.renderState.flushChainActive || owner.playAfterFlush;
    const double nowMs = owner.nowMs();

    if (hostFresh)
      owner.engineLockSilentSinceMs = 0.0;
    else if (owner.isPluginMode() && owner.isPlaying && !transportBusy)
    {
      if (owner.engineLockSilentSinceMs <= 0.0)
        owner.engineLockSilentSinceMs = nowMs;
    }
    else
      owner.engineLockSilentSinceMs = 0.0;

    const double staleMs = owner.engineLockSilentSinceMs > 0.0
                               ? nowMs - owner.engineLockSilentSinceMs
                               : 0.0;
    if (owner.isPluginMode() &&
        pitchnet::shouldReconcileToHost(owner.isPlaying, hostPlaying,
                                        hostFresh, transportBusy, staleMs))
    {
      owner.engineLockSilentSinceMs = 0.0;
      owner.updateHostPlaybackState(hostPlaying);
    }

    // D-489: red de seguridad. Solo desbloquea, nunca bloquea, y exige 500 ms
    // con UI y host parados para que una notificacion perdida no deje el
    // selector clavado ni un Play optimista lo desbloquee. Mientras la UI sigue
    // "sonando", el contador pertenece al camino de reconciliacion de arriba.
    if (!owner.isPlaying && !hostPlaying && !transportBusy)
    {
      if (!owner.enginePanel.isEngineEditingEnabled())
      {
        if (owner.engineLockSilentSinceMs <= 0.0)
          owner.engineLockSilentSinceMs = nowMs;
        else if (pitchnet::shouldReleaseEngineLock(
                     owner.isPlaying, hostPlaying,
                     nowMs - owner.engineLockSilentSinceMs))
        {
          owner.enginePanel.setEngineEditingEnabled(true);
          owner.engineLockSilentSinceMs = 0.0;
        }
      }
      else
        owner.engineLockSilentSinceMs = 0.0;
    }
  }
  // V6: la falta de modelos GAME se pinta en el rail, nunca en un dialogo. El
  // estado lo publica EditorController::segmentIntoNotes (posiblemente desde
  // un hilo de analisis); aqui solo se recoge y se pinta.
  if (owner.editorController != nullptr)
  {
    EditorController::GameModelsNotice notice;
    if (owner.editorController->takeGameModelsNotice(notice))
    {
      if (notice.missing)
      {
        owner.enginePanel.setBlockNotice(notice.summary, notice.detail);
        owner.gameModelsNoticeText = notice.summary;
      }
      else if (owner.gameModelsNoticeText.isNotEmpty() &&
               owner.enginePanel.getBlockNoticeText() == owner.gameModelsNoticeText)
      {
        owner.enginePanel.setBlockNotice({});
        owner.gameModelsNoticeText.clear();
      }
    }
  }
  // D-309: the border sweep is an animation, not a state change. The render
  // chain only repaints at its edges, so the left-to-right lighting needs the
  // 60 Hz tick while the sweep is active. D-488: this animation only exists
  // with the engine drawer open; closed, the pass has nothing moving to draw
  // (the white line is gone), so repainting 60 Hz would burn paint for nothing.
  if (owner.pianoRoll.isSweepActive() && owner.pianoRoll.isEngineViewActive())
    owner.pianoRoll.repaint();
  owner.rescueStalledRender();
  owner.catchUpStaleAudio();
  owner.dispatchPendingDragAudition();

  // Handle throttled cursor updates (30Hz max)
  if (owner.hasPendingCursorUpdate.load())
  {
    double position = owner.pendingCursorTime.load();
    owner.hasPendingCursorUpdate.store(false);

    if (owner.previewRegionActive)
    {
      if (owner.isPluginMode())
      {
        // ARA editor preview is driven locally below; host stopped/position
        // updates should not interrupt or move that preview.
      }
      else if (position >= owner.previewRegionEndTime)
      {
        owner.finishPreviewRegion(true);
        return;
      }
      else
      {
        owner.pianoRoll.setPreviewPlaybackPosition(position);
        return;
      }
    }

    if (!owner.previewRegionActive || !owner.isPluginMode())
    {
      owner.pianoRoll.setCursorTime(position);
      owner.toolbar.setCurrentTime(position);

      // D-180: follow a stopped host seek as well as playback. The old rule
      // only moved the view while the transport was running, so a cursor
      // outside the window left the notes at the project start until play.
      const bool stoppedSeekMoved = owner.pendingStoppedHostSeek;
      const bool suppressPlaybackFollow =
          juce::Time::getMillisecondCounterHiRes() <
          owner.suppressPlaybackFollowUntilMs;
      if (pitchnet::shouldFollowCursor(owner.isPlaying, stoppedSeekMoved) &&
          owner.toolbar.isFollowPlayback() &&
          (!owner.isPlaying || !suppressPlaybackFollow))
      {
        const double newScrollX = pitchnet::scrollXToRevealCursor(
            position, owner.pianoRoll.getScrollX(),
            static_cast<double>(owner.pianoRoll.getPixelsPerSecond()),
            owner.pianoRoll.getVisibleContentWidth(),
            owner.pianoRoll.getTimelineStart(),
            owner.pianoRoll.getTimelineDuration());
        if (std::abs(newScrollX - owner.pianoRoll.getScrollX()) > 0.01)
          owner.pianoRoll.setScrollX(newScrollX);
      }

      // D-180: measurement only. The stopped-seek event is applied here; the
      // first paint after this point is reported by the timer.
      if (owner.pendingStoppedHostSeek)
      {
        if (owner.latencyTrace.stoppedSeekAppliedMs == 0.0)
        {
          owner.latencyTrace.stoppedSeekAppliedMs = owner.nowMs();
          owner.latencyTrace.stoppedSeekPaintBase = owner.pianoRoll.getPaintCount();
          owner.latencyTrace.stoppedSeekCursorVisible = owner.cursorIsVisible(position);
        }
        owner.pendingStoppedHostSeek = false;
      }
    }
  }

  if (owner.previewRegionActive && owner.isPluginMode())
  {
    const double elapsedSeconds =
        (juce::Time::getMillisecondCounterHiRes() -
         owner.previewRegionWallClockStartMs) /
        1000.0;
    const double previewDuration =
        std::max(0.0, owner.previewRegionEndTime - owner.previewRegionStartTime);
    if (previewDuration > 0.0)
    {
      if (elapsedSeconds >= previewDuration)
      {
        owner.pianoRoll.setPreviewPlaybackPosition(owner.previewRegionEndTime);
        owner.finishPreviewRegion(true);
      }
      else
      {
        owner.pianoRoll.setPreviewPlaybackPosition(owner.previewRegionStartTime +
                                            elapsedSeconds);
      }
    }
  }

  if (owner.isLoadingAudio.load())
  {
    const auto progress = static_cast<float>(owner.loadingProgress.load());

    juce::String msg;
    {
      const juce::ScopedLock sl(owner.loadingMessageLock);
      msg = owner.loadingMessage;
    }

    owner.toolbar.hideProgress();
    owner.showAnalysisProgress(progress);
    owner.lastLoadingMessage = msg;

    return;
  }

  if (owner.lastLoadingMessage.isNotEmpty())
  {
    owner.toolbar.hideProgress();
    owner.hideAnalysisProgress();
    owner.lastLoadingMessage.clear();
  }

  owner.updateUiLatencyPaintTrace();

  // D-180-R3/R4: one sample per observed paint. The 60 Hz timer is enough for
  // the ~500 ms intermediate frame this round is about.
  {
    const auto paintCount = owner.pianoRoll.getPaintCount();
    if (paintCount != owner.latencyTrace.lastSampledPaintCount)
    {
      auto &sample =
          owner.latencyTrace.paintHistory[static_cast<size_t>(
              owner.latencyTrace.paintHistoryNext)];
      sample.atMs = owner.nowMs();
      sample.scrollX = owner.pianoRoll.getScrollX();
      sample.cursorTime = owner.pianoRoll.getCursorTime();
      sample.visibleWidth = owner.pianoRoll.getVisibleContentWidth();
      sample.pixelsPerSecond =
          static_cast<double>(owner.pianoRoll.getPixelsPerSecond());
      sample.cursorVisible =
          owner.cursorIsVisible(sample.cursorTime);
      sample.playbackActive = owner.isPlaying;
      sample.paintCount = paintCount;
      sample.projectNotes = owner.getProject() != nullptr
                                ? static_cast<int>(owner.getProject()->getNotes().size())
                                : 0;
      owner.latencyTrace.paintHistoryNext =
          (owner.latencyTrace.paintHistoryNext + 1) %
          MainComponent::UiLatencyTrace::kPaintHistorySize;
      owner.latencyTrace.paintHistoryCount = std::min(
          owner.latencyTrace.paintHistoryCount + 1,
          MainComponent::UiLatencyTrace::kPaintHistorySize);
      owner.latencyTrace.lastSampledPaintCount = paintCount;
      if (owner.pendingOpenCursorReveal && sample.cursorVisible)
        owner.pendingOpenCursorReveal = false;
    }
  }

  // D-180-R3 fallback: if setup did not call focusTimelineRange, reveal the
  // seeded cursor once the canvas has a real width.
  if (owner.pendingOpenCursorReveal && owner.getProject() != nullptr && !owner.isPlaying)
  {
    const double openCursor = owner.pianoRoll.getCursorTime();
    const int openWidth = owner.pianoRoll.getVisibleContentWidth();
    const double openPps =
        static_cast<double>(owner.pianoRoll.getPixelsPerSecond());
    if (openCursor > 0.01 && openWidth > 0 && openPps > 0.0)
    {
      owner.pianoRoll.setScrollX(pitchnet::scrollXToRevealCursor(
          openCursor, owner.pianoRoll.getScrollX(), openPps, openWidth,
          owner.pianoRoll.getTimelineStart(), owner.pianoRoll.getTimelineDuration()));
      if (owner.cursorIsVisible(openCursor))
        owner.pendingOpenCursorReveal = false;
    }
  }
}
