// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "RenderEdge.h"

#include "../../Utils/Core/AppLogger.h"
#include "../../Utils/Core/Constants.h"

#include <algorithm>

namespace renderSafety {

void RenderEdge::beginChain(const Project &project, int blockCount)
{
  source_ = inspectSource(project);
  scheduler_.request(
      {structuralRevision(project), source_.epoch, blockCount, 0});
}

RenderEdge::BlockDecision RenderEdge::beginBlock(const renderPlan::Plan &plan,
                                                 int blockIndex,
                                                 Project &project)
{
  BlockDecision decision;
  scheduler_.beginPass(blockIndex);

  const auto gated = gateBlock(plan, blockIndex, project, source_);
  if (!gated.ok())
  {
    decision.error = gated.error();
    scheduler_.passDropped(decision.error);
    if (decision.error == RenderError::StalePlan)
      markNeighborhoodDirty(plan, blockIndex, project);
    return decision;
  }

  const auto &block = plan.blocks[static_cast<size_t>(blockIndex)];

  // Copia del tramo antes del pase, para que la publicacion sea todo o nada.
  // Cubre las fades de costura del commit (384 de fade + 128 de busqueda a
  // cada lado), las mismas que cubre el restore exacto del sintetizador.
  constexpr int kCommitReachSamples = 2 * 512;
  const auto &audio = project.getAudioData();
  staging_.capture(audio.waveform,
                   block.startFrame * HOP_SIZE - kCommitReachSamples,
                   block.endFrame * HOP_SIZE + kCommitReachSamples);

  stamp_.revision = structuralRevision(project);
  stamp_.sourceEpoch = source_.epoch;
  stamp_.startFrame = block.startFrame;
  stamp_.endFrame = block.endFrame;
  if (lastGood_.invalidateIfChanged(stamp_))
    LOG("V2: last-good [" + juce::String(block.startFrame) + "," +
        juce::String(block.endFrame) +
        ") invalidado: cambio la revision o la fuente");

  decision.run = true;
  return decision;
}

bool RenderEdge::publishBlock(Project &project, const renderPlan::Plan &plan,
                              int blockIndex)
{
  if (blockIndex < 0 || blockIndex >= static_cast<int>(plan.blocks.size()) ||
      !staging_.valid())
  {
    // Sin staging no hay nada que validar (pase sin bloque, camino F0).
    scheduler_.passPublished(blockIndex);
    return true;
  }

  const auto &block = plan.blocks[static_cast<size_t>(blockIndex)];
  auto &committed = project.getAudioData().waveform;

  // V5 (D-405): segunda puerta, la de la PUBLICACION.
  //
  // La primera (`beginBlock`) juzga el plan cuando el pase EMPIEZA; entre
  // empezar y publicar hay un render entero, y el hilo de mensajes puede haber
  // cambiado una nota, la revision F0, el numero de notas o la fuente
  // analizada. Ese audio se escribio con lo anterior: no se publica. Se
  // restaura el tramo (RAM o vertido a disco) y el bloque y su vecino quedan
  // sucios, como en un descarte normal. No se toca el presupuesto de reintentos
  // ni el orden de la cadena (D-261/D-292/D-393).
  const auto live = inspectSource(project);
  const bool sourceStill = sourceMatchesForPublish(source_, live);
  const auto regated =
      sourceStill ? gateBlock(plan, blockIndex, project, source_)
                  : Result<GatedBlock>::failure(RenderError::StalePlan);
  if (!regated.ok())
  {
    const bool restored = staging_.hasCopy();
    staging_.restore(committed);
    lastGood_.invalidate(block.startFrame, block.endFrame);
    markNeighborhoodDirty(plan, blockIndex, project);
    scheduler_.passDropped(regated.error());
    LOG("V5: bloque " + juce::String(blockIndex) + " [" +
        juce::String(block.startFrame) + "," + juce::String(block.endFrame) +
        ") cambio durante el pase (" + describe(regated.error()) + " en " +
        (sourceStill ? "notas/F0" : "fuente") + "); " +
        (restored ? "audio anterior restaurado"
                  : "sin copia: se re-renderiza"));
    return false;
  }

  const auto check = checkCommittedAudio(committed, staging_.firstSample(),
                                         staging_.lastSample(), HOP_SIZE,
                                         block.startFrame, block.endFrame);
  if (check.error != RenderError::None)
  {
    const bool restored = staging_.hasCopy();
    staging_.restore(committed);
    lastGood_.invalidate(block.startFrame, block.endFrame);
    markNeighborhoodDirty(plan, blockIndex, project);
    scheduler_.passFailed(check.error);
    LOG("V2: bloque " + juce::String(blockIndex) + " [" +
        juce::String(block.startFrame) + "," + juce::String(block.endFrame) +
        ") no publicable (" + describe(check.error) + " en " +
        juce::String(check.firstBadSample) + "); " +
        (restored ? "audio anterior restaurado" : "sin copia: se re-renderiza"));
    return false;
  }

  scheduler_.passPublished(blockIndex);
  lastGood_.publish(stamp_, committed, staging_.firstSample(),
                    staging_.lastSample());
  staging_.clear();
  return true;
}

void RenderEdge::cancelChain() { scheduler_.passCancelled(); }

void RenderEdge::endChain(bool success)
{
  staging_.clear();
  scheduler_.endChain(success);
}

void RenderEdge::markNeighborhoodDirty(const renderPlan::Plan &plan,
                                       int blockIndex, Project &project)
{
  if (blockIndex < 0 || blockIndex >= static_cast<int>(plan.blocks.size()))
    return;

  auto markBlockNotes = [&project](const renderPlan::Block &block) {
    auto &notes = project.getNotes();
    for (const auto &ref : block.notes)
    {
      if (ref.index < 0 || ref.index >= static_cast<int>(notes.size()))
        continue;
      auto &note = notes[static_cast<size_t>(ref.index)];
      // D-299: la lapida entra (es una edicion audible); un rest normal no.
      if (note.isRest() && !note.isDeleted())
        continue;
      // Sube la revision: el plan siguiente lo incluye y el cierre de un pase
      // no puede limpiarlo como si se hubiera commiteado.
      note.markDirty();
    }
  };

  const auto &block = plan.blocks[static_cast<size_t>(blockIndex)];
  markBlockNotes(block);
  // El vecino solapado por el padding D-248: sus NOTAS se re-renderizan enteras
  // (el bloque de motor de ese vecino), no todo lo que cae bajo su padding.
  for (int other = 0; other < static_cast<int>(plan.blocks.size()); ++other)
  {
    if (other == blockIndex)
      continue;
    const auto &peer = plan.blocks[static_cast<size_t>(other)];
    if (peer.startFrame < block.endFrame && block.startFrame < peer.endFrame)
      markBlockNotes(peer);
  }
}

void RenderEdge::reset()
{
  scheduler_.reset();
  source_ = SourceIdentity{};
  lastGood_.clear();
  staging_.clear();
  stamp_ = LastGoodRegistry::Stamp{};
}

} // namespace renderSafety
