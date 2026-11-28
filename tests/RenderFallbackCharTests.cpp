// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (D-393): caracterización del borde del render tal como está hoy.
//
// Estos tests describen la red que hay ANTES de V2, no la que V2 quiere. Su
// trabajo es que el cambio de V2 se vea: si uno falla después, es porque la
// política nueva cambió el borde, y hay que reescribir la expectativa a
// propósito (como en V3 con los cuatro tests de D-292/4), no borrarlo.
//
// Lo que se fija aquí:
//   1. Override: el rango viejo cubre una nota sucia -> se usa; no cubre
//      ninguna -> se descarta y cuenta como fallback (D-291).
//   2. El bloque del plan manda sobre el override (D-292).
//   3. Rango sucio: el plan separa bloques por silencio D-129; un pase sin
//      plan cubre la unión en una sola pasada.
//   4. Fuente no lista: sin mel, o sin onda y sin original, el pase falla y no
//      toca el audio. Sin trabajo, el pase termina bien (D-285).
//   5. Costura con bloque retenido: renderizar un bloque no toca el otro.
//   6. Bloque descartado: hoy no hay commit gate; el pase limpia por revisión
//      y una nota re-editada sigue sucia (D-251/D-289).
//   7. Last-good / geometría: un pase fallido no borra el audio anterior y una
//      frontera movida no invalida nada hasta que hay un pase.

#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/RenderPlan.h"
#include "../Source/Undo/TimingAction.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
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

// El rango override, por el camino que usaba D-197 (sin plan).
bool renderWithOverride(Project &project, int startFrame, int endFrame,
                        const char *label) {
  IncrementalSynthesizer synthesizer;
  synthesizer.setProject(&project);
  synthesizer.setSynthesisEngine(kPsola);
  synthesizer.setRenderRangeOverride(startFrame, endFrame);
  std::atomic<bool> finished{false};
  std::atomic<bool> success{false};
  synthesizer.synthesizeRegion(nullptr, [&](bool ok) {
    success.store(ok);
    finished.store(true);
  });
  const double deadline = juce::Time::getMillisecondCounterHiRes() + 60000.0;
  while (!finished.load() &&
         juce::Time::getMillisecondCounterHiRes() < deadline)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
  if (!finished.load()) {
    std::printf("%s: el render no terminó\n", label);
    return false;
  }
  return success.load();
}

// Un pase con las dos rutas armadas a la vez: bloque del plan y override.
bool renderWithBlockAndOverride(Project &project,
                                const renderPlan::Block &block, int startFrame,
                                int endFrame, const char *label) {
  IncrementalSynthesizer synthesizer;
  synthesizer.setProject(&project);
  synthesizer.setSynthesisEngine(kPsola);
  synthesizer.setRenderPlanBlock(block);
  synthesizer.setRenderRangeOverride(startFrame, endFrame);
  std::atomic<bool> finished{false};
  std::atomic<bool> success{false};
  synthesizer.synthesizeRegion(nullptr, [&](bool ok) {
    success.store(ok);
    finished.store(true);
  });
  const double deadline = juce::Time::getMillisecondCounterHiRes() + 60000.0;
  while (!finished.load() &&
         juce::Time::getMillisecondCounterHiRes() < deadline)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
  if (!finished.load()) {
    std::printf("%s: el render no terminó\n", label);
    return false;
  }
  return success.load();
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

// 1a. El override que cubre la nota sucia se aplica y la limpia.
void overrideCoveringDirtyNote() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "override/base");
  setPitch(project, 0, 1.0f);

  IncrementalSynthesizer::resetFallbackCommitCount();
  CHECK(renderWithOverride(project, 40, 140, "override/covering"));
  CHECK(IncrementalSynthesizer::getFallbackCommitCount() == 0);
  CHECK(!project.getNotes()[0].isDirty());

  // El audio del tramo es el mismo que el de una cadena de bloques que hace la
  // misma edición: el override no es una ruta distinta de audio.
  Project planCopy = baseProject(score, "override/base-plan");
  setPitch(planCopy, 0, 1.0f);
  CHECK(synthetic::renderPlanChain(planCopy, kPsola, "override/plan") > 0);
  const float diff = synthetic::maxAbsDiff(
      project.getAudioData().waveform, planCopy.getAudioData().waveform, 40,
      140);
  std::printf("override cubre la nota: max|diff| vs cadena de bloques %.3e; "
              "fallback=%d\n",
              diff, IncrementalSynthesizer::getFallbackCommitCount());
  CHECK(IncrementalSynthesizer::getFallbackCommitCount() == 0);
  CHECK(diff <= 1.0e-6f);
}

// 1b. Un override que ya no cubre ninguna nota sucia se descarta (D-291): el
// pase cubre lo que de verdad está sucio y no queda audio viejo.
void overrideObsoleteIsDiscarded() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "obsolete/base");
  const auto beforeA = synthetic::hashFrames(project.getAudioData().waveform,
                                            40, 140);
  setPitch(project, 0, 1.0f);
  setPitch(project, 1, 1.0f);

  IncrementalSynthesizer::resetFallbackCommitCount();
  // Rango de un gesto anterior en la cola, donde no hay ninguna nota sucia.
  CHECK(renderWithOverride(project, 380, 410, "obsolete/pass"));
  std::printf("override obsoleto: fallback=%d, notas sucias restantes=%d\n",
              IncrementalSynthesizer::getFallbackCommitCount(),
              project.hasDirtyNotes() ? 1 : 0);
  CHECK(IncrementalSynthesizer::getFallbackCommitCount() >= 1);
  CHECK(!project.getNotes()[0].isDirty());
  CHECK(!project.getNotes()[1].isDirty());
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 40, 140) !=
        beforeA);
}

// 2. Con plan y override a la vez, manda el bloque del plan (D-292). El
// override no se mira: ni se usa para commitear ni cuenta como fallback, y no
// limpia la nota que apunta. Ojo: el bloque del plan viene con el padding D-248
// y su rango puede pisar el principio del bloque siguiente; eso es el solape de
// costura que V2 tiene que gobernar, y aquí se deja medido.
void planBlockBeatsOverride() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "plan-wins/base");
  const auto beforeA = synthetic::hashFrames(project.getAudioData().waveform,
                                            40, 140);
  const juce::AudioBuffer<float> beforeAudio =
      project.getAudioData().waveform;
  setPitch(project, 0, 1.0f);
  setPitch(project, 1, 1.0f);

  const auto plan = renderPlan::build(project, kPsola, 7);
  CHECK(plan.blocks.size() >= 2);
  const auto &blockA = plan.blocks.front();
  const auto &blockB = plan.blocks[1];
  CHECK(blockA.startFrame <= 40 && blockA.endFrame >= 140);
  std::printf("plan manda: bloque A [%d,%d), bloque B [%d,%d): solape=%d\n",
              blockA.startFrame, blockA.endFrame, blockB.startFrame,
              blockB.endFrame,
              blockA.endFrame > blockB.startFrame ? 1 : 0);
  CHECK(blockA.endFrame > blockB.startFrame); // padding D-248: solape real

  IncrementalSynthesizer::resetFallbackCommitCount();
  CHECK(renderWithBlockAndOverride(project, blockA, 148, 248,
                                   "plan-wins/pass"));
  std::printf("plan manda: nota A limpia=%d, nota B sigue sucia=%d, "
              "fallback=%d\n",
              project.getNotes()[0].isDirty() ? 0 : 1,
              project.getNotes()[1].isDirty() ? 1 : 0,
              IncrementalSynthesizer::getFallbackCommitCount());
  CHECK(IncrementalSynthesizer::getFallbackCommitCount() == 0);
  CHECK(!project.getNotes()[0].isDirty());
  CHECK(project.getNotes()[1].isDirty());
  // El override apuntaba a B y no se usó: A cambió y la ventana del pase, que
  // commitea el bloque de motor completo (D-239), también reescribió B. B sigue
  // sucia porque el plan no la contiene: ese trabajo se hará otra vez. Ese es
  // el doble render que V2 tiene que evitar con el commit gate.
  const float diffB = synthetic::maxAbsDiff(
      project.getAudioData().waveform, beforeAudio, 148, 248);
  std::printf("plan manda: B reescrita por la ventana (max|diff| %.3e) y aún "
              "sucia\n",
              diffB);
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 40, 140) !=
        beforeA);
  CHECK(diffB > 0.0f);
}

// 3. El plan agrupa por silencio D-129; editar A y C da dos bloques, y un pase
// sin plan cubre la unión entera de una vez.
void dirtyRangeAndPlanBlocks() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "range/base");
  const auto beforeB = synthetic::hashFrames(project.getAudioData().waveform,
                                            148, 248);
  setPitch(project, 0, 1.0f);
  setPitch(project, 2, 1.0f);

  const auto [dirtyStart, dirtyEnd] = project.getDirtyFrameRange();
  std::printf("rango sucio: [%d,%d)\n", dirtyStart, dirtyEnd);
  CHECK(dirtyStart <= 40);
  CHECK(dirtyEnd >= 356);

  const auto plan = renderPlan::build(project, kPsola, 3);
  std::printf("plan: %d bloques\n", static_cast<int>(plan.blocks.size()));
  CHECK(plan.blocks.size() == 2);
  CHECK(plan.blocks[0].startFrame < 148);
  CHECK(plan.blocks[1].startFrame > 140);

  // Un pase sin plan (estado actual del recorrido D-197) cubre la unión: las
  // dos notas cambian y la del medio no se toca.
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, "range/pass"));
  CHECK(!project.getNotes()[0].isDirty());
  CHECK(!project.getNotes()[2].isDirty());
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 148, 248) ==
        beforeB);
}

// 4. Fuente no lista: los tres bordes que hoy devuelven false sin tocar audio,
// y el caso sin trabajo que devuelve true (D-285).
void sourceNotReady() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "source/base");
  setPitch(project, 1, 1.0f);

  const auto before = synthetic::hashFrames(project.getAudioData().waveform, 0,
                                            score.totalFrames);

  // 4a. Sin mel no hay análisis: el pase falla y el audio no se toca.
  auto savedMel = project.getAudioData().melSpectrogram;
  project.getAudioData().melSpectrogram.clear();
  CHECK(!synthetic::renderAndWait(project, kPsola, nullptr, "source/no-mel"));
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 0,
                              score.totalFrames) == before);
  project.getAudioData().melSpectrogram = savedMel;

  // 4b. Sin onda ni original (motor DSP) el pase falla igual.
  auto savedOriginal = project.getAudioData().originalWaveform;
  auto savedWave = project.getAudioData().waveform;
  project.getAudioData().originalWaveform.setSize(0, 0);
  project.getAudioData().waveform.setSize(0, 0);
  CHECK(!synthetic::renderAndWait(project, kPsola, nullptr, "source/no-audio"));
  project.getAudioData().originalWaveform = savedOriginal;
  project.getAudioData().waveform = savedWave;
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 0,
                              score.totalFrames) == before);

  // 4c. Sin trabajo no es un fallo (D-285): el pase cierra bien.
  for (auto &note : project.getNotes())
    note.clearDirty();
  project.clearF0DirtyRange();
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, "source/no-work"));
  std::cout << "fuente no lista: false sin mel/audio, true sin trabajo; audio "
               "intacto\n";
}

// 5 y 6. Costura: el bloque que no se renderiza se retiene; el bloque que se
// renderiza con una revisión vieja no limpia la edición nueva.
void seamRetainedAndStaleBlock() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "seam/base");
  const auto beforeA = synthetic::hashFrames(project.getAudioData().waveform,
                                            40, 140);
  const auto beforeC = synthetic::hashFrames(project.getAudioData().waveform,
                                            256, 356);
  setPitch(project, 0, 1.0f);
  setPitch(project, 2, 1.0f);

  const auto plan = renderPlan::build(project, kPsola, 9);
  CHECK(plan.blocks.size() == 2);
  std::printf("costura: bloque 0 [%d,%d), bloque 1 [%d,%d)\n",
              plan.blocks[0].startFrame, plan.blocks[0].endFrame,
              plan.blocks[1].startFrame, plan.blocks[1].endFrame);

  // 5a. Solo el primer bloque: C queda retenida, bit a bit.
  CHECK(synthetic::renderAndWait(project, kPsola, &plan.blocks[0],
                                 "seam/block-a"));
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 40, 140) !=
        beforeA);
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 256, 356) ==
        beforeC);
  CHECK(project.getNotes()[2].isDirty());

  // 5b. Ahora el segundo: A se retiene.
  const auto afterA = synthetic::hashFrames(project.getAudioData().waveform, 40,
                                           140);
  CHECK(synthetic::renderAndWait(project, kPsola, &plan.blocks[1],
                                 "seam/block-c"));
  CHECK(!project.getNotes()[2].isDirty());
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 40, 140) ==
        afterA);

  // 6. Bloque descartado: se edita otra vez DESPUÉS de construir el plan. El
  // plan viejo sigue apuntando a la revisión anterior; el pase no puede dar la
  // edición por buena y la nota conserva su suciedad (D-251).
  Project stale = baseProject(score, "seam/stale-base");
  setPitch(stale, 0, 1.0f);
  const auto stalePlan = renderPlan::build(stale, kPsola, 11);
  CHECK(stalePlan.blocks.size() >= 1);
  const std::uint64_t revisionInPlan =
      stalePlan.blocks.front().notes.front().dirtyRevision;
  stale.getNotes()[0].setPitchOffset(2.0f);
  stale.getNotes()[0].markDirty();
  PitchCurveProcessor::rebuildBaseFromNotes(stale);
  const std::uint64_t revisionNow = stale.getNotes()[0].getDirtyRevision();
  CHECK(revisionNow > revisionInPlan);

  CHECK(synthetic::renderAndWait(stale, kPsola, &stalePlan.blocks.front(),
                                 "seam/stale-pass"));
  std::printf("bloque descartado: revisión del plan %llu, revisión viva %llu, "
              "sigue sucia=%d\n",
              static_cast<unsigned long long>(revisionInPlan),
              static_cast<unsigned long long>(revisionNow),
              stale.getNotes()[0].isDirty() ? 1 : 0);
  CHECK(stale.getNotes()[0].isDirty());
  CHECK(stale.getNotes()[0].getDirtyRevision() == revisionNow);
}

// 7. Last-good / geometría, estado actual: un pase fallido no borra el audio
// (no hay silencio ni reset), y mover una frontera no invalida nada hasta que
// un pase la vuelve a escribir.
void lastGoodAndGeometry() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "lastgood/base");
  const auto beforeAll = synthetic::hashFrames(project.getAudioData().waveform,
                                              0, score.totalFrames);
  const juce::AudioBuffer<float> beforeAudio =
      project.getAudioData().waveform;

  // 7a. Fallo de fuente con la nota sucia: el compuesto sobrevive.
  setPitch(project, 1, 1.0f);
  auto savedMel = project.getAudioData().melSpectrogram;
  project.getAudioData().melSpectrogram.clear();
  CHECK(!synthetic::renderAndWait(project, kPsola, nullptr, "lastgood/fail"));
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 0,
                              score.totalFrames) == beforeAll);
  project.getAudioData().melSpectrogram = savedMel;

  // 7b. Geometría: mover la nota B 4 tramas no toca el audio por sí solo.
  auto &note = project.getNotes()[1];
  applyNoteTimingStates(project, {{&note, 144, 252}});
  // Un render que no commitearía B (falla de fuente) tampoco la escribe.
  project.getAudioData().melSpectrogram.clear();
  CHECK(!synthetic::renderAndWait(project, kPsola, nullptr, "geom/no-source"));
  project.getAudioData().melSpectrogram = savedMel;
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 0,
                              score.totalFrames) == beforeAll);

  // Y con un pase de verdad la región nueva sí se escribe.
  CHECK(synthetic::renderPlanChain(project, kPsola, "geom/pass") > 0);
  const auto after = synthetic::measure(project.getAudioData().waveform, 144,
                                        252);
  synthetic::printFeatures("geometría tras el pase", after);
  CHECK(synthetic::db(after.rms) > -30.0f);
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 144, 252) !=
        synthetic::hashFrames(beforeAudio, 144, 252));
  std::cout << "last-good/geometría: el fallo conserva el audio; la geometría "
               "nueva espera al pase\n";
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  overrideCoveringDirtyNote();
  overrideObsoleteIsDiscarded();
  planBlockBeatsOverride();
  dirtyRangeAndPlanBlocks();
  sourceNotReady();
  seamRetainedAndStaleBlock();
  lastGoodAndGeometry();
  std::printf("RenderFallbackCharTests: la red actual del borde pasó\n");
  return 0;
}
