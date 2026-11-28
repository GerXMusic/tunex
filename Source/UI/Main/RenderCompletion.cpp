// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// The backend render's closing path, extracted from MainComponent.cpp without
// changing what a close clears, retries, publishes or resumes.

#include "RenderUiController.h"

#include "../MainComponent.h"
#include "../../Utils/Core/AppLogger.h"

void RenderUiController::finishBackendRender(bool success)
{
  // D-287: la revision que este pase representa. Se captura antes de nada:
  // el relanzamiento de abajo vuelve a llamar a resynthesizeIncremental y
  // reescribe passRevision.
  const auto committedRevision = owner.renderState.passRevision;
  owner.renderState.mcpRenderPending = false;
  // D-285: el reloj del vigilante solo corre entre peticion y cierre.
  owner.renderState.noteRenderClosed();
  owner.pushSweepState();
  owner.setToolGroupEnabled(true);
  owner.toolbar.hideProgress();
  owner.showRenderStatus(success ? ParameterPanel::RenderStatus::Done
                           : ParameterPanel::RenderStatus::Failed);

  // P1b: el flush de Play acabo; se limpian los bloques renderizados (misma
  // operacion que la ruta standalone), se baja la cadena y se arranca.
  // D-249: el render al soltar la edicion (politica A) usa el mismo cierre,
  // sin tocar el transporte. Asi el estado sucio del editor no puede quedarse
  // puesto (que es lo que deja la region muda por renderPending).
  owner.renderState.editRenderInFlight = false;

  // D-285: la instantanea se consume SIEMPRE. Antes, con `success == false`,
  // este bloque se saltaba entero y los pestillos (`flushChainActive`) se
  // quedaban clavados: despues ya no habia nadie que pudiera renderizar.
  auto *projectNow = owner.getProject();
  // D-285/2: un cierre SIN instantanea no decide nada. La cadena de
  // `EditorController` entrega `onComplete` y ademas relanza el pase con el
  // mismo callback, asi que despues de un cierre bueno puede llegar un segundo
  // cierre del relanzamiento (que no encontro nada que hacer). Ese cierre no
  // puede juzgar el trabajo pendiente: ni limpia, ni reintenta, ni deja la cola
  // clavada; solo desmonta y devuelve el transporte. Sin esto, el segundo
  // cierre veia un rango F0 sucio que no habia pedido y se quedaba con
  // `deferred_pending` para siempre (medido en vivo: phase=Dirty, nada en vuelo,
  // play que se paraba a los 100 ms).
  const bool hadSnapshot = owner.flushSnapshotValid;
  // D-292: si la lista de notas cambio (split/merge), los indices de la
  // instantanea ya no identifican las mismas notas. No se limpia nada, no se
  // da la revision por publicada y el cierre pide una cadena nueva con un plan
  // reconstruido desde la estructura actual.
  const bool structureChanged =
      hadSnapshot && projectNow != nullptr &&
      static_cast<int>(projectNow->getNotes().size()) !=
          owner.flushSnapshotNoteCount;
  if (owner.flushSnapshotValid)
  {
    // D-254: se limpia solo lo que este pase renderizo, por revision. Lo que
    // llego despues conserva su dirty (D-227 no borra la edicion nueva) y se
    // pide su propio pase aqui abajo. Un pase fallido no limpia nada.
    if (success && projectNow != nullptr && !structureChanged)
      projectNow->clearDirtyForPass(owner.flushDirtyNoteSnapshot, owner.flushF0SnapshotStart,
                                    owner.flushF0SnapshotEnd, owner.flushF0SnapshotRevision);
    if (structureChanged)
      LOG("D-292: la lista de notas cambio durante el render; se descarta la "
          "instantanea y se reconstruye el plan");
    owner.flushDirtyNoteSnapshot.clear();
    owner.flushSnapshotValid = false;
  }

  const bool stillDirty =
      hadSnapshot && projectNow != nullptr &&
      (structureChanged || projectNow->hasDirtyNotes() ||
       projectNow->hasF0DirtyRange());

  // D-287: este pase commiteo lo que su instantanea cubria; a partir de aqui el
  // audio publicado representa esa revision. Si llego mas trabajo durante el
  // pase, `dirtyRevision` ya la supera y el catch-up (o el re-render de abajo)
  // se encarga. Un cierre sin instantanea no dice nada y no toca la marca.
  if (success && hadSnapshot && !structureChanged)
    owner.publishedRevision = committedRevision;

  LOG("P1b: finishBackendRender rev=" + juce::String(owner.dirtyRevision) +
      " requestRev=" + juce::String(owner.flushRenderRevision) +
      " success=" + juce::String(success ? 1 : 0) +
      " snapshot=" + juce::String(hadSnapshot ? 1 : 0) +
      " stillDirty=" + juce::String(stillDirty ? 1 : 0));

  // Camino bueno con trabajo nuevo: el pase siguiente, sin tocar la cadena
  // (D-227/D-254).
  if (success && stillDirty)
  {
    // D-290: contabilidad por revision. Cada pase que no deja el proyecto
    // limpio suma; al pasar del tope se deja de re-lanzar (suelta la cadena y
    // el transporte vuelve a sonar con el ultimo publicado). Antes esto podia
    // re-lanzarse indefinidamente y el Play no arrancaba nunca.
    if (owner.chainPassesRevision != owner.dirtyRevision)
    {
      owner.chainPassesRevision = owner.dirtyRevision;
      owner.chainPassesForRevision = 0;
    }
    ++owner.chainPassesForRevision;
    ++owner.chainPassesTotal;
    if (owner.chainPassesForRevision > owner.kMaxChainPassesPerRevision ||
        owner.chainPassesTotal > owner.kMaxChainPassesTotal)
    {
      LOG("P1b: rev " + juce::String(owner.dirtyRevision) + " con " +
          juce::String(owner.chainPassesForRevision) + " pases (" +
          juce::String(owner.chainPassesTotal) +
          " en la cadena) sin limpiar; se suelta la cadena (D-290)");
      owner.renderState.deferredRenderPending = true;
      owner.renderState.editRenderScheduled = false;
      owner.chainPassesTotal = 0;
      // Cae al desmontaje de abajo en vez de re-lanzar.
    }
    else
    {
      if (!owner.renderState.flushChainActive)
        owner.renderState.editRenderInFlight = true;
      owner.resynthesizeIncremental();
      return;
    }
  }

  if (!stillDirty)
  {
    owner.deferredRenders.clear();
    owner.renderState.deferredRenderPending = false;
    // D-266: ya no queda nada en vuelo ni en cola; el estado derivado pasa a
    // Published aunque haya sido un render de edicion (no de Play).
  }

  // D-285: la cadena se desmonta en todo final. Si este flush paro el
  // transporte, vuelve a sonar SIEMPRE: con el audio nuevo si no queda nada
  // pendiente y con el ultimo publicado si queda. Un play que se queda parado
  // es otro mute, solo que del transporte.
  if (owner.renderState.flushChainActive)
  {
    owner.renderState.flushChainActive = false;
    // D-285/2: pase lo que pase con el trabajo pendiente, el transporte vuelve
    // a sonar (con el audio nuevo si esta listo, con el ultimo publicado si
    // no). Un play que se queda parado es otro mute, solo que del transporte;
    // el reintento sigue en segundo plano.
    if (owner.playAfterFlush)
    {
      owner.playAfterFlush = false;
      if (owner.onRequestHostSeek)
        owner.onRequestHostSeek(owner.flushResumePosition);
      owner.play();
    }
  }

  // P1b fase 4: el guardado que esperaba al flush se reanuda aqui, con los
  // bloques ya limpios.
  if (!stillDirty && owner.resumeSaveAfterFlush)
  {
    owner.resumeSaveAfterFlush = false;
    owner.saveProject(owner.saveAsAfterFlush);
  }

  // Fallo con trabajo pendiente: se re-arma un intento, con presupuesto de uno
  // por revision (D-285). Agotado el presupuesto, el trabajo queda pendiente
  // hasta la siguiente edicion o Play, se dice en el LOG y **el transporte no se
  // bloquea**: `flushDirtyBlocksForHostPlay` ya no para un Play cuyo trabajo
  // agoto el presupuesto (D-285/2), asi que el Play suena con el ultimo audio
  // publicado en vez de morir a los milisegundos.
  if (stillDirty)
  {
    // D-285/2: el presupuesto no puede ser un callejon sin salida. Se agenda
    // con una espera (un fallo transitorio se resuelve; una cancelacion del
    // vocoder deja paso al pase siguiente). Con tope, para no girar sin fin.
    if (owner.lastRetryRevision == owner.dirtyRevision &&
        owner.retryAttemptsForRevision >= owner.kMaxRetryAttempts)
    {
      LOG("P1b: cierre fallido sin mas reintentos (rev " +
          juce::String(owner.dirtyRevision) + "); queda pendiente hasta la proxima "
          "edicion o Play");
      owner.renderState.deferredRenderPending = true;
      return;
    }
    if (owner.lastRetryRevision != owner.dirtyRevision)
    {
      owner.lastRetryRevision = owner.dirtyRevision;
      owner.retryAttemptsForRevision = 0;
    }
    ++owner.retryAttemptsForRevision;
    owner.renderState.deferredRenderPending = true;
    owner.renderState.editRenderScheduled = true;
    owner.editRenderRequestedAtMs =
        juce::Time::getMillisecondCounterHiRes() + owner.kRetryBackoffMs;
    return;
  }

  if (!success)
    return;

  owner.pianoRoll.invalidateWaveformCache();
  owner.pianoRoll.repaint();
}
