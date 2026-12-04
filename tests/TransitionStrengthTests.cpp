// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.0 (V5) - transicion un poco mas marcada.
//
// Criterio escrito ANTES de medir:
//   - Control: la mezcla actual 0,50 (proyectos guardados sin clave nueva).
//   - Cambio propuesto: 0,55, el menor escalon que produce una diferencia
//     medible (limite de ruido: 0,01 cent).
//   - Se mide: contorno dentro de la union (maximo en cents), costuras
//     (primer/ultimo frame de la ventana) y uniones vecinas.
//   - Reapertura: un proyecto con transitionOutMs y sin transitionMix conserva
//     la mezcla 0,50; uno editado en 0.3.x guarda 0,55 y lo recupera.

#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

float midiToFreq(float midi) {
  return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
}

float cents(float hz) {
  return 1200.0f * std::log2(std::max(hz, 1.0e-6f) / 440.0f);
}

Project makeChain(int transitionMs, float mix, bool thirdNote = false) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = 44100;
  const std::vector<int> lengths{200, 200, 200};
  const std::vector<float> midis{60.0f, 62.0f, 64.0f};
  int total = 0;
  for (size_t i = 0; i < lengths.size(); ++i)
    if (i < 2 || thirdNote)
      total += lengths[i];
  audio.melSpectrogram.resize(static_cast<size_t>(total));
  audio.denseF0.assign(static_cast<size_t>(total), 0.0f);

  int start = 0;
  for (size_t n = 0; n < lengths.size(); ++n) {
    if (n == 2 && !thirdNote)
      break;
    const int end = start + lengths[n];
    Note note(start, end, midis[n]);
    note.setOriginalMidiNote(midis[n]);
    note.setOriginalDeltaPitch(
        std::vector<float>(static_cast<size_t>(lengths[n]), 0.0f));
    note.setTransitionOutMs(transitionMs);
    note.setTransitionMix(mix);
    project.addNote(note);
    for (int i = start; i < end; ++i)
      audio.denseF0[static_cast<size_t>(i)] = midiToFreq(midis[n]);
    start = end;
  }
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  return project;
}

std::vector<float> contourCents(const Project &project) {
  auto f0 = project.getAdjustedF0();
  std::vector<float> out(f0.size());
  for (size_t i = 0; i < f0.size(); ++i)
    out[i] = cents(f0[i]);
  return out;
}

void rebuild(Project &project) {
  std::vector<Note *> all;
  for (auto &n : project.getNotes())
    all.push_back(&n);
  PitchCurveProcessor::rebuildDeltaForNotes(project, all);
}

float maxDiff(const std::vector<float> &a, const std::vector<float> &b,
              int first, int last) {
  float worst = 0.0f;
  for (int i = std::max(0, first);
       i <= last && i < static_cast<int>(a.size()); ++i)
    worst = std::max(worst, std::abs(a[static_cast<size_t>(i)] -
                                     b[static_cast<size_t>(i)]));
  return worst;
}

int transitionHalfFrames(int ms) {
  return std::max(1, static_cast<int>(std::lround(
                         0.5 * (static_cast<double>(ms) / 1000.0) /
                         (static_cast<double>(HOP_SIZE) / 44100.0))));
}

void transitionLengthExtendsTheEffect() {
  constexpr int kBoundary = 200;
  constexpr int kTotal = 600; // three notes of 200 frames
  const int half250 = transitionHalfFrames(250);
  const int half350 = transitionHalfFrames(350);
  CHECK(half350 > half250);

  Project control = makeChain(0, 0.0f, true);
  Project p250 = makeChain(250, Note::kNewTransitionBlendShare, true);
  Project p350 = makeChain(350, Note::kNewTransitionBlendShare, true);
  // La segunda union queda fuera: solo se mide la primera.
  control.getNotes()[1].setTransitionOutMs(0);
  p250.getNotes()[1].setTransitionOutMs(0);
  p350.getNotes()[1].setTransitionOutMs(0);
  rebuild(control);
  rebuild(p250);
  rebuild(p350);
  const auto c = contourCents(control);
  const auto a = contourCents(p250);
  const auto b = contourCents(p350);

  // 350 ms sigue actuando donde 250 ya termino.
  const float extraLeft =
      maxDiff(a, b, kBoundary - half350, kBoundary - half250 - 1);
  const float extraRight =
      maxDiff(a, b, kBoundary + half250 + 1, kBoundary + half350);
  CHECK(extraLeft > 0.5f);
  CHECK(extraRight > 0.5f);

  // Fuera de la ventana de 350 nada cambia, ni la union vecina.
  CHECK(maxDiff(a, b, 0, kBoundary - half350 - 1) == 0.0f);
  CHECK(maxDiff(a, b, kBoundary + half350 + 1, kTotal - 1) == 0.0f);

  // Costuras de 350: el contorno vuelve al natural, sin escalon.
  CHECK(maxDiff(b, c, kBoundary - half350, kBoundary - half350) == 0.0f);
  CHECK(maxDiff(b, c, kBoundary + half350, kBoundary + half350) == 0.0f);

  std::printf("V5: 250 vs 350 a 0.65 -> extension +%.2f/+%.2f c dentro de la "
              "union, costuras 0.00 c\n", extraLeft, extraRight);
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;

  const int kTransitionMs = 200;
  const int boundary = 200; // frames; notes of 200 frames each
  const int half = kTransitionMs / 2 * 44100 / 1000 / HOP_SIZE + 1;
  const int first = boundary - half;
  const int last = boundary + half;
  const int total = 400;

  Project control = makeChain(kTransitionMs, 0.0f);  // legacy 0.50
  Project stored55 = makeChain(kTransitionMs, 0.55f); // guardado en 0.3.0
  Project marked = makeChain(kTransitionMs, Note::kNewTransitionBlendShare);
  rebuild(control);
  rebuild(stored55);
  rebuild(marked);

  const auto a = contourCents(control);
  const auto b55 = contourCents(stored55);
  const auto b = contourCents(marked);

  // 1. Efecto medible dentro de la union y creciente 0.50 < 0.55 < 0.65.
  const float inside55 = maxDiff(a, b55, first, last);
  const float inside65 = maxDiff(a, b, first, last);
  CHECK(inside55 > 1.0f); // cents: muy por encima del ruido
  CHECK(inside65 > inside55 + 0.5f);
  // 2. Costuras sin cambio: la mezcla no mueve los extremos de la ventana.
  for (const auto *other : {&b55, &b})
  {
    CHECK(maxDiff(a, *other, first, first) == 0.0f);
    CHECK(maxDiff(a, *other, last, last) == 0.0f);
    // 3. Fuera de la ventana, nada.
    CHECK(maxDiff(a, *other, 0, first - 1) == 0.0f);
    CHECK(maxDiff(a, *other, last + 1, total - 1) == 0.0f);
  }

  std::printf("V5: 0.50/0.55/0.65 -> contorno dentro %.2f / %.2f c, "
              "costuras 0.00 c\n", inside55, inside65);

  // 4. Uniones vecinas intactas: con tres notas, marcar la primera union no
  //    toca la segunda.
  Project control3 = makeChain(kTransitionMs, 0.0f, true);
  Project marked3 = makeChain(kTransitionMs, Note::kNewTransitionBlendShare, true);
  marked3.getNotes()[0].setTransitionMix(Note::kNewTransitionBlendShare);
  marked3.getNotes()[1].setTransitionMix(0.0f); // segunda union: legado
  rebuild(control3);
  rebuild(marked3);
  const auto c3 = contourCents(control3);
  const auto m3 = contourCents(marked3);
  const int boundary2 = 400;
  CHECK(maxDiff(c3, m3, boundary2 - half, boundary2 + half) == 0.0f);

  // 5. Reapertura compatible.
  Project legacy = makeChain(kTransitionMs, 0.0f);
  const auto json = ProjectSerializer::toJson(legacy);
  Project reopened;
  CHECK(ProjectSerializer::fromJson(reopened, json));
  CHECK(reopened.getNotes().front().getTransitionOutMs() == kTransitionMs);
  CHECK(reopened.getNotes().front().getTransitionMix() == 0.0f);
  rebuild(reopened);
  const float reopenDiff = maxDiff(a, contourCents(reopened), 0, total - 1);
  CHECK(reopenDiff <= 0.01f);

  Project edited55 = makeChain(kTransitionMs, 0.55f);
  const auto json55 = ProjectSerializer::toJson(edited55);
  Project reopened55;
  CHECK(ProjectSerializer::fromJson(reopened55, json55));
  CHECK(std::abs(reopened55.getNotes().front().getTransitionMix() - 0.55f) <
        1.0e-6f);
  rebuild(reopened55);
  CHECK(maxDiff(b55, contourCents(reopened55), 0, total - 1) <= 0.01f);

  Project edited = makeChain(kTransitionMs, Note::kNewTransitionBlendShare);
  const auto jsonNew = ProjectSerializer::toJson(edited);
  Project reopenedNew;
  CHECK(ProjectSerializer::fromJson(reopenedNew, jsonNew));
  CHECK(std::abs(reopenedNew.getNotes().front().getTransitionMix() -
                 Note::kNewTransitionBlendShare) < 1.0e-6f);
  rebuild(reopenedNew);
  CHECK(maxDiff(b, contourCents(reopenedNew), 0, total - 1) <= 0.01f);

  transitionLengthExtendsTheEffect();

  std::printf("V5: union vecina intacta, reapertura 0.50/0.55/0.65 "
              "conservada\n");
  std::printf("TransitionStrengthTests passed\n");
  return 0;
}
