// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Host transport -> editor UI wiring, extracted from PluginEditor.cpp, which is
// at the size ratchet. No decision changes: same callbacks, same order.

#include "PluginEditor.h"

void PitchNetAudioProcessorEditor::setupHostTransportUiSync(
    bool includePlayState) {
  auto safeMain =
      juce::Component::SafePointer<juce::Component>(mainView->getComponent());

  // D-489: la UI consulta el transporte real del host (atomico, escrito por el
  // hilo de audio). Es la autoridad para bloquear y para la red de seguridad.
  if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
    view->setOnQueryHostPlaying([this]() {
      return audioProcessor.getTransportController().isHostPlayingAtomic();
    });

  if (includePlayState) {
    audioProcessor.getTransportController().setPlayStateCallback(
        [safeMain](bool isPlaying) {
          auto *view = dynamic_cast<IMainView *>(safeMain.getComponent());
          if (!view)
            return;

          // P1b: los playState que provocan nuestro propio stop/start durante
          // el flush no deben reabrir la cadena.
          if (view->isFlushChainActive())
            return;
          // P1b fase 3: en el borde de arranque, con bloques sucios, el
          // transporte se retiene (stop -> flush -> start). Sin sucios esto
          // devuelve false y el Play pasa sin ciclo stop/start.
          if (isPlaying && view->flushDirtyBlocksForHostPlay())
            return;

          view->updateHostPlaybackState(isPlaying);
        });
  } else {
    audioProcessor.getTransportController().setPlayStateCallback(nullptr);
  }

  audioProcessor.getTransportController().setPositionCallback(
      [safeMain](double timeInSeconds) {
        auto *view = dynamic_cast<IMainView *>(safeMain.getComponent());
        if (!view)
          return;

        view->updatePlaybackPosition(timeInSeconds);
      });

  audioProcessor.getTransportController().setLoopCallback(
      [safeMain](const HostSyncService::LoopInfo &loop) {
        if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
          view->updateHostLoopRange(loop.loopStartSeconds, loop.loopEndSeconds,
                                    loop.isLoopEnabled, loop.hasLoopPoints);
      });

  audioProcessor.getTransportController().setTempoCallback(
      [safeMain](const HostSyncService::TempoInfo &tempo) {
        if (!tempo.hasBpm && !tempo.hasTimeSignature)
          return;

        if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
          view->updateHostTimelineState(tempo.bpm, tempo.timeSigNumerator,
                                        tempo.timeSigDenominator);
      });

  const auto hostState =
      audioProcessor.getTransportController().getCurrentState();
  if (hostState.tempo.hasBpm || hostState.tempo.hasTimeSignature)
    if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
      view->updateHostTimelineState(hostState.tempo.bpm,
                                    hostState.tempo.timeSigNumerator,
                                    hostState.tempo.timeSigDenominator);

  // D-489: sincronia inicial al abrir el editor, en los dos sentidos. Abrir con
  // el host reproduciendo dejaba el selector habilitado (viola D-288); abrir
  // con el host parado tras una notificacion perdida lo dejaba bloqueado.
  if (includePlayState)
    if (auto *view = dynamic_cast<IMainView *>(safeMain.getComponent()))
      view->updateHostPlaybackState(
          audioProcessor.getTransportController().isHostPlayingAtomic());

  syncHostLoopSnapshotFromPlayHead();
}
