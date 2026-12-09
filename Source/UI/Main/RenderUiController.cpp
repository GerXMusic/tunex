// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Render scheduling, rescue, the Play flush chain and the render status,
// extracted from MainComponent.cpp without changing any decision.

#include "RenderUiController.h"

#include "../MainComponent.h"
#include "../../Utils/Core/AppLogger.h"

void RenderUiController::resynthesizeIncremental()
{

  auto *project = owner.getProject();
  if (!project || !owner.editorController)
  {
    return;
  }

  owner.renderState.mcpRenderPending = true;
  // D-285: el vigilante cuenta desde la primera peticion viva de esta cadena.
  owner.renderState.noteRenderInFlight(owner.nowMs());
  ++owner.renderState.generation;
  // D-266: que cubre este pase. El rango se afina con las notas sucias en la
  // rama del plugin (abajo); si no hay notas, se usa el rango F0.
  owner.renderState.passRevision = owner.dirtyRevision;
  owner.renderState.passStartFrame = project->getF0DirtyRange().first;
  owner.renderState.passEndFrame = project->getF0DirtyRange().second;
  owner.pushSweepState();
  owner.pianoRoll.repaint();

  // A1 (D-410): el indicador de la barra superior lleva el color del motor que
  // este pase va a renderizar. El rango es el mismo que ya se encolo para el
  // barrido (notas sucias + rango F0); si no hay rango, se usa el del pase.
  const auto indicatorRange = project->getDirtyFrameRange();
  const int indicatorStart = indicatorRange.first >= 0
                                 ? indicatorRange.first
                                 : owner.renderState.passStartFrame;
  const int indicatorEnd = indicatorRange.second >= 0
                               ? indicatorRange.second
                               : owner.renderState.passEndFrame;
  owner.toolbar.showRenderProgress(
      TR("progress.synthesizing"),
      owner.pianoRoll.getRenderIndicatorEngine(indicatorStart, indicatorEnd));
  owner.toolbar.setProgress(-1.0f);
  owner.setToolGroupEnabled(false);
  owner.showRenderStatus(ParameterPanel::RenderStatus::Rendering);

  if (owner.isPluginMode() && owner.onRequestBackendRender)
  {
    // D-227: remember which revision this render is for. If an edit arrives
    // before it completes, finishBackendRender re-renders instead of clearing
    // the newer dirty state.
    owner.flushRenderRevision = owner.dirtyRevision;
    // D-254: instantanea de lo que este pase incluye, por revision de nota y
    // del rango F0. Es lo unico que su cierre limpiara.
    owner.flushDirtyNoteSnapshot.clear();
    const auto &notes = project->getNotes();
    int passStart = std::numeric_limits<int>::max();
    int passEnd = std::numeric_limits<int>::min();
    for (int index = 0; index < static_cast<int>(notes.size()); ++index)
    {
      const auto &note = notes[static_cast<size_t>(index)];
      if (note.isDirty())
      {
        owner.flushDirtyNoteSnapshot.emplace_back(index, note.getDirtyRevision());
        passStart = std::min(passStart, note.getStartFrame());
        passEnd = std::max(passEnd, note.getEndFrame());
      }
    }
    if (passEnd > passStart)
    {
      owner.renderState.passStartFrame = passStart;
      owner.renderState.passEndFrame = passEnd;
    }
    const auto f0Range = project->getF0DirtyRange();
    owner.flushF0SnapshotStart = f0Range.first;
    owner.flushF0SnapshotEnd = f0Range.second;
    owner.flushF0SnapshotRevision = project->getF0DirtyRevision();
    // D-292: identidad estructural. La instantanea se casa por indice; si un
    // split/merge cambia la lista antes del cierre, se descarta entera.
    owner.flushSnapshotNoteCount = static_cast<int>(notes.size());
    owner.flushSnapshotValid = true;
    owner.onRequestBackendRender(*project);
    return;
  }

  owner.flushSnapshotValid = false;

  // D-287: la revision que esta pasada en modo standalone representa, para
  // marcar el audio publicado cuando cierre bien.
  const auto thisPassRevision = owner.renderState.passRevision;

  juce::Component::SafePointer<MainComponent> safeThis(&owner);
  owner.editorController->resynthesizeIncrementalAsync(
      *project,
      [safeThis](const juce::String &message)
      {
        if (safeThis == nullptr)
          return;
        safeThis->toolbar.showProgress(message);
        // P1b fase 6: el barrido avanza con los repintados; el progreso del
        // render no toca el piano roll por su cuenta.
        safeThis->pianoRoll.repaint();
      },
      [safeThis, thisPassRevision](bool success)
      {
        if (safeThis == nullptr)
          return;

        safeThis->renderState.mcpRenderPending = false;
        safeThis->renderState.noteRenderClosed();
        safeThis->pushSweepState();

        safeThis->setToolGroupEnabled(true);
        safeThis->toolbar.hideProgress();
        safeThis->showRenderStatus(success ? ParameterPanel::RenderStatus::Done
                                           : ParameterPanel::RenderStatus::Failed);

        if (!success)
        {
          // D-285: un pase fallido no puede dejar clavada la cadena de flush
          // (el pestillo que dejaba el editor sin poder pedir otro render).
          safeThis->renderState.noteRenderClosed();
          if (safeThis->renderState.flushChainActive)
          {
            safeThis->renderState.flushChainActive = false;
            auto *chainProject = safeThis->getProject();
            const bool stillDirty =
                chainProject != nullptr &&
                (chainProject->hasDirtyNotes() ||
                 chainProject->hasF0DirtyRange());
            if (!stillDirty && safeThis->playAfterFlush)
            {
              safeThis->playAfterFlush = false;
              safeThis->play();
            }
            LOG("P1b: pase de edicion fallido; cadena liberada, queda pendiente");
          }
          return;
        }

        // P1b: the flush continues block by block. The project renders one
        // silence-bounded block per pass (D-197), so the transport waits until
        // none is left dirty.
        if (safeThis->renderState.flushChainActive)
        {
          auto *chainProject = safeThis->getProject();
          if (chainProject != nullptr &&
              (chainProject->hasDirtyNotes() || chainProject->hasF0DirtyRange()))
          {
            safeThis->resynthesizeIncremental();
            return;
          }

          safeThis->deferredRenders.clear();
          safeThis->pushSweepState();
          safeThis->renderState.flushChainActive = false;
          if (safeThis->playAfterFlush)
          {
            safeThis->playAfterFlush = false;
            safeThis->play();
          }
          // P1b fase 4: el guardado que esperaba al flush se reanuda aqui,
          // con los bloques ya limpios.
          if (safeThis->resumeSaveAfterFlush)
          {
            safeThis->resumeSaveAfterFlush = false;
            safeThis->saveProject(safeThis->saveAsAfterFlush);
          }
        }

        safeThis->pianoRoll.invalidateWaveformCache();
        safeThis->pianoRoll.repaint();
        if (safeThis->isPluginMode())
          safeThis->notifyProjectDataChanged();
        // D-287: el audio publicado ya representa la revision de este pase.
        safeThis->publishedRevision = thisPassRevision;
      },
      owner.pendingIncrementalResynth,
      owner.isPluginMode());
}

// P1b: an edit, an undo, an engine change, an MCP command or DAW automation
// only marks. The audio is not touched here; the blocks wait for Play.

void RenderUiController::markRenderDirty()
{
  auto *project = owner.getProject();
  if (project == nullptr || owner.editorController == nullptr)
    return;

  const auto range = project->getDirtyFrameRange();
  if (range.first >= 0 && range.second > range.first)
    owner.deferredRenders.markBlock(range.first, range.second);

  ++owner.dirtyRevision;
  // D-285/2: una edicion nueva es intencion nueva: reinicia el presupuesto de
  // reintento, para que el trabajo no herede un ├é┬½ya lo intente├é┬╗ viejo.
  owner.retryAttemptsForRevision = 0;
  owner.lastRetryRevision = 0;
  LOG("P1b: markRenderDirty rev=" + juce::String(owner.dirtyRevision) +
      " range=[" + juce::String(range.first) + "," +
      juce::String(range.second) + ")");

  owner.renderState.deferredRenderPending = true;
  // D-249 (politica A): toda edicion pide su render; el timer lo coalesce.
  owner.renderState.editRenderScheduled = true;
  owner.editRenderRequestedAtMs = juce::Time::getMillisecondCounterHiRes();
  owner.pushSweepState();
  owner.pianoRoll.repaint();
}

// D-249: un render al soltar la edicion, con debounce y coalescing. Se sirve
// desde el timer de la UI (nunca desde el hilo de audio). Mientras haya un
// render en vuelo o una cadena de Play activa no se lanza otro: al terminar,
// finishBackendRender re-renderiza si la revision cambio.
void RenderUiController::serviceEditRender()
{
  if (!owner.renderState.editRenderScheduled || owner.renderState.editRenderInFlight)
    return;
  if (owner.renderState.flushChainActive || owner.renderState.mcpRenderPending)
    return;

  constexpr double kDebounceMs = 120.0;
  if (juce::Time::getMillisecondCounterHiRes() - owner.editRenderRequestedAtMs <
      kDebounceMs)
    return;

  owner.renderState.editRenderScheduled = false;

  auto *project = owner.getProject();
  if (project == nullptr || owner.editorController == nullptr)
    return;
  if (!project->hasDirtyNotes() && !project->hasF0DirtyRange())
  {
    // D-285/2: la cola del barrido puede tener un bloque que ya no responde a
    // ninguna nota sucia (su nota se limpio en otro pase). Si se deja, el
    // estado se queda en Dirty para siempre y el Play intenta un flush que no
    // puede limpiar nada.
    if (owner.deferredRenders.dirtyBlockCount() > 0)
    {
      owner.deferredRenders.clear();
      owner.renderState.deferredRenderPending = false;
      owner.pushSweepState();
      owner.pianoRoll.repaint();
    }
    return;
  }

  LOG("P1b: edit render rev=" + juce::String(owner.dirtyRevision) +
      " dirtyNotes=" + juce::String(project->hasDirtyNotes() ? 1 : 0) +
      " f0Dirty=" + juce::String(project->hasF0DirtyRange() ? 1 : 0));
  owner.renderState.editRenderInFlight = true;
  owner.resynthesizeIncremental();
}

// D-285: red por si un cierre se pierde igual. Si el estado dice que hay un
// render en vuelo pero no hay ninguna peticion viva durante 3 s, se suelta la
// cadena y se re-arma un intento (uno por revision). No es un parche del
// sintoma ├óÔé¼ÔÇØese lo cierran los pestillos de owner.finishBackendRender├óÔé¼ÔÇØ, es lo que
// impide que un cierre perdido vuelva a dejar el editor sin poder renderizar.
void RenderUiController::rescueStalledRender()
{
  if (!owner.renderState.shouldRescueStall(owner.nowMs(), owner.dirtyRevision))
    return;

  const bool wasChain = owner.renderState.flushChainActive;
  owner.renderState.lastRescueRevision = owner.dirtyRevision;
  owner.renderState.editRenderInFlight = false;
  owner.renderState.flushChainActive = false;
  owner.renderState.noteRenderClosed();

  auto *project = owner.getProject();
  const bool stillDirty =
      project != nullptr &&
      (project->hasDirtyNotes() || project->hasF0DirtyRange());

  LOG("P1b: rescate del render atascado rev=" + juce::String(owner.dirtyRevision) +
      " chain=" + juce::String(wasChain ? 1 : 0) +
      " stillDirty=" + juce::String(stillDirty ? 1 : 0));

  if (stillDirty)
  {
    // Sin debounce: ya se esperaron los 3 s del vigilante.
    owner.renderState.editRenderScheduled = true;
    owner.editRenderRequestedAtMs = 0.0;
    if (wasChain)
    {
      owner.renderState.deferredRenderPending = true;
      owner.flushDirtyBlocks();
    }
    else
    {
      owner.serviceEditRender();
    }
    return;
  }

  owner.renderState.deferredRenderPending = false;
  if (wasChain && owner.playAfterFlush)
  {
    owner.playAfterFlush = false;
    if (owner.onRequestHostSeek)
      owner.onRequestHostSeek(owner.flushResumePosition);
    owner.play();
  }
  if (owner.resumeSaveAfterFlush)
  {
    owner.resumeSaveAfterFlush = false;
    owner.saveProject(owner.saveAsAfterFlush);
  }
}

// D-287: el audio publicado tiene que ser el de la ultima revision editada.
// Medido en vivo (sesion del usuario, 24-11): con el transporte sonando y
// cambios rapidos de motor de bloque, `pass_revision=44 < dirty_revision=47`,
// nada agendado ni en vuelo, las notas ya limpias y el buffer publicado aun con
// el Vocoder mientras el modelo decia Pitchcore en las 42 notas. El estado se
// daba por `Published`/`quiescent`: no habia ni un contador que dijera "el audio
// va por detras".
//
// No se persigue el agujero concreto (hay varios historicos: D-247, D-285,
// D-285/2): se pone la invariante. Si el ultimo pase bueno es anterior a la
// revision actual y no hay nada en vuelo, se vuelve a pedir el render de las
// notas editadas, UNA vez por revision (mismo criterio que el vigilante).
void RenderUiController::catchUpStaleAudio()
{
  if (owner.publishedRevision >= owner.dirtyRevision)
    return;
  if (owner.renderState.editRenderScheduled || owner.renderState.editRenderInFlight ||
      owner.renderState.mcpRenderPending || owner.renderState.flushChainActive)
    return;
  if (owner.lastCatchUpRevision == owner.dirtyRevision)
    return; // un intento por revision; un fallo persistente no gira sin fin
  if (owner.playAfterFlush || owner.resumeSaveAfterFlush)
    return; // una cadena viva lo sirve ella misma

  auto *project = owner.getProject();
  if (project == nullptr || owner.editorController == nullptr)
    return;

  owner.lastCatchUpRevision = owner.dirtyRevision;
  LOG("P1b: audio publicado en la rev " +
      juce::String(static_cast<juce::int64>(owner.publishedRevision)) +
      " y el modelo en la " + juce::String(static_cast<juce::int64>(owner.dirtyRevision)) +
      "; se vuelve a pedir el render de lo editado");

  // Se vuelve a marcar desde el modelo, no desde una cola que ya se perdio: la
  // nota es la verdad del proyecto.
  const int marked = project->markEditedNotesDirty();
  if (marked == 0 && !project->hasF0DirtyRange())
  {
    // Nada con audio propio: el modelo no puede sonar distinto de lo publicado.
    owner.publishedRevision = owner.dirtyRevision;
    return;
  }
  owner.markRenderDirty();
  // `markRenderDirty` suma una revision: el presupuesto se consume en esa.
  owner.lastCatchUpRevision = owner.dirtyRevision;
  if (owner.isPluginMode() && owner.onPitchEditFinished)
    owner.onPitchEditFinished();
}

// P1b fase 6: el barrido se alimenta de la cola, no del proyecto. Solo se
// muestra mientras hay un render en curso; con bloques sucios esperando a
// Play no se dibuja nada (el progreso vive en la barra superior).
void RenderUiController::pushSweepState()
{
  const auto state = sweep::fromQueue(owner.deferredRenders, owner.renderState.mcpRenderPending);
  owner.pianoRoll.setSweepState(state.active, state.blockStart, state.blockEnd,
                          state.remaining);
}

// P1b: Play from the UI. Renders the dirty blocks first and only then starts
// the transport; the cursor does not advance until the last block is done.
void RenderUiController::flushDirtyBlocks()
{
  // D-292: una cadena de edici├â┬│n/cambio de motor en vuelo manda. El Play no la
  // cancela ni arranca otra: suena el ├â┬║ltimo audio publicado y el cierre de esa
  // cadena pide el pase que falte. Antes, este camino (toolbar/UI) llamaba a
  // resynthesizeIncremental y el backend cancelaba el pase en curso.
  if (owner.renderState.editRenderInFlight || owner.renderState.mcpRenderPending)
  {
    LOG("D-292: flush pedido con un render en vuelo; no se reinicia la cadena");
    return;
  }
  if (!owner.renderState.deferredRenderPending || owner.renderState.flushChainActive)
    return;

  auto *project = owner.getProject();
  if (project == nullptr || owner.editorController == nullptr)
  {
    owner.renderState.deferredRenderPending = false;
    return;
  }

  owner.renderState.deferredRenderPending = false;
  owner.renderState.flushChainActive = true;
  // D-290: cadena nueva, contadores a cero.
  owner.chainPassesTotal = 0;
  owner.chainPassesRevision = 0;
  owner.chainPassesForRevision = 0;
  owner.resynthesizeIncremental();
}

// P1b fase 3: the host started playback. With dirty blocks the transport is
// held back: stop, render, restart. Without them this returns false and the
// play edge goes through untouched (no stop/start).
bool RenderUiController::flushDirtyBlocksForHostPlay()
{
  auto *project = owner.getProject();
  if (project == nullptr || owner.editorController == nullptr)
    return false;

  // D-292: Play no cancela una cadena en vuelo. Antes, pulsar Play con un render
  // de edicion/cambio de motor a medias paraba el transporte y pedia otro pase:
  // el backend cancelaba el que estaba y el trabajo se mezclaba con el plan
  // viejo. Ahora el transporte arranca con el ultimo audio publicado y el
  // render sigue en segundo plano; su cierre limpia y, si quedo trabajo, pide
  // su propia cadena.
  if (owner.renderState.editRenderInFlight || owner.renderState.mcpRenderPending)
  {
    LOG("D-292: Play con render en vuelo; suena el audio publicado y el render "
        "termina en su cadena");
    return false;
  }

  const bool hasDirtyBlocks =
      project->hasDirtyNotes() || project->hasF0DirtyRange();
  // Sin bloques en la cola ni rango F0 sucio no hay flush que hacer.
  if (owner.deferredRenders.dirtyBlockCount() == 0 && !project->hasF0DirtyRange())
    return false;
  if (!hasDirtyBlocks || owner.renderState.flushChainActive)
    return false;

  // D-285/2: un Play es intencion del usuario: se intenta el flush (stop ->
  // render -> play). Lo que NO puede pasar es que el transporte se quede
  // parado: `finishBackendRender` lo reanuda siempre, con el audio nuevo si no
  // queda trabajo y con el ultimo publicado si queda. Un fallo persistente
  // cuesta un stop/play por Play, nunca un play muerto.
  owner.retryAttemptsForRevision = 0;
  owner.lastRetryRevision = 0;

  // Peticiones ARA en cola: el host puede atenderlas tarde o ignorarlas.
  // P1b: stop -> flush -> start tambien en plugin; el silencio tapa el audio viejo.
  owner.flushResumePosition = owner.lastHostPlaybackSeconds;
  // P1b: un arrastre pendiente no debe sobrevivir al stop del flush.
  owner.pianoRoll.dropTransientNotePointers();
  if (owner.onRequestHostPlayState)
    owner.onRequestHostPlayState(false);

  owner.renderState.deferredRenderPending = true;
  owner.playAfterFlush = true;
  owner.flushDirtyBlocks();
  if (!owner.renderState.flushChainActive)
  {
    owner.playAfterFlush = false;
    if (owner.onRequestHostPlayState)
      owner.onRequestHostPlayState(true);
  }
  return true;
}

void RenderUiController::rerenderEditedNotes()
{
  auto *project = owner.getProject();
  if (!project || !owner.editorController)
    return;

  // Marks exactly what an edit of those notes would mark, so the render
  // window and the splice points are the ones the edits themselves produce.
  if (project->markEditedNotesDirty() == 0)
    return;

  owner.markRenderDirty();
  // D-247: este camino lo usan los cambios de motor del documento/bloque. En
  // modo plugin tiene que pedir el render como cualquier edicion: si solo se
  // marca sucio, la modificacion queda con render pendiente y ARA silencia la
  // region (a proposito) hasta que se recarga el documento.
  if (owner.isPluginMode() && owner.onPitchEditFinished)
    owner.onPitchEditFinished();
}

void RenderUiController::showRenderStatus(ParameterPanel::RenderStatus status)
{
  const auto engine = owner.editorController ? owner.editorController->getSynthesisEngineType()
                                       : defaultSynthesisEngineType();
  owner.parameterPanel.setRenderStatus(status, engine);
  const char *text = status == ParameterPanel::RenderStatus::Rendering ? "Rendering├â┬ó├óÔÇÜ┬¼├é┬ª"
                     : status == ParameterPanel::RenderStatus::Done    ? "Last render: "
                     : status == ParameterPanel::RenderStatus::Failed  ? "Render failed"
                                                                       : "";
  juce::String summary = text;
  if (status == ParameterPanel::RenderStatus::Done ||
      status == ParameterPanel::RenderStatus::Failed)
    summary += engine == SynthesisEngineType::Vocoder   ? "Neural"
               : engine == SynthesisEngineType::Pitchcore ? "Pitchcore"
                                                          : "Classic";
  owner.enginePanel.setRenderStatusText(summary);
}

