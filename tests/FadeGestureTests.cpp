// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.12 - the single Fade tool (both sides, border handles and curve nodes).
//
// Criterion written before measuring:
//   1. One tool starts either side: left border = Fade in, right border =
//      Fade out. The same hit test drives the cursor and the click, and the
//      note and side are locked when the drag starts.
//   2. Each lateral handle is 16 logical px, capped at half the note width so
//      they never overlap and never reach a neighbouring note. The inward drag
//      is 1 ms/px at any horizontal zoom; a sub-frame drag commits 1 frame.
//   3. The body (outside the borders and outside a fade node) never starts a
//      fade and never moves the pitch.
//   4. Every existing fade shows one node at the midpoint of its curve. It has
//      priority inside its hit rectangle, which is larger than the drawing;
//      shortening the fade narrows that rectangle so the border stays usable.
//   5. Dragging the node vertically changes only that fade's curvature; moving
//      it horizontally changes that fade's length at the same 1 ms/px as the
//      border, with no edge snap. The other side is untouched and one gesture
//      is one FadeAction (one undo step).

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
  float noteWidth() { return noteRightX() - noteX(); }
};

int framesForPixels(float pixels) {
  const float framesPerMs =
      static_cast<float>(SAMPLE_RATE) / (1000.0f * static_cast<float>(HOP_SIZE));
  return juce::roundToInt(pixels * framesPerMs);
}

void bothSidesWithTheSameTool() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::Fade);
  const int expected = framesForPixels(100.0f);

  // The same tool resolves the left border to Fade in.
  const auto leftHit = f.roll.findFadeHitAt(f.noteX() + 1.0f, f.bodyCentreY());
  CHECK(leftHit.isValid());
  CHECK(leftHit.fadeIn);
  CHECK(!leftHit.onNode);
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

  // The right border resolves to Fade out without changing the tool.
  const auto rightHit =
      f.roll.findFadeHitAt(f.noteRightX() - 1.0f, f.bodyCentreY());
  CHECK(rightHit.isValid());
  CHECK(!rightHit.fadeIn);
  CHECK(!rightHit.onNode);
  CHECK(f.roll.beginFadeGestureAt(f.noteRightX() - 1.0f, f.bodyCentreY()));
  CHECK(f.roll.getFadeGesture() == PianoRollComponent::FadeGesture::Out);
  f.roll.updateFadeGestureAt(f.noteRightX() - 101.0f,
                             f.bodyCentreY() + 40.0f);
  CHECK(f.roll.getFadeGesturePreviewFrames() == expected);
  CHECK(near(f.roll.getFadeGesturePreviewCurve(), -0.5f));
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeOutFrames() == expected);
  CHECK(near(f.note().getFadeOutCurve(), -0.5f));
  // Editing the fade-out kept the fade-in.
  CHECK(f.note().getFadeInFrames() == expected);
  CHECK(near(f.note().getFadeInCurve(), 0.5f));

  std::printf("gesto: una herramienta, borde izquierdo/derecho, un undo\n");
}

void handlesAtTwoZoomLevels() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::Fade);
  const int expected = framesForPixels(100.0f);

  // Two zoom levels above the auto-fit minimum of this fixture. The handle and
  // the sensitivity must not depend on the horizontal zoom.
  for (float pps : {250.0f, 400.0f}) {
    f.roll.setPixelsPerSecond(pps);
    f.roll.resized();
    CHECK(near(f.roll.getPixelsPerSecond(), pps, 0.01f));
    f.note().setFadeInFrames(0);
    f.note().setFadeInCurve(0.0f);
    f.note().setFadeOutFrames(0);
    f.note().setFadeOutCurve(0.0f);

    // The handle is 16 logical px at both zooms, independent of the note
    // width (the fixture note is much wider than 32 px here).
    const auto in = f.roll.getFadeHandleBounds(f.note(), true);
    const auto out = f.roll.getFadeHandleBounds(f.note(), false);
    CHECK(near(in.getWidth(), 16.0f));
    CHECK(near(out.getWidth(), 16.0f));
    CHECK(near(in.getX(), f.noteX()));
    CHECK(near(out.getRight(), f.noteRightX()));
    CHECK(in.getRight() <= out.getX());

    // The click and the cursor share this hit test: both borders resolve,
    // the centre of the body does not.
    CHECK(f.roll.findFadeHitAt(f.noteX() + 1.0f, f.bodyCentreY()).isValid());
    CHECK(
        f.roll.findFadeHitAt(f.noteRightX() - 1.0f, f.bodyCentreY()).isValid());
    CHECK(!f.roll
               .findFadeHitAt((f.noteX() + f.noteRightX()) * 0.5f,
                              f.bodyCentreY())
               .isValid());

    // 1 ms per pixel at both zooms.
    CHECK(f.roll.beginFadeGestureAt(f.noteX() + 1.0f, f.bodyCentreY()));
    f.roll.updateFadeGestureAt(f.noteX() + 101.0f, f.bodyCentreY());
    CHECK(f.roll.getFadeGesturePreviewFrames() == expected);
    f.roll.endFadeGesture();
    CHECK(f.note().getFadeInFrames() == expected);
  }

  std::printf("agarres: 16 px y 1 ms/px en dos niveles de zoom\n");
}

void capAtHalfAndMinimumOneFrame() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::Fade);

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
  f.roll.setCurrentEditorTool(EditorTool::Fade);
  const float centreX = (f.noteX() + f.noteRightX()) * 0.5f;
  CHECK(!f.roll.beginFadeGestureAt(centreX, f.bodyCentreY()));
  CHECK(!f.roll.isFadeGestureActive());
  CHECK(f.note().getFadeInFrames() == 0);
  CHECK(!f.history.canUndo());

  // A press outside the 16 px border is not a fade either.
  CHECK(!f.roll.beginFadeGestureAt(f.noteX() + 20.0f, f.bodyCentreY()));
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

void shortNotesKeepBordersAndNodeApart() {
  Fixture f;
  f.note().setSelected(true);
  f.note().setEndFrame(f.note().getStartFrame() + 12); // 6 frames per fade max
  f.roll.setPixelsPerSecond(60.0f);
  f.roll.resized();
  f.roll.setCurrentEditorTool(EditorTool::Fade);

  // The two handles split the short body and never overlap.
  const auto in = f.roll.getFadeHandleBounds(f.note(), true);
  const auto out = f.roll.getFadeHandleBounds(f.note(), false);
  CHECK(near(in.getWidth(), f.noteWidth() * 0.5f, 0.01f));
  CHECK(near(out.getWidth(), f.noteWidth() * 0.5f, 0.01f));
  CHECK(in.getRight() <= out.getX() + 0.01f);

  f.note().setFadeInFrames(6);
  f.note().setFadeInCurve(0.0f);
  f.note().setFadeOutFrames(0);

  // The node is reachable in the middle of the short ramp...
  const auto node = f.roll.getFadeNodeHitBounds(f.note(), true);
  CHECK(!node.isEmpty());
  const auto nodeCentre = node.getCentre();
  const auto nodeHit = f.roll.findFadeHitAt(nodeCentre.x, nodeCentre.y);
  CHECK(nodeHit.isValid());
  CHECK(nodeHit.fadeIn);
  CHECK(nodeHit.onNode);
  // ...and the outer border still starts the length gesture.
  const auto borderHit = f.roll.findFadeHitAt(f.noteX() + 0.5f, f.bodyCentreY());
  CHECK(borderHit.isValid());
  CHECK(borderHit.fadeIn);
  CHECK(!borderHit.onNode);
  CHECK(f.roll.findFadeHitAt(f.noteRightX() - 0.5f, f.bodyCentreY())
            .isValid());

  std::printf("corta: agarres a la mitad, nodo prioritario y borde accesible\n");
}

void existingFadeCanBeReturnedToZero() {
  Fixture f;
  f.note().setSelected(true);
  f.note().setFadeInFrames(20);
  f.note().setFadeInCurve(0.0f);
  f.note().setFadeOutFrames(20);
  f.note().setFadeOutCurve(0.0f);
  f.roll.setCurrentEditorTool(EditorTool::Fade);

  // The node still owns its centre...
  const auto node = f.roll.getFadeNodeHitBounds(f.note(), true);
  CHECK(!node.isEmpty());
  const auto nodeCentre = node.getCentre();
  const auto nodeHit = f.roll.findFadeHitAt(nodeCentre.x, nodeCentre.y);
  CHECK(nodeHit.isValid());
  CHECK(nodeHit.onNode);

  // ...but the outer strip is length, not curve, even with the node nearby.
  const auto inBorder =
      f.roll.findFadeHitAt(f.noteX() + 2.0f, f.bodyCentreY());
  CHECK(inBorder.isValid());
  CHECK(inBorder.fadeIn);
  CHECK(!inBorder.onNode);
  CHECK(f.roll.beginFadeGestureAt(f.noteX() + 2.0f, f.bodyCentreY()));
  f.roll.updateFadeGestureAt(f.noteX() - 400.0f, f.bodyCentreY());
  CHECK(f.roll.getFadeGesturePreviewFrames() == 0);
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeInFrames() == 0);
  CHECK(f.note().getFadeOutFrames() == 20);

  const auto outBorder =
      f.roll.findFadeHitAt(f.noteRightX() - 2.0f, f.bodyCentreY());
  CHECK(outBorder.isValid());
  CHECK(!outBorder.fadeIn);
  CHECK(!outBorder.onNode);
  CHECK(f.roll.beginFadeGestureAt(f.noteRightX() - 2.0f, f.bodyCentreY()));
  f.roll.updateFadeGestureAt(f.noteRightX() + 400.0f, f.bodyCentreY());
  CHECK(f.roll.getFadeGesturePreviewFrames() == 0);
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeOutFrames() == 0);

  // Undo restores both fades without having moved the curves.
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.note().getFadeOutFrames() == 20);
  f.history.undo();
  CHECK(f.note().getFadeInFrames() == 20);
  CHECK(near(f.note().getFadeInCurve(), 0.0f));
  CHECK(near(f.note().getFadeOutCurve(), 0.0f));

  std::printf("devolver: el borde exterior sigue disponible junto al nodo\n");
}

void nodeDragBendsAndReturns() {
  Fixture f;
  f.note().setSelected(true);
  f.note().setFadeInFrames(100);
  f.note().setFadeInCurve(0.0f);
  f.note().setFadeOutFrames(70);
  f.note().setFadeOutCurve(-0.2f);
  f.roll.setCurrentEditorTool(EditorTool::Fade);

  // The hit rectangle is larger than the drawn node.
  const auto visual = f.roll.getFadeNodeBounds(f.note(), true);
  const auto hit = f.roll.getFadeNodeHitBounds(f.note(), true);
  CHECK(!visual.isEmpty());
  CHECK(hit.getWidth() > visual.getWidth());
  CHECK(hit.getHeight() > visual.getHeight());

  const auto centre = hit.getCentre();
  CHECK(f.roll.beginFadeGestureAt(centre.x, centre.y));
  CHECK(f.roll.getFadeGesture() ==
        PianoRollComponent::FadeGesture::NodeIn);
  CHECK(f.roll.getFadeGesturePreviewFrames() == 100);
  // Vertical travel bends only this ramp and keeps the length.
  f.roll.updateFadeGestureAt(centre.x, centre.y - 40.0f);
  CHECK(f.roll.getFadeGesturePreviewFrames() == 100);
  CHECK(near(f.roll.getFadeGesturePreviewCurve(), 0.5f));
  f.roll.updateFadeGestureAt(centre.x, centre.y);
  CHECK(f.roll.getFadeGesturePreviewFrames() == 100);
  CHECK(near(f.roll.getFadeGesturePreviewCurve(), 0.0f));
  // Horizontal travel uses the same 1 ms/px as the border (not the visual
  // distance), then snaps to zero on reaching the note border.
  f.roll.updateFadeGestureAt(centre.x - 20.0f, centre.y);
  CHECK(f.roll.getFadeGesturePreviewFrames() ==
        100 - framesForPixels(20.0f));
  // Return all the way with the same sensitivity, not with a jump.
  f.roll.updateFadeGestureAt(f.noteX() - 2000.0f, f.bodyCentreY());
  CHECK(f.roll.getFadeGesturePreviewFrames() == 0);
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeInFrames() == 0);
  CHECK(near(f.note().getFadeInCurve(), 0.0f));
  CHECK(f.note().getFadeOutFrames() == 70);
  CHECK(near(f.note().getFadeOutCurve(), -0.2f));
  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.note().getFadeInFrames() == 100);
  CHECK(near(f.note().getFadeInCurve(), 0.0f));
  CHECK(!f.history.canUndo()); // exactly one undo step for the gesture
  CHECK(f.history.redo());
  CHECK(f.note().getFadeInFrames() == 0);

  // The other side has its own node: vertical bends it, horizontal returns it
  // to the right border.
  f.history.undo();
  const auto outHit = f.roll.getFadeNodeHitBounds(f.note(), false).getCentre();
  CHECK(f.roll.beginFadeGestureAt(outHit.x, outHit.y));
  CHECK(f.roll.getFadeGesture() ==
        PianoRollComponent::FadeGesture::NodeOut);
  f.roll.updateFadeGestureAt(outHit.x, outHit.y + 40.0f);
  CHECK(f.roll.getFadeGesturePreviewFrames() == 70);
  CHECK(near(f.roll.getFadeGesturePreviewCurve(), -0.7f));
  f.roll.updateFadeGestureAt(outHit.x + 20.0f, outHit.y);
  CHECK(f.roll.getFadeGesturePreviewFrames() ==
        70 - framesForPixels(20.0f));
  f.roll.updateFadeGestureAt(f.noteRightX() + 2000.0f, f.bodyCentreY());
  CHECK(f.roll.getFadeGesturePreviewFrames() == 0);
  f.roll.endFadeGesture();
  CHECK(f.note().getFadeOutFrames() == 0);
  CHECK(near(f.note().getFadeInCurve(), 0.0f));

  std::printf("nodo: vertical curvatura, horizontal duracion y un undo\n");
}

void mousePathAndPreviewMatchResult() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::Fade);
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

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  std::printf("FadeGestureTests: una herramienta, bordes y nodos\n");
  bothSidesWithTheSameTool();
  handlesAtTwoZoomLevels();
  capAtHalfAndMinimumOneFrame();
  bodyDoesNotStartTheFade();
  shortNotesKeepBordersAndNodeApart();
  existingFadeCanBeReturnedToZero();
  nodeDragBendsAndReturns();
  mousePathAndPreviewMatchResult();
  std::printf("FadeGestureTests passed\n");
  return 0;
}
