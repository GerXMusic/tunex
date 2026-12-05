// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.13 - Fade in / Fade out gestures.
//
// Criterion written before measuring:
//   1. The gesture starts on its lateral border (8 px) and drags inward. The
//      length is 1 ms/px, at least 1 frame and at most half the note, and does
//      not depend on the horizontal zoom.
//   2. The vertical travel of the same drag bends the ramp: 0 at the centre,
//      +1 at 80 px up, -1 at 80 px down.
//   3. The body (and anything outside the 8 px border) never starts a fade.
//   4. While dragging, the preview fields and the painted envelope are exactly
//      what mouse-up commits. One gesture is one undo step.
//   5. Fade in and Fade out are independent; editing one keeps the other.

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

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  juce::AudioBuffer<float> buffer(1, 400 * HOP_SIZE);
  double phase = 0.0;
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    const int frame = i / HOP_SIZE;
    float value = 0.0f;
    if (frame >= 40 && frame < 340) {
      phase += 2.0 * 3.14159265358979323846 * 261.6 / kSampleRate;
      value = 0.3f * static_cast<float>(std::sin(phase));
    } else {
      phase = 0.0;
    }
    buffer.setSample(0, i, value);
  }
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(400, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(400, 0.0f);
  audio.voicedMask.assign(400, false);
  audio.f0.assign(400, 261.6f);
  audio.basePitch.assign(400, 60.0f);
  audio.deltaPitch.assign(400, 0.0f);
  for (int f = 40; f < 340; ++f) {
    audio.voicedMask[static_cast<size_t>(f)] = true;
    audio.denseF0[static_cast<size_t>(f)] = 261.6f;
  }
  project.addNote(makeNote(40, 340, 60.0f));
  return project;
}

bool near(float a, float b, float tol = 5.0e-3f) {
  return std::abs(a - b) <= tol;
}

juce::MouseEvent makeEvent(const juce::Component &c, juce::Point<float> at,
                           bool dragged) {
  static auto source = juce::Desktop::getInstance().getMainMouseSource();
  return juce::MouseEvent(
      source, at, juce::ModifierKeys::leftButtonModifier, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, const_cast<juce::Component *>(&c),
      const_cast<juce::Component *>(&c), juce::Time::getCurrentTime(), at,
      juce::Time::getCurrentTime(), 1, dragged);
}

juce::Point<float> screenPointFor(const PianoRollComponent &roll, float worldX,
                                  float worldY) {
  return {worldX + PianoRollComponent::pianoKeysWidth -
              static_cast<float>(roll.getScrollX()),
          worldY + PianoRollComponent::headerHeight -
              static_cast<float>(roll.getScrollY())};
}

struct Fixture {
  Project project;
  PianoRollComponent roll;
  PitchUndoManager history;
  Fixture() {
    project = makeProject();
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
  }
  Note &note() { return project.getNotes().front(); }
  float noteX() {
    return framesToSeconds(note().getStartFrame()) * roll.getPixelsPerSecond();
  }
  float noteRightX() {
    return framesToSeconds(note().getEndFrame()) * roll.getPixelsPerSecond();
  }
  float noteY() {
    return (MAX_MIDI_NOTE - note().getAdjustedMidiNote()) *
           roll.getPixelsPerSemitone();
  }
  float bodyCentreY() { return noteY() + roll.getPixelsPerSemitone() * 0.5f; }
};

int framesForPixels(float pixels) {
  const float framesPerMs =
      static_cast<float>(SAMPLE_RATE) / (1000.0f * static_cast<float>(HOP_SIZE));
  return juce::roundToInt(pixels * framesPerMs);
}

void fadeInAndOutDrag() {
  Fixture f;
  f.note().setSelected(true);
  const int expected = framesForPixels(100.0f);

  // Fade in: left border, drag right (inward) and up (convex).
  f.roll.setCurrentEditorTool(EditorTool::FadeIn);
  CHECK(f.roll.beginFadeGestureAt(f.noteX() + 1.0f, f.bodyCentreY()));
  CHECK(f.roll.getFadeGesture() == PianoRollComponent::FadeGesture::In);
  f.roll.updateFadeGestureAt(f.noteX() + 101.0f, f.bodyCentreY() - 40.0f);
  CHECK(f.roll.getFadeGesturePreviewFrames() == expected);
  CHECK(near(f.roll.getFadeGesturePreviewCurve(), 0.5f));
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeInFrames() == expected);
  CHECK(near(f.note().getFadeInCurve(), 0.5f));
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.note().getFadeInFrames() == 0);
  f.history.redo();
  CHECK(f.note().getFadeInFrames() == expected);

  // Fade out: right border, drag left (inward) and down (concave).
  f.roll.setCurrentEditorTool(EditorTool::FadeOut);
  CHECK(f.roll.beginFadeGestureAt(f.noteRightX() - 1.0f, f.bodyCentreY()));
  CHECK(f.roll.getFadeGesture() == PianoRollComponent::FadeGesture::Out);
  f.roll.updateFadeGestureAt(f.noteRightX() - 101.0f, f.bodyCentreY() + 40.0f);
  CHECK(f.roll.getFadeGesturePreviewFrames() == expected);
  CHECK(near(f.roll.getFadeGesturePreviewCurve(), -0.5f));
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeOutFrames() == expected);
  CHECK(near(f.note().getFadeOutCurve(), -0.5f));
  // Editing the fade-out kept the fade-in.
  CHECK(f.note().getFadeInFrames() == expected);
  CHECK(near(f.note().getFadeInCurve(), 0.5f));

  std::printf("gesto: borde izquierdo/derecho, longitud y curvatura, un undo\n");
}

void zoomDoesNotChangeMilliseconds() {
  Fixture f;
  f.note().setSelected(true);
  const int expected = framesForPixels(100.0f);
  for (float pps : {40.0f, 120.0f}) {
    f.roll.setPixelsPerSecond(pps);
    f.roll.resized();
    f.note().setFadeInFrames(0);
    f.note().setFadeInCurve(0.0f);
    f.roll.setCurrentEditorTool(EditorTool::FadeIn);
    CHECK(f.roll.beginFadeGestureAt(f.noteX() + 1.0f, f.bodyCentreY()));
    f.roll.updateFadeGestureAt(f.noteX() + 101.0f, f.bodyCentreY());
    CHECK(f.roll.getFadeGesturePreviewFrames() == expected);
    f.roll.endFadeGesture();
    CHECK(f.note().getFadeInFrames() == expected);
  }
  std::printf("zoom: 1 ms/px, misma longitud a 40 y 120 px/s\n");
}

void capAtHalfAndMinimumOneFrame() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::FadeIn);

  // Half of 300 frames = 150.
  CHECK(f.roll.beginFadeGestureAt(f.noteX() + 1.0f, f.bodyCentreY()));
  f.roll.updateFadeGestureAt(f.noteX() + 5000.0f, f.bodyCentreY());
  CHECK(f.roll.getFadeGesturePreviewFrames() == 150);
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeInFrames() == 150);

  // A sub-frame drag still commits the minimum of one analysis frame.
  f.note().setFadeInFrames(0);
  CHECK(f.roll.beginFadeGestureAt(f.noteX() + 1.0f, f.bodyCentreY()));
  f.roll.updateFadeGestureAt(f.noteX() + 1.2f, f.bodyCentreY());
  CHECK(f.roll.getFadeGesturePreviewFrames() == 1);
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeInFrames() == 1);

  std::printf("limites: mitad de la nota y minimo de una trama\n");
}

void bodyDoesNotStartTheFade() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::FadeIn);
  const float centreX = (f.noteX() + f.noteRightX()) * 0.5f;
  CHECK(!f.roll.beginFadeGestureAt(centreX, f.bodyCentreY()));
  CHECK(!f.roll.isFadeGestureActive());
  CHECK(f.note().getFadeInFrames() == 0);
  CHECK(!f.history.canUndo());

  // A press just outside the 8 px border is not a fade either.
  CHECK(!f.roll.beginFadeGestureAt(f.noteX() + 10.0f, f.bodyCentreY()));
  CHECK(!f.roll.isFadeGestureActive());

  // Through the real mouse path the body press is swallowed and does not move
  // the pitch or create history.
  const float pitchBefore = f.note().getMidiNote();
  f.roll.setScrollY(f.noteY() - 100.0f);
  const auto bodyPoint = screenPointFor(f.roll, centreX, f.bodyCentreY());
  f.roll.mouseDown(makeEvent(f.roll, bodyPoint, false));
  f.roll.mouseDrag(makeEvent(f.roll, bodyPoint.translated(0.0f, -30.0f), true));
  f.roll.mouseUp(makeEvent(f.roll, bodyPoint.translated(0.0f, -30.0f), true));
  CHECK(near(f.note().getMidiNote(), pitchBefore));
  CHECK(f.note().getFadeInFrames() == 0);
  CHECK(!f.history.canUndo());

  std::printf("cuerpo: no inicia fade ni mueve la afinacion\n");
}

void mousePathAndPreviewMatchResult() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::FadeIn);
  f.roll.setScrollY(f.noteY() - 100.0f);
  f.roll.resized();

  const auto start =
      screenPointFor(f.roll, f.noteX() + 1.0f, f.bodyCentreY());
  f.roll.mouseDown(makeEvent(f.roll, start, false));
  CHECK(f.roll.isFadeGestureActive());
  f.roll.mouseDrag(makeEvent(f.roll, start.translated(80.0f, -30.0f), true));
  const int previewFrames = f.roll.getFadeGesturePreviewFrames();
  const float previewCurve = f.roll.getFadeGesturePreviewCurve();
  CHECK(previewFrames > 0);
  CHECK(near(previewCurve, 30.0f / 80.0f));
  f.roll.mouseUp(makeEvent(f.roll, start.translated(80.0f, -30.0f), true));
  CHECK(!f.roll.isFadeGestureActive());
  CHECK(f.note().getFadeInFrames() == previewFrames);
  CHECK(near(f.note().getFadeInCurve(), previewCurve));
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.note().getFadeInFrames() == 0);
  CHECK(f.history.redo());
  CHECK(f.note().getFadeInFrames() == previewFrames);

  std::printf("raton: preview = resultado y un solo undo\n");
}

void handlesAreEightPixelsAndDoNotOverlapTheBody() {
  Fixture f;
  const auto in = f.roll.getFadeHandleBounds(f.note(), true);
  const auto out = f.roll.getFadeHandleBounds(f.note(), false);
  CHECK(near(in.getWidth(), 8.0f));
  CHECK(near(out.getWidth(), 8.0f));
  CHECK(near(in.getX(), f.noteX()));
  CHECK(near(out.getRight(), f.noteRightX()));
  CHECK(in.getRight() <= out.getX());
  std::printf("agarres: 8 px en cada borde lateral\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  std::printf("FadeGestureTests: gesto de fades en el piano roll\n");
  fadeInAndOutDrag();
  zoomDoesNotChangeMilliseconds();
  capAtHalfAndMinimumOneFrame();
  bodyDoesNotStartTheFade();
  mousePathAndPreviewMatchResult();
  handlesAreEightPixelsAndDoNotOverlapTheBody();
  std::printf("FadeGestureTests passed\n");
  return 0;
}
