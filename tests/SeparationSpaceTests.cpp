// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.0 (V6) - Separacion con espacio.
//
// Criterio escrito antes de medir:
//   1. El gesto delimita un tramo DENTRO de una sola nota; si el arrastre
//      cruza una frontera se rechaza sin editar.
//   2. El corte usa NoteSplitter en los dos bordes, conserva el audio fuente
//      y deja tres notas: izquierda, lapida intermedia (gap) y derecha.
//   3. El tramo intermedio no suena: [holeStart, holeEnd) queda exactamente a
//      cero. No se desplaza ninguna nota.
//   4. Fades lineales de 2 ms en los bordes del hueco, recortados al audio
//      disponible de cada mitad.
//   5. Una sola accion de undo; undo/redo y JSON conservan el resultado.
//   6. Cada mitad conserva su motor por nota; el motor por bloque no cambia.
//   7. Estirar una mitad no mueve la posicion ni la duracion de la otra.

#include "../Source/Models/EngineBlocks.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/UI/PianoRoll/NoteSplitter.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Undo/TimingAction.h"
#include "../Source/Utils/Core/Constants.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

using synthetic::kHop;
using synthetic::Score;

constexpr int kRate = 48000;
constexpr int kFadeSamples = 96; // 2 ms a 48 kHz

juce::MouseEvent makeEvent(const juce::Component &c, juce::Point<float> at,
                           bool dragged) {
  static auto source = juce::Desktop::getInstance().getMainMouseSource();
  return juce::MouseEvent(
      source, at, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, const_cast<juce::Component *>(&c),
      const_cast<juce::Component *>(&c), juce::Time::getCurrentTime(), at,
      juce::Time::getCurrentTime(), 1, dragged);
}

Note makeNote(int start, int end, float midi) {
  Note note(start, end, midi);
  note.setSrcStartFrame(start);
  note.setSrcEndFrame(end);
  note.setOriginalMidiNote(midi);
  note.setDeltaPitch(std::vector<float>(static_cast<size_t>(end - start), 0.0f));
  note.setOriginalDeltaPitch(
      std::vector<float>(static_cast<size_t>(end - start), 0.0f));
  return note;
}

Project makeFlatProject(int totalFrames = 800) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kRate;
  juce::AudioBuffer<float> buffer(1, totalFrames * kHop);
  buffer.clear();
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(static_cast<size_t>(totalFrames),
                              std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(static_cast<size_t>(totalFrames), 0.0f);
  audio.voicedMask.assign(static_cast<size_t>(totalFrames), false);
  audio.f0.assign(static_cast<size_t>(totalFrames), 261.6f);
  audio.basePitch.assign(static_cast<size_t>(totalFrames), 60.0f);
  audio.deltaPitch.assign(static_cast<size_t>(totalFrames), 0.0f);
  return project;
}

// --- Modelo: corte en dos bordes, lapida, undo unico y JSON ---------------

void modelSplitsIntoTombstoneAndOneUndo() {
  Project project = makeFlatProject();
  project.addNote(makeNote(100, 300, 60.0f));
  Note &original = project.getNotes().front();
  original.setEngine(NoteEngine::Pitchcore);

  PitchUndoManager history(100);
  NoteSplitter splitter;
  splitter.setProject(&project);
  splitter.setUndoManager(&history);

  Note *note = &project.getNotes().front();
  CHECK(splitter.splitNoteWithSpace(note, 160, 240));
  CHECK(project.getNotes().size() == 3);

  auto &notes = project.getNotes();
  const Note &left = notes[0];
  const Note &middle = notes[1];
  const Note &right = notes[2];
  CHECK(left.getStartFrame() == 100 && left.getEndFrame() == 160);
  CHECK(middle.getStartFrame() == 160 && middle.getEndFrame() == 240);
  CHECK(right.getStartFrame() == 240 && right.getEndFrame() == 300);
  CHECK(middle.isGap() && middle.isDeleted() && middle.isRest());
  CHECK(!left.isGap() && !right.isGap());

  // El audio fuente no se borra ni se desplaza: los tres tramos cubren
  // exactamente la fuente original, en orden.
  CHECK(left.getSrcStartFrame() == 100);
  CHECK(left.getSrcEndFrame() == middle.getSrcStartFrame());
  CHECK(middle.getSrcEndFrame() == right.getSrcStartFrame());
  CHECK(right.getSrcEndFrame() == 300);

  // Motor por nota: las dos mitades conservan el motor del padre.
  CHECK(left.getEngine() == NoteEngine::Pitchcore);
  CHECK(right.getEngine() == NoteEngine::Pitchcore);
  CHECK(history.canUndo());
  CHECK(history.getUndoName() == "Separate with Space");

  // UNA accion: deshacer vuelve a la nota original. Redo reconstruye las tres.
  CHECK(history.undo());
  CHECK(project.getNotes().size() == 1);
  CHECK(project.getNotes().front().getStartFrame() == 100);
  CHECK(project.getNotes().front().getEndFrame() == 300);
  CHECK(!project.getNotes().front().isGap());

  CHECK(history.redo());
  CHECK(project.getNotes().size() == 3);
  CHECK(project.getNotes()[1].isGap());

  // Reapertura: gap, motor de cada mitad y marcos exactos sobreviven.
  const juce::var json = ProjectSerializer::toJson(project);
  Project loaded;
  CHECK(ProjectSerializer::fromJson(loaded, json));
  CHECK(loaded.getNotes().size() == 3);
  CHECK(loaded.getNotes()[1].isGap());
  CHECK(loaded.getNotes()[1].isDeleted());
  CHECK(loaded.getNotes()[1].isRest());
  CHECK(loaded.getNotes()[0].getEngine() == NoteEngine::Pitchcore);
  CHECK(loaded.getNotes()[2].getEngine() == NoteEngine::Pitchcore);
  CHECK(loaded.getNotes()[1].getStartFrame() == 160);
  CHECK(loaded.getNotes()[1].getEndFrame() == 240);

  std::printf("modelo: tres notas, lapida 160..240, undo unico, JSON OK\n");
}

void engineBlockLawStillHoldsAcrossTheGap() {
  // Fuente con tono real en el tramo intermedio: no hay silencio D-129, asi
  // que el motor es uno por bloque aunque las dos mitades pidan otro.
  Score score;
  score.totalFrames = 400;
  score.notes = {{100, 300, 60.0f}};
  Project project = synthetic::makeProject(score);
  PitchUndoManager history(100);
  NoteSplitter splitter;
  splitter.setProject(&project);
  splitter.setUndoManager(&history);
  Note *note = &project.getNotes().front();
  CHECK(splitter.splitNoteWithSpace(note, 160, 240));

  auto &notes = project.getNotes();
  // Pedir motores distintos en las mitades no inventa silencio en la fuente:
  // las dos siguen en UN bloque. Lo que se conserva es el motor guardado por
  // nota; lo que manda en render es el motor del bloque.
  notes[0].setEngine(NoteEngine::Pitchcore);
  notes[2].setEngine(NoteEngine::Vocoder);

  const auto &source = project.getAudioData().originalWaveform;
  const auto plan = engineBlocks::buildPlan(
      notes, 100, 300, SynthesisEngineType::Psola, source, kRate, HOP_SIZE);
  CHECK(plan.size() == 1);
  CHECK(plan.front().engine == SynthesisEngineType::Pitchcore);
  CHECK(notes[0].getEngine() == NoteEngine::Pitchcore);
  CHECK(notes[2].getEngine() == NoteEngine::Vocoder);

  std::printf("motor: bloques del render %d, motor del bloque %d; "
              "motores por nota conservados\n",
              static_cast<int>(plan.size()),
              static_cast<int>(plan.front().engine));
}

void splitRejectsAnEdgeOnAFrontier() {
  Project project = makeFlatProject();
  PitchUndoManager history(100);
  NoteSplitter splitter;
  splitter.setProject(&project);
  splitter.setUndoManager(&history);
  CHECK(!splitter.splitNoteWithSpace(nullptr, 10, 20));

  project.addNote(makeNote(100, 200, 60.0f));
  Note *note = &project.getNotes().front();
  CHECK(!splitter.splitNoteWithSpace(note, 100, 150)); // borde izquierdo
  CHECK(!splitter.splitNoteWithSpace(note, 150, 200)); // borde derecho
  CHECK(!splitter.splitNoteWithSpace(note, 150, 151)); // hueco de 1 trama
  CHECK(project.getNotes().size() == 1);
  CHECK(!history.canUndo());
  std::printf("rechazo: bordes/fronteras no editan nada\n");
}

// --- Audio: silencio central, fades, continuidad y sin desplazamiento -----

float rmsSamples(const juce::AudioBuffer<float> &buffer, int first, int last) {
  first = std::max(0, first);
  last = std::min(buffer.getNumSamples(), last);
  if (last <= first)
    return 0.0f;
  const float *data = buffer.getReadPointer(0);
  double sum = 0.0;
  for (int i = first; i < last; ++i)
    sum += static_cast<double>(data[i]) * data[i];
  return static_cast<float>(std::sqrt(sum / (last - first)));
}

float peakSamples(const juce::AudioBuffer<float> &buffer, int first, int last) {
  first = std::max(0, first);
  last = std::min(buffer.getNumSamples(), last);
  float peak = 0.0f;
  const float *data = buffer.getReadPointer(0);
  for (int i = first; i < last; ++i)
    peak = std::max(peak, std::abs(data[i]));
  return peak;
}

void audioHoleIsExactWithTwoMillisecondFades() {
  Score score;
  score.totalFrames = 300;
  score.notes = {{0, 300, 57.0f}};

  Project project = synthetic::makeProject(score);
  synthetic::markWholeRangeDirty(project);
  CHECK(synthetic::renderAndWait(project, SynthesisEngineType::Psola, nullptr,
                                 "space/base"));

  const auto &wave = project.getAudioData().waveform;
  const juce::AudioBuffer<float> beforeAudio = wave;
  const auto bodyBefore = synthetic::measure(wave, 20, 80);
  CHECK(synthetic::db(bodyBefore.rms) > -45.0f);

  PitchUndoManager history(100);
  NoteSplitter splitter;
  splitter.setProject(&project);
  splitter.setUndoManager(&history);
  Note *note = &project.getNotes().front();
  CHECK(splitter.splitNoteWithSpace(note, 100, 200));
  CHECK(project.markEditedNotesDirty() >= 1);
  CHECK(synthetic::renderPlanChain(project, SynthesisEngineType::Psola,
                                   "space/chain") > 0);

  const int holeStart = 100 * kHop;
  const int holeEnd = 200 * kHop;

  // 1. Silencio central EXACTO y con la duracion exacta del hueco.
  float holePeak = 0.0f;
  for (int i = holeStart; i < holeEnd; ++i)
    holePeak = std::max(holePeak, std::abs(wave.getSample(0, i)));
  CHECK(holePeak == 0.0f);
  // El sample anterior y el siguiente al hueco tambien son cero: los fades
  // llegan a 0 justo en el borde.
  CHECK(std::abs(wave.getSample(0, holeStart - 1)) < 1.0e-7f);
  CHECK(std::abs(wave.getSample(0, holeEnd)) < 1.0e-7f);

  // 2. Fades lineales de 2 ms: la energia del tramo de rampa es la mitad
  // aproximada de la del tramo lleno anterior/posterior (1/sqrt(3) ~ 0.58).
  const float leftFull = rmsSamples(wave, holeStart - 2 * kFadeSamples,
                                    holeStart - kFadeSamples);
  const float leftRamp =
      rmsSamples(wave, holeStart - kFadeSamples, holeStart - 1);
  const float rightFull = rmsSamples(wave, holeEnd + kFadeSamples,
                                     holeEnd + 2 * kFadeSamples);
  const float rightRamp = rmsSamples(wave, holeEnd + 1,
                                     holeEnd + kFadeSamples);
  const float leftRatio = leftFull > 0.0f ? leftRamp / leftFull : 0.0f;
  const float rightRatio = rightFull > 0.0f ? rightRamp / rightFull : 0.0f;
  std::printf("audio: hueco exacto pico %.9f; rampa izq %.3f, der %.3f "
              "(esperado ~0,58)\n",
              holePeak, leftRatio, rightRatio);
  CHECK(leftRatio > 0.20f && leftRatio < 0.80f);
  CHECK(rightRatio > 0.20f && rightRatio < 0.80f);

  // 3. Continuidad: el salto maximo en los bordes no supera el salto natural
  // del cuerpo (no hay clic) y la entrada derecha no trae un ataque duplicado.
  float edgeStep = 0.0f;
  for (int i = holeStart - kFadeSamples; i <= holeStart; ++i)
    if (i > 0)
      edgeStep = std::max(edgeStep,
                          std::abs(wave.getSample(0, i) -
                                   wave.getSample(0, i - 1)));
  for (int i = holeEnd; i <= holeEnd + kFadeSamples; ++i)
    if (i > 0)
      edgeStep = std::max(edgeStep,
                          std::abs(wave.getSample(0, i) -
                                   wave.getSample(0, i - 1)));
  const auto bodyAfter = synthetic::measure(wave, 20, 80);
  const float bodyStep = std::max(bodyAfter.maxStep, bodyBefore.maxStep);
  const float rightPeak =
      peakSamples(wave, holeEnd, holeEnd + kFadeSamples);
  std::printf("audio: salto borde %.4f, cuerpo %.4f; pico entrada %.4f "
              "(cuerpo %.4f)\n",
              edgeStep, bodyStep, rightPeak, bodyAfter.peak);
  CHECK(edgeStep <= bodyStep * 2.0f + 1.0e-4f);
  CHECK(rightPeak <= bodyAfter.peak * 1.25f + 1.0e-4f);

  // 4. Sin desplazar el resto: el cuerpo de cada mitad sigue siendo el audio
  // de antes del hueco (fuera del tramo de fades).
  const float leftDiff =
      synthetic::maxAbsDiff(wave, beforeAudio, 20, 90);
  const float rightDiff =
      synthetic::maxAbsDiff(wave, beforeAudio, 210, 290);
  std::printf("audio: max|diff| mitad izq %.3e, der %.3e\n", leftDiff,
              rightDiff);
  CHECK(leftDiff <= 1.0e-4f);
  CHECK(rightDiff <= 1.0e-4f);

  // 5. Undo/redo de la MISMA accion: el hueco vuelve a sonar y se repite.
  CHECK(history.undo());
  CHECK(project.getNotes().size() == 1);
  // La nota restaurada es neutra: el undo no la ve como edicion de audio, pero
  // su accion deja el rango F0 sucio, que es el ancla que pide el re-render.
  const int markedOnUndo = project.markEditedNotesDirty();
  CHECK(markedOnUndo >= 1 || project.hasF0DirtyRange());
  CHECK(synthetic::renderPlanChain(project, SynthesisEngineType::Psola,
                                   "space/undo") >= 0);
  CHECK(std::abs(wave.getSample(0, holeStart + 1000)) > 1.0e-3f);
  CHECK(history.redo());
  CHECK(project.getNotes().size() == 3);
  CHECK(project.markEditedNotesDirty() >= 1);
  CHECK(synthetic::renderPlanChain(project, SynthesisEngineType::Psola,
                                   "space/redo") > 0);
  float redoPeak = 0.0f;
  for (int i = holeStart; i < holeEnd; ++i)
    redoPeak = std::max(redoPeak, std::abs(wave.getSample(0, i)));
  CHECK(redoPeak == 0.0f);

  std::printf("audio: hueco exacto, fades 2 ms, continuidad, undo/redo OK\n");
}

void stretchingOneHalfLeavesTheOtherInPlace() {
  Project project = makeFlatProject();
  project.addNote(makeNote(100, 300, 60.0f));
  PitchUndoManager history(100);
  NoteSplitter splitter;
  splitter.setProject(&project);
  splitter.setUndoManager(&history);
  Note *note = &project.getNotes().front();
  CHECK(splitter.splitNoteWithSpace(note, 160, 240));

  auto &notes = project.getNotes();
  const int middleStart = notes[1].getStartFrame();
  const int middleEnd = notes[1].getEndFrame();
  const int rightStart = notes[2].getStartFrame();
  const int rightEnd = notes[2].getEndFrame();

  // Estirar la mitad izquierda (su inicio) no mueve la lapida ni la derecha.
  applyNoteTimingStates(project, {{&notes[0], 110, 160}});
  CHECK(notes[0].getStartFrame() == 110);
  CHECK(notes[1].getStartFrame() == middleStart);
  CHECK(notes[1].getEndFrame() == middleEnd);
  CHECK(notes[2].getStartFrame() == rightStart);
  CHECK(notes[2].getEndFrame() == rightEnd);

  // Estirar la mitad derecha (su fin) no mueve la izquierda ni la lapida.
  applyNoteTimingStates(project, {{&notes[2], 240, 290}});
  CHECK(notes[0].getStartFrame() == 110);
  CHECK(notes[0].getEndFrame() == 160);
  CHECK(notes[1].getStartFrame() == middleStart);
  CHECK(notes[1].getEndFrame() == middleEnd);
  CHECK(notes[2].getEndFrame() == 290);

  std::printf("stretch: cada mitad se estira sola; la otra y la lapida "
              "conservan posicion y duracion\n");
}

// --- Gesto real del piano roll -------------------------------------------

struct GestureFixture {
  Score score;
  Project project;
  PianoRollComponent roll;
  PitchUndoManager history;

  explicit GestureFixture(std::initializer_list<synthetic::NoteSpec> specs) {
    score.totalFrames = 400;
    score.notes.assign(specs.begin(), specs.end());
    project = synthetic::makeProject(score);
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.setEditMode(EditMode::Split);
    roll.setCurrentEditorTool(EditorTool::SeparationWithSpace);
    roll.setPixelsPerSemitone(8.0f);
  }

  float xOfFrame(int frame) {
    // The gesture converts x -> time with the app's SAMPLE_RATE/HOP_SIZE, not
    // with the fixture's 48 kHz audio rate.
    return static_cast<float>(frame) * HOP_SIZE / SAMPLE_RATE *
           roll.getPixelsPerSecond();
  }

  float screenY() {
    const float noteY =
        (MAX_MIDI_NOTE - 60.0f) * roll.getPixelsPerSemitone();
    return noteY + 4.0f - static_cast<float>(roll.getScrollY()) +
           static_cast<float>(PianoRollComponent::headerHeight);
  }

  juce::Point<float> pointAt(int frame) {
    return {xOfFrame(frame) + PianoRollComponent::pianoKeysWidth, screenY()};
  }

  void drag(int fromFrame, int toFrame) {
    const auto start = pointAt(fromFrame);
    const auto end = pointAt(toFrame);
    roll.mouseDown(makeEvent(roll, start, false));
    roll.mouseDrag(makeEvent(roll, end, true));
    roll.mouseUp(makeEvent(roll, end, true));
  }
};

void gestureCreatesTheHoleInsideOneNote() {
  GestureFixture f({{100, 300, 60.0f}});
  const float centerBefore = f.xOfFrame(180);
  CHECK(centerBefore > 0.0f); // el fixture es visible

  f.drag(150, 210);
  std::printf("gesto: notas %d:", static_cast<int>(f.project.getNotes().size()));
  for (const auto &n : f.project.getNotes())
    std::printf(" [%d,%d)%s", n.getStartFrame(), n.getEndFrame(),
                n.isGap() ? " gap" : "");
  std::printf("\n");
  CHECK(f.project.getNotes().size() == 3);
  const auto &notes = f.project.getNotes();
  CHECK(notes[0].getStartFrame() == 100);
  CHECK(notes[0].getEndFrame() == 150);
  CHECK(notes[1].isGap());
  CHECK(notes[1].getStartFrame() == 150);
  CHECK(notes[1].getEndFrame() == 210);
  CHECK(notes[2].getStartFrame() == 210);
  CHECK(notes[2].getEndFrame() == 300);
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.project.getNotes().size() == 1);
  f.history.redo();
  CHECK(f.project.getNotes().size() == 3);
  std::printf("gesto: arrastre dentro de la nota crea las tres partes y un "
              "solo undo\n");
}

void gestureRejectsCrossingAFrontier() {
  GestureFixture f({{100, 200, 60.0f}, {200, 300, 62.0f}});
  CHECK(f.project.getNotes().size() == 2);
  // El arrastre empieza en la nota izquierda y acaba en la derecha.
  f.drag(150, 250);
  CHECK(f.project.getNotes().size() == 2);
  CHECK(!f.history.canUndo());
  std::printf("gesto: cruzar una frontera se rechaza sin editar\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  modelSplitsIntoTombstoneAndOneUndo();
  engineBlockLawStillHoldsAcrossTheGap();
  splitRejectsAnEdgeOnAFrontier();
  audioHoleIsExactWithTwoMillisecondFades();
  stretchingOneHalfLeavesTheOtherInPlace();
  gestureCreatesTheHoleInsideOneNote();
  gestureRejectsCrossingAFrontier();
  std::printf("SeparationSpaceTests: en verde\n");
  return 0;
}
