// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): entrega y cambio del Project de un EditorController.
//
// Estas dos operaciones invalidan la cadena de render en vuelo (suben la
// epoca) y esperan al apply del sintetizador ANTES de soltar el Project. Antes
// vivian en EditorController.cpp; se extraen aqui para que ese fichero no
// crezca (ratchet de tools/check-modularity.py) y porque son una sola
// responsabilidad: la vida del Project frente a los renders.

#include "EditorController.h"

#include <memory>

void EditorController::invalidatePendingRenders()
{
  bumpRenderChainEpoch();
  if (incrementalSynth)
    incrementalSynth->cancelAndDrain();
}

void EditorController::setProject(std::unique_ptr<Project> newProject)
{
  // Cambiar el Project invalida la cadena en vuelo y espera al apply antes de
  // liberar el viejo. Sin esto un render podia terminar contra un Project ya
  // destruido (era hipotesis de auditoria; el pase asincrono lo confirmaba).
  invalidatePendingRenders();
  project = std::move(newProject);
}

std::unique_ptr<Project> EditorController::takeProject()
{
  invalidatePendingRenders();
  return std::move(project);
}
