// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.0 (V6) - Stretch contextual sobre la onda.
//
// Criterio escrito antes de medir:
//   1. Con la herramienta Tiempo, el borde lateral de la nota (6 px) estira
//      ese extremo; si el borde es una barra compartida, estiran las DOS notas
//      (0.3.9, simetrico en ambos sentidos). Dentro de la nota sigue valiendo
//      el extremo mas cercano.
//   2. Hover y pulsacion resuelven el mismo borde y el mismo lado.
//   3. La herramienta de mouse (Main) agarra el mismo borde y estira igual.
//   4. El gesto de frontera de D-242 se conserva donde el puntero no agarra el
//      borde de una nota.
//   5. Un arrastre = un paso de undo.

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
  // The gesture converts x -> frame with the app's SAMPLE_RATE/HOP_SIZE.
  float xOfFrameApp(int frame) {
    return static_cast<float>(frame) * HOP_SIZE / SAMPLE_RATE *
           roll.getPixelsPerSecond();
  }
  int framesForPixels(float pixels) {
    return static_cast<int>(std::lround(pixels / roll.getPixelsPerSecond() *
                                        SAMPLE_RATE / HOP_SIZE));
  }
  float screenY() {
    return noteY() + 4.0f - static_cast<float>(roll.getScrollY()) +
           static_cast<float>(PianoRollComponent::headerHeight);
  }
  float screenYForMidi(float midi) {
    return (MAX_MIDI_NOTE - midi) * roll.getPixelsPerSemitone() + 4.0f -
           static_cast<float>(roll.getScrollY()) +
           static_cast<float>(PianoRollComponent::headerHeight);
  }
  float screenX(float worldX) {
    return worldX - static_cast<float>(roll.getScrollX()) +
           static_cast<float>(PianoRollComponent::pianoKeysWidth);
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

void sharedBarMovesBothNotes() {
  Fixture f;
  f.project.addNote(makeNote(300, 500, 60.0f));
  auto &left = f.project.getNotes()[0];
  auto &right = f.project.getNotes()[1];
  const int endBefore = left.getEndFrame();
  const int rightStartBefore = right.getStartFrame();
  const int startBefore = left.getStartFrame();

  // 2 px inside the left note's end: the shared bar is at 300. 0.3.9: the
  // shared bar is ONE boundary, so both adjacent notes move with it.
  const float pressX = f.xOfFrameApp(endBefore) - 2.0f;
  const juce::Point<float> press(f.screenX(pressX), f.screenY());
  f.roll.mouseMove(makeEvent(f.roll, press, false));
  CHECK(f.roll.isTimingStretchHoverForTest());
  f.roll.mouseDown(makeEvent(f.roll, press, false));
  f.roll.mouseDrag(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));

  const int expected = f.framesForPixels(40.0f);
  CHECK(std::abs(left.getEndFrame() - (endBefore - expected)) <= 6);
  CHECK(std::abs(right.getStartFrame() - (rightStartBefore - expected)) <= 6);
  CHECK(left.getStartFrame() == startBefore);
  CHECK(left.getEndFrame() == right.getStartFrame()); // siguen pegadas
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(left.getEndFrame() == endBefore);
  CHECK(right.getStartFrame() == rightStartBefore);

  // Exact bar: the same shared boundary, both notes move the other way too.
  const juce::Point<float> bar(f.screenX(f.xOfFrameApp(endBefore)),
                               f.screenY());
  f.roll.mouseMove(makeEvent(f.roll, bar, false));
  CHECK(f.roll.isTimingStretchHoverForTest());
  f.roll.mouseDown(makeEvent(f.roll, bar, false));
  f.roll.mouseDrag(makeEvent(f.roll, bar.translated(40.0f, 0.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, bar.translated(40.0f, 0.0f), true));
  CHECK(std::abs(left.getEndFrame() - (endBefore + expected)) <= 6);
  CHECK(std::abs(right.getStartFrame() - (rightStartBefore + expected)) <= 6);
  CHECK(left.getEndFrame() == right.getStartFrame());
  f.history.undo();
  CHECK(left.getEndFrame() == endBefore);
  CHECK(right.getStartFrame() == rightStartBefore);

  std::printf("stretch: barra compartida mueve las dos notas, borde 2 px y "
              "barra exacta\n");
}

void pointerToolBorderStretchesBothNotes() {
  Fixture f;
  f.project.addNote(makeNote(300, 500, 60.0f));
  // The Main (pointer) tool keeps Select mode but now owns the border gesture.
  f.roll.setEditMode(EditMode::Select);
  f.roll.setCurrentEditorTool(EditorTool::Main);
  auto &left = f.project.getNotes()[0];
  auto &right = f.project.getNotes()[1];
  const int endBefore = left.getEndFrame();
  const int rightStartBefore = right.getStartFrame();

  const float pressX = f.xOfFrameApp(endBefore) - 2.0f;
  // screenY() is the top zone edge (body top + 4); +2 px puts the pointer in
  // the body but outside the split strip.
  const juce::Point<float> press(f.screenX(pressX), f.screenY() + 2.0f);
  f.roll.mouseMove(makeEvent(f.roll, press, false));
  const float worldX = press.x - static_cast<float>(PianoRollComponent::pianoKeysWidth) +
                       static_cast<float>(f.roll.getScrollX());
  const float worldY = press.y - static_cast<float>(PianoRollComponent::headerHeight) +
                       static_cast<float>(f.roll.getScrollY());
  CHECK(f.roll.pointerTimingStretchHoverAt(worldX, worldY));
  f.roll.mouseDown(makeEvent(f.roll, press, false));
  f.roll.mouseDrag(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));

  const int expected = f.framesForPixels(40.0f);
  CHECK(std::abs(left.getEndFrame() - (endBefore - expected)) <= 6);
  CHECK(std::abs(right.getStartFrame() - (rightStartBefore - expected)) <= 6);
  CHECK(left.getEndFrame() == right.getStartFrame());
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(left.getEndFrame() == endBefore);
  CHECK(right.getStartFrame() == rightStartBefore);

  std::printf("stretch: la herramienta de mouse estira la barra compartida "
              "(las dos notas)\n");
}

void frontierGestureSurvivesAwayFromNoteBorders() {
  Fixture f;
  f.project.addNote(makeNote(300, 500, 60.0f));
  auto &left = f.project.getNotes()[0];
  auto &right = f.project.getNotes()[1];
  const int leftEndBefore = left.getEndFrame();
  const int rightStartBefore = right.getStartFrame();
  // Same x as the shared bar but a row with no note: frontier gesture.
  const juce::Point<float> press(f.screenX(f.xOfFrameApp(300)),
                                 f.screenYForMidi(61.0f));
  f.roll.mouseMove(makeEvent(f.roll, press, false));
  CHECK(!f.roll.isTimingStretchHoverForTest());
  f.roll.mouseDown(makeEvent(f.roll, press, false));
  f.roll.mouseDrag(makeEvent(f.roll, press.translated(40.0f, 0.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, press.translated(40.0f, 0.0f), true));
  const int expected = f.framesForPixels(40.0f);
  CHECK(std::abs(left.getEndFrame() - (leftEndBefore + expected)) <= 6);
  CHECK(std::abs(right.getStartFrame() - (rightStartBefore + expected)) <= 6);

  std::printf("stretch: la frontera conserva su gesto fuera del borde de la "
              "nota\n");
}

void bothBordersAtTwoZooms() {
  for (float pps : {100.0f, 200.0f}) {
    Fixture f;
    f.roll.setPixelsPerSecond(pps);
    f.roll.resized();
    const int startBefore = f.note().getStartFrame();
    const int endBefore = f.note().getEndFrame();
    const int expected = f.framesForPixels(40.0f);

    // Borde izquierdo: se mueve el inicio, el fin queda fijo.
    {
      const juce::Point<float> press(
          f.screenX(f.xOfFrameApp(startBefore) + 2.0f), f.screenY());
      f.roll.mouseMove(makeEvent(f.roll, press, false));
      CHECK(f.roll.isTimingStretchHoverForTest());
      f.roll.mouseDown(makeEvent(f.roll, press, false));
      f.roll.mouseDrag(makeEvent(f.roll, press.translated(40.0f, 0.0f), true));
      f.roll.mouseUp(makeEvent(f.roll, press.translated(40.0f, 0.0f), true));
      CHECK(std::abs(f.note().getStartFrame() - (startBefore + expected)) <= 6);
      CHECK(f.note().getEndFrame() == endBefore);
      f.history.undo();
      CHECK(f.note().getStartFrame() == startBefore);
    }

    // Borde derecho: se mueve el fin, el inicio queda fijo.
    {
      const juce::Point<float> press(
          f.screenX(f.xOfFrameApp(endBefore) - 2.0f), f.screenY());
      f.roll.mouseMove(makeEvent(f.roll, press, false));
      CHECK(f.roll.isTimingStretchHoverForTest());
      f.roll.mouseDown(makeEvent(f.roll, press, false));
      f.roll.mouseDrag(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));
      f.roll.mouseUp(makeEvent(f.roll, press.translated(-40.0f, 0.0f), true));
      CHECK(std::abs(f.note().getEndFrame() - (endBefore - expected)) <= 6);
      CHECK(f.note().getStartFrame() == startBefore);
      f.history.undo();
      CHECK(f.note().getEndFrame() == endBefore);
    }
  }
  std::printf("stretch: ambos bordes a 100 y 200 px/s, opuesto fijo\n");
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
  sharedBarMovesBothNotes();
  pointerToolBorderStretchesBothNotes();
  frontierGestureSurvivesAwayFromNoteBorders();
  bothBordersAtTwoZooms();
  noJumpAndSameDeltaAtTwoZooms();
  std::printf("TimingStretchTests passed\n");
  return 0;
}
