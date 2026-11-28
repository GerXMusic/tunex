// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-395): la red del borde nuevo.
//
// V1 fijo lo que habia; estos tests fijan lo que V2 pone encima y que el audio
// NO cambia:
//   1. Scheduler: una cola, coalescing, latest-plan-wins, presupuesto de
//      reintento, descarte viejo y cancelacion.
//   2. Puerta del bloque: fresco, viejo por revision, viejo por geometria,
//      rango invalido, fuente no lista, vecino solapado por el padding D-248.
//   3. Staging y validacion: la publicacion es todo o nada y el tramo vuelve
//      bit a bit.
//   4. Last-good por bloque: vale solo si no cambiaron revision ni fuente, y al
//      invalidarse se borra (el bloque se re-renderiza entero).
//   5. Cadena con borde vs cadena sin borde: mismos bits.
//   6. Edicion a mitad de cadena: el bloque viejo se descarta, el vecino se
//      re-renderiza y la edicion nueva no se pierde.

#include "../Source/Audio/Render/RenderEdge.h"
#include "../Source/Audio/Render/RenderSafety.h"
#include "../Source/Audio/Render/RenderScheduler.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/RenderPlan.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace {

using synthetic::kHop;
using synthetic::Score;

constexpr auto kPsola = SynthesisEngineType::Psola;

Project baseProject(const Score &score, const char *label) {
  Project project = synthetic::makeProject(score);
  synthetic::markWholeRangeDirty(project);
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, label));
  return project;
}

void setPitch(Project &project, size_t index, float offset) {
  auto &note = project.getNotes()[index];
  note.setPitchOffset(offset);
  note.markDirty();
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  project.setF0DirtyRange(
      std::max(0, note.getStartFrame() - 4),
      std::min(static_cast<int>(project.getAudioData().melSpectrogram.size()),
               note.getEndFrame() + 4));
}

// La cadena del producto, pero pasando por el borde: es lo mismo que hace
// EditorController::runIncrementalPass, sin sus callbacks.
bool renderEdgeChain(Project &project, SynthesisEngineType engine,
                     renderSafety::RenderEdge &edge, int &passes) {
  const auto plan = renderPlan::build(project, engine);
  if (plan.empty())
    return true;
  edge.beginChain(project, static_cast<int>(plan.blocks.size()));
  passes = 0;
  if (plan.blocks.empty()) {
    if (!synthetic::renderAndWait(project, engine, nullptr, "edge/f0"))
      return false;
    edge.endChain(true);
    ++passes;
    return true;
  }
  for (int i = 0; i < static_cast<int>(plan.blocks.size()); ++i) {
    const auto decision = edge.beginBlock(plan, i, project);
    if (!decision.run) {
      std::printf("edge: bloque %d descartado (%s)\n", i,
                  renderSafety::describe(decision.error));
      edge.endChain(false);
      return false;
    }
    if (!synthetic::renderAndWait(project, engine, &plan.blocks[i], "edge/block")) {
      edge.endChain(false);
      return false;
    }
    if (!edge.publishBlock(project, plan, i)) {
      std::printf("edge: bloque %d no publicable\n", i);
      edge.endChain(false);
      return false;
    }
    ++passes;
  }
  edge.endChain(true);
  return true;
}

// ---------------------------------------------------------------- scheduler

void schedulerAdmission() {
  renderScheduler::Scheduler scheduler;
  using renderScheduler::Scheduler;

  CHECK(scheduler.state() == renderScheduler::State::Idle);
  CHECK(scheduler.request({10, 111, 2, 0}) == Scheduler::Admission::Run);
  CHECK(scheduler.state() == renderScheduler::State::Queued);
  CHECK(scheduler.beginPass(0));
  CHECK(scheduler.state() == renderScheduler::State::Running);

  // Misma revision y misma fuente: no se duplica el trabajo.
  CHECK(scheduler.request({10, 111, 2, 0}) == Scheduler::Admission::Coalesce);
  CHECK(scheduler.coalesced() == 1);

  // Revision nueva: reemplaza al job en espera (latest-plan-wins).
  CHECK(scheduler.request({11, 111, 2, 0}) == Scheduler::Admission::Supersede);
  CHECK(scheduler.hasQueuedJob());
  // Un plan mas viejo que llegue tarde no pisa al nuevo.
  CHECK(scheduler.request({9, 111, 2, 0}) == Scheduler::Admission::Coalesce);
  CHECK(scheduler.hasQueuedJob());

  scheduler.passPublished(0);
  scheduler.endChain(true);
  CHECK(scheduler.state() == renderScheduler::State::Published);
  CHECK(scheduler.publishedBlocks() == 1);

  scheduler.request({11, 111, 2, 0});
  CHECK(scheduler.state() == renderScheduler::State::Queued);
  CHECK(scheduler.blockIndex() == -1);
  std::printf("scheduler: admision/coalescing/latest-plan-wins OK\n");
}

void schedulerRetryDropAndCancel() {
  renderScheduler::Scheduler scheduler;
  scheduler.request({20, 222, 3, 0});
  CHECK(scheduler.beginPass(1));

  // Un bloque viejo se descarta: no se publica y pide plan nuevo.
  scheduler.passDropped(renderSafety::RenderError::StalePlan);
  CHECK(scheduler.droppedBlocks() == 1);
  CHECK(scheduler.needsNewPlan());
  CHECK(!scheduler.retryAllowed());
  scheduler.endChain(true);
  CHECK(scheduler.state() == renderScheduler::State::Queued);
  CHECK(scheduler.lastError() == renderSafety::RenderError::StalePlan);

  // Un fallo del DSP se reintenta con presupuesto.
  scheduler.request({21, 222, 3, 0});
  CHECK(scheduler.beginPass(0));
  for (int attempt = 1; attempt <= renderScheduler::Scheduler::kRetryBudget;
       ++attempt) {
    scheduler.passFailed(renderSafety::RenderError::DspFailure);
    CHECK(scheduler.state() == renderScheduler::State::Running);
    CHECK(scheduler.retriesUsed() == attempt);
  }
  scheduler.passFailed(renderSafety::RenderError::DspFailure);
  CHECK(scheduler.state() == renderScheduler::State::Failed);
  CHECK(scheduler.retriesUsed() == renderScheduler::Scheduler::kRetryBudget);

  // Cancelacion: no es fallo y no publica.
  scheduler.request({22, 222, 3, 0});
  CHECK(scheduler.beginPass(0));
  scheduler.passCancelled();
  CHECK(scheduler.state() == renderScheduler::State::Cancelled);
  CHECK(scheduler.lastError() == renderSafety::RenderError::Cancelled);
  std::printf("scheduler: descarte, reintento con tope y cancelacion OK\n");
}

// -------------------------------------------------------------------- puerta

void gateFreshBlockAndNeighbours() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "gate/base");
  setPitch(project, 0, 1.0f);
  setPitch(project, 1, 1.0f);

  const auto plan = renderPlan::build(project, kPsola, 3);
  CHECK(plan.blocks.size() >= 2);
  const auto source = renderSafety::inspectSource(project);
  CHECK(source.ready);

  const auto first = renderSafety::gateBlock(plan, 0, project, source);
  CHECK(first.ok());
  CHECK(first.value().block.endFrame == plan.blocks[0].endFrame);
  CHECK(first.value().nextBlock == 1); // solape de padding D-248
  const auto second = renderSafety::gateBlock(plan, 1, project, source);
  CHECK(second.ok());
  CHECK(second.value().previousBlock == 0);

  std::printf("puerta: bloques frescos [%d,%d) [%d,%d), vecinos %d/%d\n",
              plan.blocks[0].startFrame, plan.blocks[0].endFrame,
              plan.blocks[1].startFrame, plan.blocks[1].endFrame,
              first.value().nextBlock, second.value().previousBlock);
}

void gateStaleByRevisionAndGeometry() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "gate-stale/base");
  setPitch(project, 0, 1.0f);

  const auto plan = renderPlan::build(project, kPsola, 4);
  const auto source = renderSafety::inspectSource(project);
  CHECK(renderSafety::gateBlock(plan, 0, project, source).ok());

  // Segunda edicion sobre la misma nota: la revision sube.
  setPitch(project, 0, 1.5f);
  const auto stale = renderSafety::gateBlock(plan, 0, project, source);
  CHECK(!stale.ok());
  CHECK(stale.error() == renderSafety::RenderError::StalePlan);

  // Geometria movida sin tocar la revision: tambien es un plan viejo.
  Project moved = baseProject(score, "gate-geom/base");
  setPitch(moved, 0, 1.0f);
  const auto movedPlan = renderPlan::build(moved, kPsola, 5);
  auto &note = moved.getNotes()[0];
  note.setStartFrame(note.getStartFrame() + 2);
  const auto geom = renderSafety::gateBlock(movedPlan, 0, moved,
                                            renderSafety::inspectSource(moved));
  CHECK(!geom.ok());
  CHECK(geom.error() == renderSafety::RenderError::StalePlan);
  std::printf("puerta: revision y geometria viejas -> StalePlan\n");
}

void gateInvalidRangeAndSource() {
  renderPlan::Plan empty;
  Project project = baseProject(Score::threeNotes(), "gate-empty/base");
  const auto source = renderSafety::inspectSource(project);
  const auto outOfRange = renderSafety::gateBlock(empty, 0, project, source);
  CHECK(!outOfRange.ok());
  CHECK(outOfRange.error() == renderSafety::RenderError::InvalidRange);

  setPitch(project, 0, 1.0f);
  const auto plan = renderPlan::build(project, kPsola, 6);
  CHECK(!plan.blocks.empty());
  renderSafety::SourceIdentity notReady;
  const auto noSource = renderSafety::gateBlock(plan, 0, project, notReady);
  CHECK(!noSource.ok());
  CHECK(noSource.error() == renderSafety::RenderError::SourceNotReady);
  std::printf("puerta: rango invalido y fuente no lista -> errores tipados\n");
}

// -------------------------------------------------- staging y publicacion

void stagingRoundTripIsBitExact() {
  juce::AudioBuffer<float> buffer(2, 2048);
  for (int channel = 0; channel < 2; ++channel)
    for (int sample = 0; sample < 2048; ++sample)
      buffer.setSample(channel, sample,
                       std::sin(0.01f * static_cast<float>(sample + channel)));

  const juce::AudioBuffer<float> before = buffer;
  renderSafety::BlockStaging staging;
  staging.capture(buffer, 100, 900);
  CHECK(staging.valid());
  CHECK(staging.numSamples() == 800);

  for (int channel = 0; channel < 2; ++channel)
    for (int sample = 0; sample < 2048; ++sample)
      buffer.setSample(channel, sample, 0.25f);

  staging.restore(buffer);
  // Fuera del tramo capturado el buffer no se toca; dentro vuelve exacto, bit a
  // bit (restaurar es copiar, no mezclar).
  float worst = 0.0f;
  for (int channel = 0; channel < 2; ++channel)
    for (int sample = staging.firstSample(); sample < staging.lastSample();
         ++sample)
      worst = std::max(worst, std::abs(buffer.getSample(channel, sample) -
                                       before.getSample(channel, sample)));
  std::printf("staging: vuelta atras max|diff| dentro del tramo %.3e\n", worst);
  CHECK(worst == 0.0f);
  CHECK(buffer.getSample(0, 50) == 0.25f);   // antes del tramo, intacto
  CHECK(buffer.getSample(0, 1900) == 0.25f); // despues del tramo, intacto
}

void validationCatchesBadAudio() {
  const int total = 2048;
  juce::AudioBuffer<float> buffer(2, total);
  buffer.clear();
  const int hop = kHop;
  // 4 tramas de bloque: [0, 4) * 512 = 2048 muestras.
  auto clean = renderSafety::checkCommittedAudio(buffer, 0, total, hop, 0, 4);
  CHECK(clean.error == renderSafety::RenderError::None);
  CHECK(clean.samples == total);

  juce::AudioBuffer<float> nanBuffer(2, total);
  nanBuffer.clear();
  nanBuffer.setSample(0, 500, std::numeric_limits<float>::quiet_NaN());
  const auto nanCheck =
      renderSafety::checkCommittedAudio(nanBuffer, 0, total, hop, 0, 4);
  CHECK(nanCheck.error == renderSafety::RenderError::DspFailure);
  CHECK(nanCheck.firstBadSample == 500);

  juce::AudioBuffer<float> shortBuffer(2, total);
  shortBuffer.clear();
  // El bloque declara 4 tramas (2048 muestras) pero solo se valida la mitad y
  // el buffer sigue: la longitud no cuadra.
  const auto shortCheck =
      renderSafety::checkCommittedAudio(shortBuffer, 0, total / 2, hop, 0, 4);
  CHECK(shortCheck.error == renderSafety::RenderError::InvalidRange);

  // La continuidad se mide en las costuras (una muestra a cada lado). Un salto
  // de escala completa justo en el borde del bloque es una discontinuidad, no
  // material; dentro del bloque no se juzga (el DSP tiene sus propias fades).
  juce::AudioBuffer<float> clickBuffer(2, total);
  clickBuffer.clear();
  clickBuffer.setSample(0, 511, -0.9f);
  clickBuffer.setSample(0, 512, 0.9f);
  const auto clickCheck =
      renderSafety::checkCommittedAudio(clickBuffer, 512, total, hop, 1, 4);
  CHECK(clickCheck.error == renderSafety::RenderError::DspFailure);
  CHECK(clickCheck.leftSeamStep > renderSafety::kMaxSeamStep);
  std::printf("validacion: NaN, longitud y costura de escala completa -> error\n");
}

void lastGoodInvalidatesOnStampChange() {
  juce::AudioBuffer<float> buffer(1, 4096);
  buffer.clear();
  for (int i = 0; i < 4096; ++i)
    buffer.setSample(0, i, 0.1f * static_cast<float>(i % 37));

  renderSafety::LastGoodRegistry registry;
  renderSafety::LastGoodRegistry::Stamp stamp;
  stamp.revision = 7;
  stamp.sourceEpoch = 99;
  stamp.startFrame = 10;
  stamp.endFrame = 20;
  registry.publish(stamp, buffer, 100, 900);
  CHECK(registry.size() == 1);
  CHECK(registry.isValid(stamp));
  CHECK(registry.samples(10, 20) != nullptr);
  CHECK(!registry.invalidateIfChanged(stamp)); // no cambio nada

  auto newer = stamp;
  newer.revision = 8;
  CHECK(!registry.isValid(newer));
  CHECK(registry.invalidateIfChanged(newer));
  CHECK(registry.size() == 0);
  CHECK(registry.samples(10, 20) == nullptr);

  registry.publish(stamp, buffer, 100, 900);
  auto otherSource = stamp;
  otherSource.sourceEpoch = 100;
  CHECK(!registry.isValid(otherSource));
  CHECK(registry.invalidateIfChanged(otherSource));
  CHECK(registry.size() == 0);

  // Geometria distinta: no hay entrada (bloque nuevo, no last-good prestado).
  registry.publish(stamp, buffer, 100, 900);
  auto movedBlock = stamp;
  movedBlock.startFrame = 11;
  CHECK(!registry.isValid(movedBlock));
  std::printf("last-good: revision, fuente y geometria invalidan y borran\n");
}

// ------------------------------------------------------ cadena con el borde

void edgeChainIsBitExactAgainstPlainChain() {
  const Score score = Score::threeNotes();
  Project plain = baseProject(score, "edge-eq/plain");
  Project withEdge = baseProject(score, "edge-eq/edge");
  setPitch(plain, 0, 1.0f);
  setPitch(plain, 1, -0.5f);
  setPitch(withEdge, 0, 1.0f);
  setPitch(withEdge, 1, -0.5f);

  const int plainPasses =
      synthetic::renderPlanChain(plain, kPsola, "edge-eq/plain-chain");
  CHECK(plainPasses > 0);

  renderSafety::RenderEdge edge;
  int edgePasses = 0;
  CHECK(renderEdgeChain(withEdge, kPsola, edge, edgePasses));
  CHECK(edgePasses == plainPasses);

  const auto &a = plain.getAudioData().waveform;
  const auto &b = withEdge.getAudioData().waveform;
  const int frames = static_cast<int>(plain.getAudioData().melSpectrogram.size());
  const std::uint64_t hashA = synthetic::hashFrames(a, 0, frames);
  const std::uint64_t hashB = synthetic::hashFrames(b, 0, frames);
  const float diff = synthetic::maxAbsDiff(a, b, 0, frames);
  std::printf("cadena con borde: pases=%d hash=%016llx vs %016llx max|diff| "
              "%.3e\n",
              edgePasses, static_cast<unsigned long long>(hashB),
              static_cast<unsigned long long>(hashA), static_cast<double>(diff));
  CHECK(hashA == hashB);
  CHECK(diff == 0.0f);
  CHECK(edge.scheduler().state() == renderScheduler::State::Published);
  CHECK(edge.scheduler().publishedBlocks() == edgePasses);
  CHECK(edge.lastGood().size() == edgePasses);
  CHECK(edge.scheduler().droppedBlocks() == 0);
}

void edgeDropsStaleBlockAndRerendersItWhole() {
  const Score score = Score::threeNotes();
  // Referencia ideal: las dos ediciones finales antes de renderizar, una sola
  // cadena. No se exige bit a bit contra ella: el pase de bloque y el render
  // completo de PSOLA difieren ~5e-3 en las fades de costura (medido en V1), y
  // esa diferencia es del motor, no del borde. Se imprime como referencia.
  Project ideal = baseProject(score, "stale/ideal");
  setPitch(ideal, 0, 1.0f);
  setPitch(ideal, 1, 1.0f);
  CHECK(synthetic::renderPlanChain(ideal, kPsola, "stale/ideal-chain") > 0);

  // Referencia del borde: la MISMA recuperacion hecha a mano, sin RenderEdge.
  Project manual = baseProject(score, "stale/manual");
  setPitch(manual, 0, 1.0f);
  setPitch(manual, 1, 0.5f);
  {
    const auto manualPlan = renderPlan::build(manual, kPsola, 8);
    CHECK(manualPlan.blocks.size() >= 2);
    CHECK(synthetic::renderAndWait(manual, kPsola, &manualPlan.blocks[0],
                                   "stale/manual-b0"));
    setPitch(manual, 1, 1.0f);
    manual.getNotes()[0].markDirty(); // el vecino solapado se re-renderiza
    CHECK(synthetic::renderPlanChain(manual, kPsola, "stale/manual-chain") > 0);
  }

  // Victima: la segunda edicion de la nota B llega con la cadena en marcha.
  Project project = baseProject(score, "stale/live");
  setPitch(project, 0, 1.0f);
  setPitch(project, 1, 0.5f);
  const auto plan = renderPlan::build(project, kPsola, 8);
  CHECK(plan.blocks.size() >= 2);
  renderSafety::RenderEdge edge;
  edge.beginChain(project, static_cast<int>(plan.blocks.size()));

  // Primer bloque: pasa la puerta y publica.
  const auto first = edge.beginBlock(plan, 0, project);
  CHECK(first.run);
  CHECK(synthetic::renderAndWait(project, kPsola, &plan.blocks[0], "stale/b0"));
  CHECK(edge.publishBlock(project, plan, 0));

  // Edicion nueva sobre la nota del segundo bloque, con el plan ya construido.
  setPitch(project, 1, 1.0f);
  const auto stale = edge.beginBlock(plan, 1, project);
  CHECK(!stale.run);
  CHECK(stale.error == renderSafety::RenderError::StalePlan);
  CHECK(edge.scheduler().needsNewPlan());
  CHECK(edge.scheduler().droppedBlocks() == 1);

  // El bloque descartado y su vecino solapado se re-renderizan enteros: las dos
  // notas quedan sucias y el audio de la segunda NO se toco (nunca se rindero).
  const auto &notes = project.getNotes();
  CHECK(notes[0].isDirty());
  CHECK(notes[1].isDirty());
  std::printf("stale: nota A sucia=%d (vecino solapado), nota B sucia=%d\n",
              notes[0].isDirty() ? 1 : 0, notes[1].isDirty() ? 1 : 0);

  // Cadena nueva con plan nuevo: las dos notas y las dos ediciones.
  renderSafety::RenderEdge retry;
  int retryPasses = 0;
  CHECK(renderEdgeChain(project, kPsola, retry, retryPasses));
  CHECK(retryPasses >= 2);
  CHECK(!notes[0].isDirty());
  CHECK(!notes[1].isDirty());
  CHECK(retry.scheduler().droppedBlocks() == 0);

  const int frames = static_cast<int>(project.getAudioData().melSpectrogram.size());
  const std::uint64_t manualHash = synthetic::hashFrames(
      manual.getAudioData().waveform, 0, frames);
  const std::uint64_t liveHash =
      synthetic::hashFrames(project.getAudioData().waveform, 0, frames);
  const float diffManual = synthetic::maxAbsDiff(
      manual.getAudioData().waveform, project.getAudioData().waveform, 0, frames);
  const float diffIdeal = synthetic::maxAbsDiff(
      ideal.getAudioData().waveform, project.getAudioData().waveform, 0, frames);
  std::printf("stale: recuperacion hash=%016llx manual=%016llx max|diff| %.3e "
              "(vs cadena ideal %.3e)\n",
              static_cast<unsigned long long>(liveHash),
              static_cast<unsigned long long>(manualHash),
              static_cast<double>(diffManual), static_cast<double>(diffIdeal));
  CHECK(liveHash == manualHash);
  CHECK(diffManual == 0.0f);
}

void edgeCancellationKeepsAudio() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "cancel/live");
  setPitch(project, 0, 1.0f);
  const juce::AudioBuffer<float> before = project.getAudioData().waveform;
  const auto plan = renderPlan::build(project, kPsola, 9);

  renderSafety::RenderEdge edge;
  edge.beginChain(project, static_cast<int>(plan.blocks.size()));
  const auto decision = edge.beginBlock(plan, 0, project);
  CHECK(decision.run);
  edge.cancelChain();
  edge.endChain(false);
  CHECK(edge.scheduler().state() == renderScheduler::State::Cancelled);

  const float diff = synthetic::maxAbsDiff(
      project.getAudioData().waveform, before, 0,
      static_cast<int>(project.getAudioData().melSpectrogram.size()));
  CHECK(diff == 0.0f);
  CHECK(edge.lastGood().size() == 0);
  std::printf("cancelacion: audio intacto (max|diff| %.3e), nada publicado\n",
              static_cast<double>(diff));
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI juceInit;
  schedulerAdmission();
  schedulerRetryDropAndCancel();
  gateFreshBlockAndNeighbours();
  gateStaleByRevisionAndGeometry();
  gateInvalidRangeAndSource();
  stagingRoundTripIsBitExact();
  validationCatchesBadAudio();
  lastGoodInvalidatesOnStampChange();
  edgeChainIsBitExactAgainstPlainChain();
  edgeDropsStaleBlockAndRerendersItWhole();
  edgeCancellationKeepsAudio();
  std::printf("RenderSchedulerTests: borde V2 (scheduler, puerta, staging, "
              "last-good) OK\n");
  return 0;
}
