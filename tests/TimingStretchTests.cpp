// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.0 (V6) - Stretch contextual sobre la onda.
//
// Criterio escrito antes de medir:
//   1. Con la herramienta Tiempo, arrastrar DENTRO de la nota (lejos del borde)
//      estira el extremo mas cercano y conserva el opuesto.
//   2. La zona del borde (6 px) sigue siendo el gesto de frontera de D-242.
//   3. Un arrastre = un paso de undo.

#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace {

constexpr int kRate = 48000;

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
  return note;
}

struct Fixture {
  Project project;
  PianoRollComponent roll;
  PitchUndoManager history;
  Fixture() {
    auto &audio = project.getAudioData();
    audio.sampleRate = kRate;
    juce::AudioBuffer<float> buffer(1, 800 * HOP_SIZE);
    audio.originalWaveform.makeCopyOf(buffer);
    audio.waveform.makeCopyOf(buffer);
    audio.melSpectrogram.assign(800, std::vector<float>(NUM_MELS, 1.0f));
    audio.denseF0.assign(800, 0.0f);
    audio.voicedMask.assign(800, false);
    audio.f0.assign(800, 261.6f);
    audio.basePitch.assign(800, 60.0f);
    audio.deltaPitch.assign(800, 0.0f);
    project.addNote(makeNote(100, 300, 60.0f));
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.setEditMode(EditMode::Timing);
    roll.setCurrentEditorTool(EditorTool::Timing);
    // Keep the note inside the viewport without scrolling off the pitch range.
    roll.setPixelsPerSemitone(8.0f);
  }
  Note &note() { return project.getNotes().front(); }
  float noteY() {
    return (MAX_MIDI_NOTE - 60.0f) * roll.getPixelsPerSemitone();
  }
  float xOfFrame(int frame) {
    return static_cast<float>(frame) * HOP_SIZE / kRate *
           roll.getPixelsPerSecond();
  }
  float screenY() {
    return noteY() + 4.0f - static_cast<float>(roll.getScrollY()) +
           static_cast<float>(PianoRollComponent::headerHeight);
  }
};

void dragInsideRightHalfStretchesTheEnd() {
  Fixture f;
  const int startBefore = f.note().getStartFrame();
  const int endBefore = f.note().getEndFrame();
  // 30 px inside the right edge: outside the 6 px boundary zone.
  const float pressX = f.xOfFrame(endBefore) - 30.0f;
  const juce::Point<float> press(pressX + PianoRollComponent::pianoKeysWidth,
                                 f.screenY());

  f.roll.mouseMove(makeEvent(f.roll, press, false));
  f.roll.mouseDown(makeEvent(f.roll, press, false));
  f.roll.mouseDrag(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));

  CHECK(f.note().getStartFrame() == startBefore); // extremo opuesto intacto
  const int expected = static_cast<int>(std::lround(
      40.0f / f.roll.getPixelsPerSecond() * kRate /
      static_cast<float>(HOP_SIZE)));
  CHECK(std::abs(f.note().getEndFrame() - (endBefore - expected)) <= 6);
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.note().getEndFrame() == endBefore);

  std::printf("stretch derecha: fin se mueve, inicio %d intacto\n", startBefore);
}

void dragInsideLeftHalfStretchesTheStart() {
  Fixture f;
  const int startBefore = f.note().getStartFrame();
  const int endBefore = f.note().getEndFrame();
  const float pressX = f.xOfFrame(startBefore) + 30.0f;
  const juce::Point<float> press(pressX + PianoRollComponent::pianoKeysWidth,
                                 f.screenY());

  f.roll.mouseMove(makeEvent(f.roll, press, false));
  f.roll.mouseDown(makeEvent(f.roll, press, false));
  f.roll.mouseDrag(makeEvent(f.roll, press.translated(40.0f, 0.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, press.translated(40.0f, 0.0f), true));

  const int expected = static_cast<int>(std::lround(
      40.0f / f.roll.getPixelsPerSecond() * kRate /
      static_cast<float>(HOP_SIZE)));
  CHECK(std::abs(f.note().getStartFrame() - (startBefore + expected)) <= 6);
  CHECK(f.note().getEndFrame() == endBefore); // extremo opuesto intacto
  f.history.undo();
  CHECK(f.note().getStartFrame() == startBefore);

  std::printf("stretch izquierda: inicio se mueve, fin intacto\n");
}

void boundaryZoneKeepsItsGesture() {
  Fixture f;
  const int startBefore = f.note().getStartFrame();
  const int endBefore = f.note().getEndFrame();
  // 2 px from the right edge: still the boundary hit zone.
  const float pressX = f.xOfFrame(endBefore) - 2.0f;
  const juce::Point<float> press(pressX + PianoRollComponent::pianoKeysWidth,
                                 f.screenY());
  f.roll.mouseDown(makeEvent(f.roll, press, false));
  f.roll.mouseDrag(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));
  const int expected = static_cast<int>(std::lround(
      40.0f / f.roll.getPixelsPerSecond() * kRate /
      static_cast<float>(HOP_SIZE)));
  CHECK(std::abs(f.note().getEndFrame() - (endBefore - expected)) <= 6);
  CHECK(f.note().getStartFrame() == startBefore);

  std::printf("borde: el gesto de frontera sigue siendo el mismo\n");
}

void noJumpAndSameDeltaAtTwoZooms() {
  for (float pps : {100.0f, 200.0f}) {
    for (int side = 0; side < 2; ++side) {
      // El lado izquierdo a 100 px/s ya lo cubre el test base; aqui se
      // anade el otro zoom sin repetir el mismo caso.
      if (pps == 100.0f && side == 0)
        continue;
      Fixture f;
      f.roll.setPixelsPerSecond(pps);
      f.roll.resized();
      const int startBefore = f.note().getStartFrame();
      const int endBefore = f.note().getEndFrame();
      const float pressX =
          side == 0 ? f.xOfFrame(startBefore) + 30.0f
                    : f.xOfFrame(endBefore) - 30.0f;
      const juce::Point<float> press(
          pressX - static_cast<float>(f.roll.getScrollX()) +
              PianoRollComponent::pianoKeysWidth,
          f.screenY());

      f.roll.mouseMove(makeEvent(f.roll, press, false));
      f.roll.mouseDown(makeEvent(f.roll, press, false));
      const float dragPx = side == 0 ? 40.0f : -40.0f;
      f.roll.mouseDrag(
          makeEvent(f.roll, press.translated(dragPx, 0.0f), true));
      f.roll.mouseUp(
          makeEvent(f.roll, press.translated(dragPx, 0.0f), true));
      const int expected = static_cast<int>(
          std::lround(40.0f / pps * kRate / static_cast<float>(HOP_SIZE)));
      if (side == 0) {
        CHECK(std::abs(f.note().getStartFrame() - (startBefore + expected)) <=
              6);
        CHECK(f.note().getEndFrame() == endBefore);
      } else {
        CHECK(std::abs(f.note().getEndFrame() - (endBefore - expected)) <= 6);
        CHECK(f.note().getStartFrame() == startBefore);
      }
      CHECK(f.history.canUndo());
      f.history.undo();
      CHECK(f.note().getStartFrame() == startBefore);
      CHECK(f.note().getEndFrame() == endBefore);
    }
  }
  std::printf("stretch: sin salto inicial, ambos lados a 100 y 200 px/s\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  dragInsideRightHalfStretchesTheEnd();
  dragInsideLeftHalfStretchesTheStart();
  boundaryZoneKeepsItsGesture();
  noJumpAndSameDeltaAtTwoZooms();
  std::printf("TimingStretchTests passed\n");
  return 0;
}
