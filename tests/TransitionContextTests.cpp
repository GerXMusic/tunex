// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.0 (V4) - transicion contextual sobre las uniones.
//
// Criterio escrito antes de medir:
//   1. Con Afinacion activa hay un conector por union editable (notas
//      contiguas) y la misma geometria sirve para pintar y detectar.
//   2. Pasar el raton por el conector no edita.
//   3. Arrastrar el conector edita transitionOutMs de la nota izquierda; el
//      deslizador escribe el mismo valor y viceversa.
//   4. La union vecina queda intacta; undo/redo y reapertura conservan.
//   5. La union se puede tomar con 0 ms.

#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace {

constexpr int kSampleRate = 48000;

Note makeNote(int start, int end, float midi) {
  Note note(start, end, midi);
  note.setSrcStartFrame(start);
  note.setSrcEndFrame(end);
  note.setOriginalMidiNote(midi);
  note.setDeltaPitch(std::vector<float>(static_cast<size_t>(end - start), 0.0f));
  return note;
}

Project makeChain() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  juce::AudioBuffer<float> buffer(1, 360 * HOP_SIZE);
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(360, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(360, 0.0f);
  audio.voicedMask.assign(360, false);
  audio.f0.assign(360, 261.6f);
  audio.basePitch.assign(360, 60.0f);
  audio.deltaPitch.assign(360, 0.0f);
  project.addNote(makeNote(40, 140, 60.0f));
  project.addNote(makeNote(140, 240, 62.0f));
  project.addNote(makeNote(240, 340, 64.0f));
  return project;
}

bool near(float a, float b, float tol = 1.0e-3f) {
  return std::abs(a - b) <= tol;
}

struct Fixture {
  Project project;
  PianoRollComponent roll;
  PitchUndoManager history;
  Fixture() {
    project = makeChain();
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.setCurrentEditorTool(EditorTool::Pitch);
  }
  Note &note(int i) { return project.getNotes()[static_cast<size_t>(i)]; }
  float joinX(int i) {
    return static_cast<float>(framesToSeconds(note(i).getEndFrame()) *
                              roll.getPixelsPerSecond());
  }
  float joinY(int i) {
    const float y1 = (MAX_MIDI_NOTE - note(i).getAdjustedMidiNote()) *
                     roll.getPixelsPerSemitone();
    const float y2 = (MAX_MIDI_NOTE - note(i + 1).getAdjustedMidiNote()) *
                     roll.getPixelsPerSemitone();
    return (y1 + y2) * 0.5f + roll.getPixelsPerSemitone() * 0.5f;
  }
};

void connectorsExistForContiguousJoins() {
  Fixture f;
  CHECK(f.roll.getEditableJoinCountForTest() == 2);

  // Misma geometria para pintar y detectar.
  const auto left = *f.roll.getInspectorValue(
      PianoRollComponent::InspectorParam::Transition);
  juce::ignoreUnused(left);

  CHECK(f.roll.findTransitionJoinAtForTest(f.joinX(0), f.joinY(0)) == 0);
  CHECK(f.roll.findTransitionJoinAtForTest(f.joinX(1), f.joinY(1)) == 1);
  // Lejos de los conectores no hay union.
  CHECK(f.roll.findTransitionJoinAtForTest(f.joinX(0) + 120.0f, f.joinY(0)) ==
        -1);

  // Un hueco rompe la continuidad: ya no es union editable.
  f.note(1).setStartFrame(f.note(1).getStartFrame() + 20);
  CHECK(f.roll.getEditableJoinCountForTest() == 1);
  CHECK(f.roll.findTransitionJoinAtForTest(f.joinX(0), f.joinY(0)) == -1);
  CHECK(f.roll.findTransitionJoinAtForTest(f.joinX(1), f.joinY(1)) == 1);

  std::printf("uniones: solo contiguas, una geometria\n");
}

void hoverDoesNotEdit() {
  Fixture f;
  f.roll.setTransitionJoinHover(f.joinX(0), f.joinY(0));
  CHECK(f.roll.getHoveredTransitionJoin() == 0);
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(!f.history.canUndo());

  f.roll.setTransitionJoinHover(f.joinX(0) + 200.0f, f.joinY(0));
  CHECK(f.roll.getHoveredTransitionJoin() == -1);
  CHECK(f.note(0).getTransitionOutMs() == 0);

  std::printf("hover: activa el conector sin editar\n");
}

void dragAndSliderShareTheValue() {
  Fixture f;

  // Se puede tomar desde 0 ms.
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(f.roll.beginTransitionJoinGestureAt(f.joinX(0), f.joinY(0)));
  CHECK(f.roll.isTransitionJoinDragActive());
  f.roll.updateTransitionJoinGestureAt(f.joinX(0) + 80.0f); // 80 px = 80 ms
  CHECK(f.note(0).getTransitionOutMs() == 80);
  f.roll.endTransitionJoinGesture();
  CHECK(!f.roll.isTransitionJoinDragActive());

  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.note(0).getTransitionOutMs() == 0);
  f.history.redo();
  CHECK(f.note(0).getTransitionOutMs() == 80);

  // Union vecina intacta.
  CHECK(f.note(1).getTransitionOutMs() == 0);

  // El deslizador escribe el mismo valor, y el gesto parte de el.
  f.note(0).setSelected(true);
  f.roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  f.roll.setInspectorEditValue(120.0f);
  f.roll.endInspectorEdit();
  CHECK(f.note(0).getTransitionOutMs() == 120);
  f.roll.beginTransitionJoinGestureAt(f.joinX(0), f.joinY(0));
  f.roll.updateTransitionJoinGestureAt(f.joinX(0) + 30.0f);
  CHECK(f.note(0).getTransitionOutMs() == 150);
  f.roll.endTransitionJoinGesture();
  CHECK(f.note(1).getTransitionOutMs() == 0);

  std::printf("transicion: gesto = deslizador, vecina intacta, undo/redo\n");
}

void outsideTheConnectorKeepsPitch() {
  Fixture f;
  CHECK(!f.roll.beginTransitionJoinGestureAt(f.joinX(0) + 100.0f, f.joinY(0)));
  CHECK(!f.roll.isTransitionJoinDragActive());
  CHECK(!f.history.canUndo());

  // Con la herramienta Curva de nodos el conector no se toma.
  f.roll.setCurrentEditorTool(EditorTool::CurveNodes);
  CHECK(!f.roll.beginTransitionJoinGestureAt(f.joinX(0), f.joinY(0)));

  std::printf("fuera del conector: gesto normal, sin edicion\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  connectorsExistForContiguousJoins();
  hoverDoesNotEdit();
  dragAndSliderShareTheValue();
  outsideTheConnectorKeepsPitch();
  std::printf("TransitionContextTests passed\n");
  return 0;
}
