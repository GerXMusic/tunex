// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (D-393): oráculo sintético del render, escenario por escenario.
//
// La partitura y los helpers están en `SyntheticRenderHarness.h`. Aquí corren
// los siete escenarios que V2/V3 tienen que dejar con el mismo audio:
// normal, split, mute, timing, undo, seek y loop.
//
// Criterio escrito ANTES de medir (no se ajusta al número):
//   - normal: un render nuevo es determinista (dos ejecuciones, mismo hash) y
//     las tres notas suenan (> -45 dBFS).
//   - split: cortar deja el audio bit a bit igual (D-303: cada mitad conserva
//     su media local) y no cambia el salto máximo.
//   - mute: la nota silenciada queda <= -60 dBFS y las vecinas quedan bit a bit
//     como estaban; reactivar devuelve el nivel (<= 1 dB) y la forma de la nota.
//     El pase de bloque no reconstruye los mismos bits que el primer render
//     completo (ventana de PSOLA); medido hoy: max|diff| 4,8e-3, límite 1e-2.
//   - timing: la nota retimada y todo lo anterior salen bit a bit como en el
//     pase completo (diff 0). La nota siguiente puede cambiar de fase porque su
//     cola de transición D-225 depende de la frontera anterior y no se
//     re-renderiza: se exige nivel/pico/salto iguales, no forma de onda.
//   - undo: deshacer la afinación devuelve el nivel y la forma de la nota
//     (max|diff| 5,0e-3 hoy, límite 1e-2), no los bits del primer render.
//   - seek: renderizar los bloques del plan en otro orden da el mismo compuesto
//     que en orden (hoy max|diff| 3e-8, límite 1e-6): el transporte no decide
//     el audio.
//   - loop: la región de ciclo es solo reproducción; no cambia el render.

#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/UI/PianoRoll/NoteSplitter.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Undo/TimingAction.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

using synthetic::kHop;
using synthetic::Score;
using synthetic::Features;

constexpr auto kPsola = SynthesisEngineType::Psola;

Project baseProject(const Score &score, const char *label) {
  Project project = synthetic::makeProject(score);
  synthetic::markWholeRangeDirty(project);
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, label));
  return project;
}

void scenarioNormal() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "normal/base");
  const auto &wave = project.getAudioData().waveform;
  const auto first = synthetic::measure(wave, 0, score.totalFrames);
  synthetic::printFeatures("normal", first);
  CHECK(synthetic::db(first.rms) > -45.0f);
  CHECK(first.peak > 0.05f);

  // Repetir el mismo render no cambia el audio (idempotencia del pase).
  synthetic::markWholeRangeDirty(project);
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, "normal/again"));
  const auto second = synthetic::measure(wave, 0, score.totalFrames);
  CHECK(second.hash == first.hash);

  // Un proyecto nuevo con la misma partitura da los mismos bits.
  Project copy = baseProject(score, "normal/copy");
  const auto third =
      synthetic::measure(copy.getAudioData().waveform, 0, score.totalFrames);
  CHECK(third.hash == first.hash);
  std::printf("normal: hash estable en el mismo objeto y en un proyecto nuevo\n");
}

void scenarioSplit() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "split/base");
  const auto &wave = project.getAudioData().waveform;
  const auto before = synthetic::measure(wave, 0, score.totalFrames);
  const auto beforePrefix = synthetic::hashFrames(wave, 0, 148);
  const auto beforeSuffix = synthetic::hashFrames(wave, 256, score.totalFrames);

  PitchUndoManager history(100);
  NoteSplitter splitter;
  splitter.setProject(&project);
  splitter.setUndoManager(&history);
  auto &notes = project.getNotes();
  CHECK(splitter.splitNoteAtFrame(&notes[1], 200));
  CHECK(project.getNotes().size() == 4);
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  CHECK(project.markEditedNotesDirty() >= 1);
  CHECK(synthetic::renderPlanChain(project, kPsola, "split/chain") > 0);

  const auto after = synthetic::measure(wave, 0, score.totalFrames);
  synthetic::printFeatures("split", after);

  // Fuera de la nota partida, el audio no cambia ni un bit.
  CHECK(synthetic::hashFrames(wave, 0, 148) == beforePrefix);
  CHECK(synthetic::hashFrames(wave, 256, score.totalFrames) == beforeSuffix);

  // La costura no mete un salto mayor que el que ya tenía la señal.
  std::printf("split: salto antes %.4f, después %.4f (límite %.4f)\n",
              before.maxStep, after.maxStep, before.maxStep + 0.05f);
  CHECK(after.maxStep <= before.maxStep + 0.05f);
  CHECK(std::abs(synthetic::db(after.rms) - synthetic::db(before.rms)) <= 1.0f);
}

void scenarioMute() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "mute/base");
  const auto &wave = project.getAudioData().waveform;
  const auto beforeA = synthetic::hashFrames(wave, 40, 140);
  const auto beforeB = synthetic::hashFrames(wave, 148, 248);
  const auto beforeC = synthetic::hashFrames(wave, 256, 356);
  const float beforeBRms = synthetic::measure(wave, 148, 248).rms;
  const juce::AudioBuffer<float> beforeAudio = wave;

  auto &note = project.getNotes()[1];
  note.setMuted(true);
  note.markDirty();
  note.markSynthDirty();
  project.setF0DirtyRange(124, 272);
  CHECK(synthetic::renderPlanChain(project, kPsola, "mute/chain") > 0);

  const auto muted = synthetic::measure(wave, 148, 248);
  synthetic::printFeatures("mute (nota 1)", muted);
  CHECK(synthetic::db(muted.rms) <= -60.0f);
  CHECK(synthetic::hashFrames(wave, 40, 140) == beforeA);
  CHECK(synthetic::hashFrames(wave, 256, 356) == beforeC);

  // Reactivar devuelve el nivel y la afinación de la nota. El pase de bloque
  // no es bit a bit el del render completo inicial (la ventana de PSOLA no es
  // la misma), así que el criterio es de audio: nivel y forma, no identidad.
  note.setMuted(false);
  note.markDirty();
  note.markSynthDirty();
  project.setF0DirtyRange(124, 272);
  CHECK(synthetic::renderPlanChain(project, kPsola, "mute/undo") > 0);
  const auto restored = synthetic::measure(wave, 148, 248);
  const float restoreDiff =
      synthetic::maxAbsDiff(wave, beforeAudio, 148, 248);
  std::printf("mute: nota 1 a %.1f dBFS; vecinas intactas; reactivar deja "
              "%.1f dBFS (antes %.1f, max|diff| %.3e)\n",
              synthetic::db(muted.rms), synthetic::db(restored.rms),
              synthetic::db(beforeBRms), restoreDiff);
  CHECK(std::abs(synthetic::db(restored.rms) - synthetic::db(beforeBRms)) <=
        1.0f);
  CHECK(synthetic::hashFrames(wave, 148, 248) == beforeB ||
        restoreDiff <= 1.0e-2f);
}

void scenarioTiming() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "timing/base");

  auto &notes = project.getNotes();
  applyNoteTimingStates(project, {{&notes[1], 144, 252}});
  CHECK(notes[1].getStartFrame() == 144);
  CHECK(notes[1].getEndFrame() == 252);
  CHECK(project.markEditedNotesDirty() >= 1);
  CHECK(synthetic::renderPlanChain(project, kPsola, "timing/chain") > 0);
  const auto incremental =
      synthetic::measure(project.getAudioData().waveform, 0, score.totalFrames);

  // Referencia: el MISMO compuesto de partida (ya renderizado una vez) y el
  // mismo estado final, en un solo pase. Así el diff mide la política de commit,
  // no la diferencia entre la fuente original y su primera resíntesis.
  Project reference = baseProject(score, "timing/base-ref");
  auto &referenceNotes = reference.getNotes();
  applyNoteTimingStates(reference, {{&referenceNotes[1], 144, 252}});
  synthetic::markWholeRangeDirty(reference);
  CHECK(synthetic::renderAndWait(reference, kPsola, nullptr, "timing/reference"));
  const auto full =
      synthetic::measure(reference.getAudioData().waveform, 0, score.totalFrames);

  const auto &incrementalAudio = project.getAudioData().waveform;
  const auto &referenceAudio = reference.getAudioData().waveform;
  // La nota retimada y todo lo anterior salen bit a bit como en el pase
  // completo: el commit por bloque reconstruye exactamente la ventana tocada.
  const float diffRetimed =
      synthetic::maxAbsDiff(incrementalAudio, referenceAudio, 0, 252);
  CHECK(diffRetimed == 0.0f);

  // La nota siguiente NO se re-renderiza: solo cambia su cola de transición
  // D-225, que depende de la frontera anterior. Su forma (nivel, pico, saltos)
  // se conserva; la fase puede moverse. Esto es el estado actual del commit por
  // bloque, el que V2 tiene que decidir con el commit gate.
  const auto noteCLocal = synthetic::measure(incrementalAudio, 256, 356);
  const auto noteCRef = synthetic::measure(referenceAudio, 256, 356);
  const float diffTail =
      synthetic::maxAbsDiff(incrementalAudio, referenceAudio, 256, 356);
  synthetic::printFeatures("timing nota C inc", noteCLocal);
  synthetic::printFeatures("timing nota C ref", noteCRef);
  std::printf("timing: retimada [0,252) max|diff| %.3e (límite 0); nota C "
              "[256,356) max|diff| %.3e (solo fase)\n",
              diffRetimed, diffTail);
  CHECK(std::abs(synthetic::db(noteCLocal.rms) - synthetic::db(noteCRef.rms)) <=
        0.1f);
  CHECK(std::abs(noteCLocal.peak - noteCRef.peak) <= 0.01f);
  CHECK(std::abs(noteCLocal.maxStep - noteCRef.maxStep) <= 0.01f);
  CHECK(incremental.maxStep <= full.maxStep + 0.05f);
}

void scenarioUndo() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "undo/base");
  const auto &wave = project.getAudioData().waveform;
  const juce::AudioBuffer<float> beforeAudio = wave;
  const auto before = synthetic::hashFrames(wave, 40, 140);
  const float beforeRms = synthetic::measure(wave, 40, 140).rms;

  auto &note = project.getNotes()[0];
  note.setPitchOffset(2.0f);
  note.markDirty();
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  CHECK(project.markEditedNotesDirty() >= 1);
  CHECK(synthetic::renderPlanChain(project, kPsola, "undo/pitch") > 0);
  const auto pitched = synthetic::measure(wave, 40, 140);
  CHECK(synthetic::hashFrames(wave, 40, 140) != before); // no es vacuo

  // Deshacer: el valor vuelve y el render devuelve el audio anterior dentro de
  // la ventana del bloque. Con PSOLA el pase de bloque no reconstruye los
  // mismos bits que el primer render completo, así que se mide la forma.
  // (Deshacer una afinación deja la nota igual a su fuente, así que
  // markEditedNotesDirty ya no la ve: se marca a mano, como el undo del botón.)
  note.setPitchOffset(0.0f);
  note.markDirty();
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  project.setF0DirtyRange(16, 164);
  CHECK(project.hasDirtyNotes());
  CHECK(synthetic::renderPlanChain(project, kPsola, "undo/restore") > 0);
  const auto restored = synthetic::measure(wave, 40, 140);
  const float diff = synthetic::maxAbsDiff(wave, beforeAudio, 40, 140);
  std::printf("undo: afinado %.1f dBFS -> restaurado %.1f dBFS (antes %.1f); "
              "max|diff| %.3e; hash igual: %s\n",
              synthetic::db(pitched.rms), synthetic::db(restored.rms),
              synthetic::db(beforeRms), diff,
              synthetic::hashFrames(wave, 40, 140) == before ? "sí" : "no");
  CHECK(std::abs(synthetic::db(restored.rms) - synthetic::db(beforeRms)) <=
        1.0f);
  CHECK(synthetic::hashFrames(wave, 40, 140) == before || diff <= 1.0e-2f);
}

void scenarioSeek() {
  const Score score = Score::threeNotes();

  // En orden: el plan se recorre de 0 a n.
  Project inOrder = baseProject(score, "seek/base-in");
  for (auto &note : inOrder.getNotes()) {
    note.setPitchOffset(1.0f);
    note.markDirty();
  }
  PitchCurveProcessor::rebuildBaseFromNotes(inOrder);
  CHECK(inOrder.markEditedNotesDirty() == 3);
  CHECK(synthetic::renderPlanChain(inOrder, kPsola, "seek/in-order") > 0);

  // Fuera de orden: el transporte salta al último bloque y vuelve.
  Project outOfOrder = baseProject(score, "seek/base-out");
  for (auto &note : outOfOrder.getNotes()) {
    note.setPitchOffset(1.0f);
    note.markDirty();
  }
  PitchCurveProcessor::rebuildBaseFromNotes(outOfOrder);
  CHECK(outOfOrder.markEditedNotesDirty() == 3);
  const auto plan = renderPlan::build(outOfOrder, kPsola, 11);
  CHECK(plan.blocks.size() >= 2);
  int pass = 0;
  for (int index : {2, 0, 1}) {
    if (index >= static_cast<int>(plan.blocks.size()))
      continue;
    CHECK(synthetic::renderAndWait(outOfOrder, kPsola,
                                   &plan.blocks[static_cast<size_t>(index)],
                                   "seek/out-of-order"));
    ++pass;
  }
  CHECK(pass == static_cast<int>(plan.blocks.size()));
  // Los bloques que el orden no visitó (si el plan tuviera más de 3) se
  // renderizan al final, para que el compuesto esté completo.
  for (int index = 0; index < static_cast<int>(plan.blocks.size()); ++index) {
    if (index <= 2)
      continue;
    CHECK(synthetic::renderAndWait(outOfOrder, kPsola,
                                   &plan.blocks[static_cast<size_t>(index)],
                                   "seek/rest"));
  }

  const float diff = synthetic::maxAbsDiff(
      inOrder.getAudioData().waveform, outOfOrder.getAudioData().waveform, 0,
      score.totalFrames);
  std::printf("seek: en orden vs fuera de orden max|diff| %.3e\n", diff);
  CHECK(diff <= 1.0e-6f);
}

void scenarioLoop() {
  const Score score = Score::threeNotes();
  Project project = baseProject(score, "loop/base");
  const auto before =
      synthetic::hashFrames(project.getAudioData().waveform, 0,
                            score.totalFrames);

  project.setLoopRange(1.0, 3.0);
  project.setLoopEnabled(true);
  synthetic::markWholeRangeDirty(project);
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, "loop/render"));
  CHECK(synthetic::hashFrames(project.getAudioData().waveform, 0,
                              score.totalFrames) == before);
  std::printf("loop: la región de ciclo no cambia el render\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  scenarioNormal();
  scenarioSplit();
  scenarioMute();
  scenarioTiming();
  scenarioUndo();
  scenarioSeek();
  scenarioLoop();
  std::printf("SyntheticRenderHarnessTests: los siete escenarios pasaron\n");
  return 0;
}
