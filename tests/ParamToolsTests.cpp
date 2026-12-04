// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.0 (V3) - gesto vertical de Formante, Amplitud, Modulacion e Inclinacion.
//
// Criterio escrito antes de medir:
//   1. Formante: un arrastre vertical cambia SOLO el formante; la altura (F0)
//      y el tiempo (inicio/fin) de la nota no se mueven.
//   2. Amplitud: mismo gesto que el deslizador, -24..+12 dB, 0 dB = nivel
//      propio; el limite se aplica a la nueva edicion.
//   3. Modulacion: comparte la escala de V1 (-500..+500 %); 0 % aplana.
//   4. Inclinacion: capas de D-308; el centro (cuerpo) no se mueve.
//   5. Gesto y deslizador dan el mismo valor; un undo por gesto; los demas
//      parametros quedan intactos.

#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>

namespace {

constexpr int kSampleRate = 48000;

void saveRollSnapshot(PianoRollComponent &roll, const juce::String &name);
juce::Point<float> screenPointFor(const PianoRollComponent &roll, float worldX,
                                  float worldY);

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
  float noteX() { return static_cast<float>(0.6 * roll.getPixelsPerSecond()); }
  float noteY() {
    return (MAX_MIDI_NOTE - 60.0f) * roll.getPixelsPerSemitone();
  }
  float inspectorValue(PianoRollComponent::InspectorParam p) {
    const auto v = roll.getInspectorValue(p);
    return v.has_value() ? *v : std::nanf("");
  }
};

void formantDragKeepsPitchAndTime() {
  Fixture f;
  using Param = PianoRollComponent::InspectorParam;
  f.note().setSelected(true);

  const float midiBefore = f.note().getMidiNote();
  const int startBefore = f.note().getStartFrame();
  const int endBefore = f.note().getEndFrame();

  f.roll.setCurrentEditorTool(EditorTool::Formant);
  const auto handle = f.roll.getFormantHandleBounds(f.note());
  CHECK(f.roll.beginParamGestureAt(handle.getCentreX(), handle.getCentreY()));
  CHECK(f.roll.getParamGesture() == PianoRollComponent::ParamGesture::Formant);
  const float row = f.roll.getPixelsPerSemitone();
  f.roll.updateParamGestureAt(handle.getCentreY() -
                              row * 2.5f); // 2,5 filas = +2,5 st
  CHECK(near(f.note().getFormantShift(), 2.5f));
  // F0 y tiempo intactos.
  CHECK(near(f.note().getMidiNote(), midiBefore));
  CHECK(f.note().getStartFrame() == startBefore);
  CHECK(f.note().getEndFrame() == endBefore);
  f.roll.endParamGesture();

  CHECK(f.history.canUndo());
  CHECK(near(f.inspectorValue(Param::Formant), 2.5f));
  f.history.undo();
  CHECK(near(f.note().getFormantShift(), 0.0f));
  f.history.redo();
  CHECK(near(f.note().getFormantShift(), 2.5f));

  // El deslizador y el gesto comparten valor: mover el slider mueve el modelo.
  f.roll.beginInspectorEdit(Param::Formant);
  f.roll.setInspectorEditValue(-1.5f);
  f.roll.endInspectorEdit();
  CHECK(near(f.note().getFormantShift(), -1.5f));
  CHECK(near(f.inspectorValue(Param::Formant), -1.5f));
  CHECK(near(f.note().getMidiNote(), midiBefore));

  std::printf("formante: gesto = deslizador, F0 y tiempo intactos, undo/redo\n");
}

void amplitudeRangeAndOwnLevel() {
  Fixture f;
  using Param = PianoRollComponent::InspectorParam;
  f.note().setSelected(true);
  const float formantBefore = f.note().getFormantShift();
  const float midiBefore = f.note().getMidiNote();

  f.roll.setCurrentEditorTool(EditorTool::Amplitude);
  CHECK(f.roll.beginParamGestureAt(f.noteX(), f.noteY()));
  f.roll.updateParamGestureAt(f.noteY() - 100.0f); // 100 px = +5 dB
  CHECK(near(f.note().getVolumeDb(), 5.0f));
  f.roll.endParamGesture();
  CHECK(near(f.inspectorValue(Param::Volume), 5.0f));

  // Limite superior e inferior en nuevas ediciones.
  f.roll.beginParamGestureAt(f.noteX(), f.noteY());
  f.roll.updateParamGestureAt(f.noteY() - 5000.0f);
  CHECK(near(f.note().getVolumeDb(), 12.0f));
  f.roll.updateParamGestureAt(f.noteY() + 5000.0f);
  CHECK(near(f.note().getVolumeDb(), -24.0f));
  f.roll.endParamGesture();

  // Otros parametros intactos.
  CHECK(near(f.note().getFormantShift(), formantBefore));
  CHECK(near(f.note().getMidiNote(), midiBefore));

  // Un valor guardado fuera del rango se conserva al abrir; el limite solo se
  // aplica a la nueva edicion.
  f.note().setVolumeDb(-40.0f);
  CHECK(near(f.note().getVolumeDb(), -40.0f));
  CHECK(near(f.inspectorValue(Param::Volume), -40.0f));
  f.roll.beginParamGestureAt(f.noteX(), f.noteY());
  f.roll.updateParamGestureAt(f.noteY() - 1.0f);
  CHECK(near(f.note().getVolumeDb(), -24.0f)); // editado: ya dentro del limite
  f.roll.endParamGesture();

  std::printf("amplitud: -24..+12 dB, 0 = nivel propio, otros parametros "
              "intactos\n");
}

void modulationSharesV1Scale() {
  Fixture f;
  using Param = PianoRollComponent::InspectorParam;
  f.note().setSelected(true);

  // Valor inicial: +100 %.
  CHECK(near(f.inspectorValue(Param::FlattenCurve), 100.0f));

  f.roll.setCurrentEditorTool(EditorTool::PitchModulation);
  CHECK(f.roll.beginParamGestureAt(f.noteX(), f.noteY()));
  f.roll.updateParamGestureAt(f.noteY() + 100.0f); // 100 px down = 0 %
  CHECK(near(f.note().getVibrato(), 0.0f));
  CHECK(near(f.inspectorValue(Param::FlattenCurve), 0.0f));
  f.roll.updateParamGestureAt(f.noteY() + 200.0f); // -100 %
  CHECK(near(f.note().getVibrato(), -1.0f));
  f.roll.endParamGesture();

  // Una inclinacion previa sobrevive al gesto de modulacion.
  f.note().setTilt(0.5f);
  f.note().setTransitionOutMs(80);
  f.note().setVibrato(1.0f); // +100 %
  f.roll.beginParamGestureAt(f.noteX(), f.noteY());
  f.roll.updateParamGestureAt(f.noteY() + 100.0f);
  f.roll.endParamGesture();
  CHECK(near(f.note().getTilt(), 0.5f));
  CHECK(f.note().getTransitionOutMs() == 80);
  CHECK(near(f.note().getVibrato(), 0.0f)); // +100 - 100 = 0 %

  std::printf("modulacion: misma escala que V1; inclinacion y transicion "
              "intactas\n");
}

void tiltKeepsTheCentre() {
  Fixture f;
  f.note().setSelected(true);
  const float midiBefore = f.note().getAdjustedMidiNote();

  f.roll.setCurrentEditorTool(EditorTool::PitchTilt);
  CHECK(f.roll.beginParamGestureAt(f.noteX(), f.noteY()));
  f.roll.updateParamGestureAt(f.noteY() - 100.0f); // 100 px = +1 st
  CHECK(near(f.note().getTilt(), 1.0f));
  f.roll.endParamGesture();

  // El cuerpo no se mueve: el centro sigue donde estaba.
  CHECK(near(f.note().getAdjustedMidiNote(), midiBefore));

  std::printf("inclinacion: capas D-308, cuerpo centrado\n");
}

void mousePathDrivesTheSameGesture() {
  Fixture f;
  f.note().setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::Formant);
  // Bring the strip into view: the mouse path checks the canvas rectangle.
  const auto handle = f.roll.getFormantHandleBounds(f.note());
  f.roll.setScrollY(handle.getCentreY() - 50.0f);

  const juce::Point<float> screen =
      screenPointFor(f.roll, handle.getCentreX(), handle.getCentreY());
  const float row = f.roll.getPixelsPerSemitone();
  f.roll.mouseDown(makeEvent(f.roll, screen, false));
  CHECK(f.roll.getParamGesture() == PianoRollComponent::ParamGesture::Formant);
  f.roll.mouseDrag(
      makeEvent(f.roll, screen.translated(0.0f, -2.0f * row), true));
  f.roll.mouseUp(
      makeEvent(f.roll, screen.translated(0.0f, -2.0f * row), true));
  CHECK(near(f.note().getFormantShift(), 2.0f));
  CHECK(!f.roll.isParamGestureActive());
  CHECK(f.history.canUndo());

  std::printf("raton: el mismo gesto y un solo paso de undo\n");
}

juce::Point<float> screenPointFor(const PianoRollComponent &roll, float worldX,
                                  float worldY) {
  return {worldX + PianoRollComponent::pianoKeysWidth -
              static_cast<float>(roll.getScrollX()),
          worldY + PianoRollComponent::headerHeight -
              static_cast<float>(roll.getScrollY())};
}

void formantHandleGrabsOutsideBody() {
  Fixture f;
  using Param = PianoRollComponent::InspectorParam;
  f.note().setSelected(true);
  const float midiBefore = f.note().getMidiNote();
  const int startBefore = f.note().getStartFrame();
  const int endBefore = f.note().getEndFrame();
  f.roll.setCurrentEditorTool(EditorTool::Formant);

  for (float pps : {20.0f, 40.0f}) {
    f.roll.setPixelsPerSemitone(pps);
    f.roll.resized();

    // The target is a low strip, not half of the note body.
    f.note().setFormantShift(0.0f);
    const auto box0 = f.roll.getFormantHandleBounds(f.note());
    CHECK(box0.getHeight() > 0.0f);
    // 0.3.9: the strip is 16 px tall.
    CHECK(near(box0.getHeight(), 16.0f));
    CHECK(box0.getWidth() >
          static_cast<float>(framesToSeconds(f.note().getDurationFrames()) *
                             f.roll.getPixelsPerSecond() * 0.5));

    // Shifted up: the strip is completely outside the note body and must still
    // be grabable at its real (displaced) centre.
    f.note().setFormantShift(5.5f);
    const auto boxUp = f.roll.getFormantHandleBounds(f.note());
    const float bodyTop =
        (MAX_MIDI_NOTE - f.note().getAdjustedMidiNote()) * pps;
    CHECK(boxUp.getBottom() < bodyTop);
    f.roll.setScrollY(boxUp.getCentreY() - 100.0f);
    f.roll.resized();
    auto upPoint = screenPointFor(f.roll, boxUp.getCentreX(), boxUp.getCentreY());
    f.roll.mouseDown(makeEvent(f.roll, upPoint, false));
    CHECK(f.roll.getParamGesture() == PianoRollComponent::ParamGesture::Formant);
    f.roll.mouseDrag(makeEvent(f.roll, upPoint.translated(0.0f, -pps), true));
    CHECK(near(f.note().getFormantShift(), 6.5f));
    CHECK(near(f.inspectorValue(Param::Formant), 6.5f));
    f.roll.mouseUp(makeEvent(f.roll, upPoint.translated(0.0f, -pps), true));
    CHECK(!f.roll.isParamGestureActive());
    CHECK(f.history.undo());
    CHECK(near(f.note().getFormantShift(), 5.5f));
    CHECK(f.history.redo());
    CHECK(near(f.note().getFormantShift(), 6.5f));
    f.note().setFormantShift(5.5f);
    saveRollSnapshot(
        f.roll, "formant-grab-up-" + juce::String(static_cast<int>(pps)) + ".png");

    // Shifted down: same test below the body.
    f.note().setFormantShift(-5.5f);
    const auto boxDown = f.roll.getFormantHandleBounds(f.note());
    const float bodyBottom = bodyTop + pps;
    CHECK(boxDown.getY() > bodyBottom);
    f.roll.setScrollY(boxDown.getCentreY() - 100.0f);
    f.roll.resized();
    auto downPoint =
        screenPointFor(f.roll, boxDown.getCentreX(), boxDown.getCentreY());
    f.roll.mouseDown(makeEvent(f.roll, downPoint, false));
    CHECK(f.roll.getParamGesture() == PianoRollComponent::ParamGesture::Formant);
    f.roll.mouseDrag(makeEvent(f.roll, downPoint.translated(0.0f, pps), true));
    CHECK(near(f.note().getFormantShift(), -6.5f));
    f.roll.mouseUp(makeEvent(f.roll, downPoint.translated(0.0f, pps), true));
    CHECK(f.history.undo());
    CHECK(near(f.note().getFormantShift(), -5.5f));
    f.note().setFormantShift(-5.5f);
    saveRollSnapshot(f.roll,
                     "formant-grab-down-" + juce::String(static_cast<int>(pps)) +
                         ".png");

    // Pressing the body alone must not start the formant gesture.
    const float bodyCentreY = bodyTop + pps * 0.5f;
    auto bodyPoint = screenPointFor(f.roll, boxDown.getCentreX(), bodyCentreY);
    f.roll.mouseDown(makeEvent(f.roll, bodyPoint, false));
    CHECK(f.roll.getParamGesture() == PianoRollComponent::ParamGesture::None);
    f.roll.mouseUp(makeEvent(f.roll, bodyPoint, false));
    CHECK(near(f.note().getFormantShift(), -5.5f));
  }

  CHECK(near(f.note().getMidiNote(), midiBefore));
  CHECK(f.note().getStartFrame() == startBefore);
  CHECK(f.note().getEndFrame() == endBefore);

  std::printf("formante: franja baja agarrable fuera del cuerpo, arriba y "
              "abajo, dos zooms, un undo\n");
}

void saveRollSnapshot(PianoRollComponent &roll, const juce::String &name) {
  const auto image =
      roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
  auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("opencode")
                 .getChildFile("v3");
  dir.createDirectory();
  auto file = dir.getChildFile(name);
  file.deleteFile();
  juce::FileOutputStream stream(file);
  if (stream.openedOk())
    juce::PNGImageFormat().writeImageToStream(image, stream);
}

void formantHandleUsesPianoRollScale() {
  Fixture f;
  using Param = PianoRollComponent::InspectorParam;
  f.note().setSelected(true);
  const float midiBefore = f.note().getMidiNote();
  const int startBefore = f.note().getStartFrame();
  const int endBefore = f.note().getEndFrame();
  f.roll.setCurrentEditorTool(EditorTool::Formant);

  for (float pps : {20.0f, 40.0f}) {
    f.roll.setPixelsPerSemitone(pps);
    f.roll.setScrollY(f.noteY() - 120.0f);
    f.roll.resized();

    f.note().setFormantShift(0.0f);
    const auto box0 = f.roll.getFormantHandleBounds(f.note());
    const float bodyCentre =
        (MAX_MIDI_NOTE - f.note().getAdjustedMidiNote()) * pps + pps * 0.5f;
    CHECK(near(box0.getCentreY(), bodyCentre, 1.0e-3f));
    CHECK(box0.getHeight() > 0.0f);
    // 0.3.9: the strip is 16 px tall.
    CHECK(near(box0.getHeight(), 16.0f));
    CHECK(near(box0.getWidth(),
               static_cast<float>(framesToSeconds(f.note().getEndFrame() -
                                                  f.note().getStartFrame()) *
                                  f.roll.getPixelsPerSecond()),
               0.5f));
    saveRollSnapshot(
        f.roll, "formant-" + juce::String(static_cast<int>(pps)) + "-0.png");

    f.note().setFormantShift(1.0f);
    const auto boxUp = f.roll.getFormantHandleBounds(f.note());
    CHECK(near(boxUp.getCentreY(), box0.getCentreY() - pps, 1.0e-3f));
    saveRollSnapshot(
        f.roll, "formant-" + juce::String(static_cast<int>(pps)) + "-p1.png");

    f.note().setFormantShift(-1.0f);
    const auto boxDown = f.roll.getFormantHandleBounds(f.note());
    CHECK(near(boxDown.getCentreY(), box0.getCentreY() + pps, 1.0e-3f));
    saveRollSnapshot(
        f.roll, "formant-" + juce::String(static_cast<int>(pps)) + "-m1.png");

    // Gesto a este zoom: una fila = un semitono, y el inspector coincide.
    f.note().setFormantShift(0.0f);
    const auto handle = f.roll.getFormantHandleBounds(f.note());
    CHECK(f.roll.beginParamGestureAt(handle.getCentreX(),
                                     handle.getCentreY()));
    f.roll.updateParamGestureAt(handle.getCentreY() - pps);
    CHECK(near(f.note().getFormantShift(), 1.0f));
    f.roll.endParamGesture();
    CHECK(near(f.inspectorValue(Param::Formant), 1.0f));
    f.history.undo();
    CHECK(near(f.note().getFormantShift(), 0.0f));
    f.history.redo();
    CHECK(near(f.note().getFormantShift(), 1.0f));
    f.note().setFormantShift(0.0f);
  }

  CHECK(near(f.note().getMidiNote(), midiBefore));
  CHECK(f.note().getStartFrame() == startBefore);
  CHECK(f.note().getEndFrame() == endBefore);

  std::printf("formante: una fila = un semitono, handle de ancho de nota, "
              "0/+1/-1 en dos zooms\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  formantDragKeepsPitchAndTime();
  formantHandleUsesPianoRollScale();
  formantHandleGrabsOutsideBody();
  amplitudeRangeAndOwnLevel();
  modulationSharesV1Scale();
  tiltKeepsTheCentre();
  mousePathDrivesTheSameGesture();
  std::printf("ParamToolsTests passed\n");
  return 0;
}
