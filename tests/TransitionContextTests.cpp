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
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <array>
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

Project makeChain(const std::array<float, 3> &midis = {60.0f, 62.0f, 64.0f}) {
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
  audio.basePitch.assign(360, 0.0f);
  audio.deltaPitch.assign(360, 0.0f);
  const int starts[3] = {40, 140, 240};
  const int ends[3] = {140, 240, 340};
  for (int i = 0; i < 3; ++i) {
    project.addNote(makeNote(starts[i], ends[i], midis[i]));
    for (int f = starts[i]; f < ends[i]; ++f)
      audio.basePitch[static_cast<size_t>(f)] = midis[i];
  }
  return project;
}

bool near(float a, float b, float tol = 1.0e-3f) {
  return std::abs(a - b) <= tol;
}

struct Fixture {
  Project project;
  PianoRollComponent roll;
  PitchUndoManager history;
  explicit Fixture(bool descending = false) {
    project = makeChain(descending ? std::array<float, 3>{64.0f, 62.0f, 60.0f}
                                   : std::array<float, 3>{60.0f, 62.0f, 64.0f});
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
  juce::Point<float> joinPoint(int i) {
    const auto path = roll.getTransitionJoinPathForTest(i);
    if (path.isEmpty())
      return {joinX(i), joinY(i)};
    return path.getPointAlongPath(path.getLength() * 0.5f);
  }
};

void connectorsExistForContiguousJoins() {
  Fixture f;
  CHECK(f.roll.getEditableJoinCountForTest() == 2);

  // Misma geometria para pintar y detectar.
  const auto left = *f.roll.getInspectorValue(
      PianoRollComponent::InspectorParam::Transition);
  juce::ignoreUnused(left);

  const auto p0 = f.joinPoint(0);
  const auto p1 = f.joinPoint(1);
  CHECK(!f.roll.getTransitionJoinPathForTest(0).isEmpty());
  CHECK(f.roll.findTransitionJoinAtForTest(p0.x, p0.y) == 0);
  CHECK(f.roll.findTransitionJoinAtForTest(p1.x, p1.y) == 1);
  // Lejos de los conectores no hay union.
  CHECK(f.roll.findTransitionJoinAtForTest(p0.x + 120.0f, p0.y) == -1);

  // Un hueco rompe la continuidad: ya no es union editable.
  f.note(1).setStartFrame(f.note(1).getStartFrame() + 20);
  CHECK(f.roll.getEditableJoinCountForTest() == 1);
  CHECK(f.roll.getTransitionJoinPathForTest(0).isEmpty());
  CHECK(f.roll.findTransitionJoinAtForTest(f.joinX(0), f.joinY(0)) == -1);
  const auto p1b = f.joinPoint(1);
  CHECK(f.roll.findTransitionJoinAtForTest(p1b.x, p1b.y) == 1);

  std::printf("uniones: solo contiguas, una geometria\n");
}

void hoverDoesNotEdit() {
  Fixture f;
  const auto p0 = f.joinPoint(0);
  f.roll.setTransitionJoinHover(p0.x, p0.y);
  CHECK(f.roll.getHoveredTransitionJoin() == 0);
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(!f.history.canUndo());

  f.roll.setTransitionJoinHover(p0.x + 200.0f, p0.y);
  CHECK(f.roll.getHoveredTransitionJoin() == -1);
  CHECK(f.note(0).getTransitionOutMs() == 0);

  std::printf("hover: activa el conector sin editar\n");
}

void dragAndSliderShareTheValue() {
  Fixture f;

  // Se puede tomar desde 0 ms.
  CHECK(f.note(0).getTransitionOutMs() == 0);
  auto p0 = f.joinPoint(0);
  CHECK(f.roll.beginTransitionJoinGestureAt(p0.x, p0.y));
  CHECK(f.roll.isTransitionJoinDragActive());
  f.roll.updateTransitionJoinGestureAt(p0.x + 80.0f); // 80 px = 80 ms
  CHECK(f.note(0).getTransitionOutMs() == 80);
  const auto inspectorAfterDrag =
      f.roll.getInspectorValue(PianoRollComponent::InspectorParam::Transition);
  CHECK(inspectorAfterDrag.has_value() && near(*inspectorAfterDrag, 80.0f));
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
  p0 = f.joinPoint(0);
  f.roll.beginTransitionJoinGestureAt(p0.x, p0.y);
  f.roll.updateTransitionJoinGestureAt(p0.x + 30.0f);
  CHECK(f.note(0).getTransitionOutMs() == 150);
  f.roll.endTransitionJoinGesture();
  CHECK(f.note(1).getTransitionOutMs() == 0);

  std::printf("transicion: gesto = deslizador, vecina intacta, undo/redo\n");
}

void editUsesNewMixAndClearingDropsIt() {
  Fixture f;
  f.note(0).setSelected(true);
  f.roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  f.roll.setInspectorEditValue(80.0f);
  f.roll.endInspectorEdit();
  CHECK(f.note(0).getTransitionOutMs() == 80);
  CHECK(near(f.note(0).getTransitionMix(), Note::kNewTransitionBlendShare));
  CHECK(near(f.note(0).getTransitionMix(), 0.65f));

  f.roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  f.roll.setInspectorEditValue(0.0f);
  f.roll.endInspectorEdit();
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(f.note(0).getTransitionMix() == 0.0f);

  f.history.undo();
  CHECK(f.note(0).getTransitionOutMs() == 80);
  CHECK(near(f.note(0).getTransitionMix(), 0.65f));
  f.history.redo();
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(f.note(0).getTransitionMix() == 0.0f);

  // Reapertura: ambos valores vuelven juntos.
  f.note(0).setTransitionOutMs(80);
  f.note(0).setTransitionMix(0.65f);
  const auto json = ProjectSerializer::toJson(f.project);
  Project reopened;
  CHECK(ProjectSerializer::fromJson(reopened, json));
  CHECK(reopened.getNotes().front().getTransitionOutMs() == 80);
  CHECK(near(reopened.getNotes().front().getTransitionMix(), 0.65f));

  std::printf("transicion: editar usa 0.65, limpiar borra la mezcla, "
              "undo/redo y reapertura\n");
}

void outsideTheConnectorKeepsPitch() {
  Fixture f;
  const auto p0 = f.joinPoint(0);
  CHECK(!f.roll.beginTransitionJoinGestureAt(p0.x + 100.0f, p0.y));
  CHECK(!f.roll.isTransitionJoinDragActive());
  CHECK(!f.history.canUndo());

  // Con la herramienta Curva de nodos el conector no se toma.
  f.roll.setCurrentEditorTool(EditorTool::CurveNodes);
  CHECK(!f.roll.beginTransitionJoinGestureAt(f.joinX(0), f.joinY(0)));

  std::printf("fuera del conector: gesto normal, sin edicion\n");
}

void singleJoinWithMultiSelectionAndRegions() {
  Fixture f;
  f.note(0).setSelected(true);
  f.note(1).setSelected(true);
  f.note(2).setSelected(true);
  const auto p0 = f.joinPoint(0);
  CHECK(f.roll.beginTransitionJoinGestureAt(p0.x, p0.y));
  f.roll.updateTransitionJoinGestureAt(p0.x + 50.0f);
  f.roll.endTransitionJoinGesture();
  CHECK(f.note(0).getTransitionOutMs() == 50);
  CHECK(f.note(1).getTransitionOutMs() == 0);
  CHECK(f.note(2).getTransitionOutMs() == 0);

  // Dos regiones distintas: la union entre ellas no es editable.
  Fixture g;
  g.project.getAudioData().segmentChunkRanges = {{0, 200}, {200, 360}};
  CHECK(g.roll.getEditableJoinCountForTest() == 1);
  CHECK(g.roll.getTransitionJoinPathForTest(1).isEmpty());

  std::printf("transicion: una union con multiseleccion y sin cruzar regiones\n");
}

void pathReflectsDurationAndDirection() {
  Fixture f;
  const auto p0 = f.roll.getTransitionJoinPathForTest(0);
  CHECK(!p0.isEmpty());
  const float width0 = p0.getBounds().getWidth();
  const auto mid0 = p0.getPointAlongPath(p0.getLength() * 0.5f);
  CHECK(f.roll.findTransitionJoinAtForTest(mid0.x, mid0.y) == 0);

  f.note(0).setTransitionOutMs(200);
  const auto p200 = f.roll.getTransitionJoinPathForTest(0);
  CHECK(p200.getBounds().getWidth() > width0 + 5.0f);
  const auto upStart = p200.getPointAlongPath(0.0f);
  const auto upEnd = p200.getPointAlongPath(p200.getLength());
  CHECK(upStart.y > upEnd.y + 2.0f); // ascendente: 60 esta mas abajo

  Fixture d(true);
  d.note(0).setTransitionOutMs(200);
  const auto down = d.roll.getTransitionJoinPathForTest(0);
  const auto downStart = down.getPointAlongPath(0.0f);
  const auto downEnd = down.getPointAlongPath(down.getLength());
  CHECK(downStart.y < downEnd.y - 2.0f); // descendente

  std::printf("transicion: extension por ms y anclas ascendente/descendente\n");
}

void saveRollSnapshot(PianoRollComponent &roll, const juce::String &name) {
  const auto image =
      roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
  auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("opencode")
                 .getChildFile("v4");
  dir.createDirectory();
  auto file = dir.getChildFile(name);
  file.deleteFile();
  juce::FileOutputStream stream(file);
  if (stream.openedOk())
    juce::PNGImageFormat().writeImageToStream(image, stream);
}

float visibleCurveYAtX(const Project &project,
                       const PianoRollComponent &roll, float x) {
  const float ppsX = roll.getPixelsPerSecond();
  const float ppsY = roll.getPixelsPerSemitone();
  const int frame = secondsToFrames(x / ppsX);
  const auto &audio = project.getAudioData();
  float midi = 0.0f;
  if (frame >= 0 && frame < static_cast<int>(audio.basePitch.size()) &&
      frame < static_cast<int>(audio.deltaPitch.size())) {
    const float base = audio.basePitch[static_cast<size_t>(frame)];
    if (base > 0.0f)
      midi = base + audio.deltaPitch[static_cast<size_t>(frame)] +
             project.getGlobalPitchOffset();
  }
  return (MAX_MIDI_NOTE - midi) * ppsY + ppsY * 0.5f;
}

void makeContourMoveInsideNotes(Project &project) {
  auto &audio = project.getAudioData();
  for (int frame = 40; frame < 340; ++frame) {
    if (frame < 140)
      audio.deltaPitch[static_cast<size_t>(frame)] = (frame - 100) * 0.2f;
    else if (frame < 240)
      audio.deltaPitch[static_cast<size_t>(frame)] = -(frame - 140) * 0.2f;
    else
      audio.deltaPitch[static_cast<size_t>(frame)] = (frame - 240) * 0.15f;
  }
}

void endpointsFollowTheVisibleContour() {
  for (int direction = 0; direction < 2; ++direction) {
    Fixture f(direction == 1);
    makeContourMoveInsideNotes(f.project);
    f.note(0).setTransitionOutMs(200);

    for (float pps : {250.0f, 350.0f, 500.0f}) {
      f.roll.setPixelsPerSecond(pps);
      f.roll.resized();
      const auto path = f.roll.getTransitionJoinPathForTest(0);
      CHECK(!path.isEmpty());
      const auto start = path.getPointAlongPath(0.0f);
      const auto end = path.getPointAlongPath(path.getLength());
      const float expectedStart = visibleCurveYAtX(f.project, f.roll, start.x);
      const float expectedEnd = visibleCurveYAtX(f.project, f.roll, end.x);
      CHECK(near(start.y, expectedStart, 1.0f));
      CHECK(near(end.y, expectedEnd, 1.0f));

      // Lo que se pinta es lo que recibe el raton.
      const auto mid = path.getPointAlongPath(path.getLength() * 0.5f);
      CHECK(f.roll.findTransitionJoinAtForTest(mid.x, mid.y) == 0);

      f.roll.setScrollY(f.joinPoint(0).y - 200.0f);
      f.roll.resized();
      saveRollSnapshot(
          f.roll, juce::String("transition-contour-") +
                      (direction == 0 ? "asc" : "desc") + "-" +
                      juce::String(static_cast<int>(pps)) + ".png");
    }
  }
  std::printf("transicion: extremos sobre el contorno visible, subida, "
              "bajada y tres zooms\n");
}

void retimedAndShortNotesKeepTheAnchors() {
  // Una nota retimeada mueve la union: el ancla debe tomar la altura en la
  // nueva X, no en el frame viejo.
  Fixture f;
  makeContourMoveInsideNotes(f.project);
  f.note(0).setEndFrame(190);
  f.note(1).setStartFrame(190);
  f.note(1).setEndFrame(330);
  f.note(2).setStartFrame(330);
  f.note(0).setTransitionOutMs(200);
  f.roll.setPixelsPerSecond(100.0f);
  f.roll.resized();
  auto path = f.roll.getTransitionJoinPathForTest(0);
  CHECK(!path.isEmpty());
  auto start = path.getPointAlongPath(0.0f);
  auto end = path.getPointAlongPath(path.getLength());
  CHECK(near(start.y, visibleCurveYAtX(f.project, f.roll, start.x), 1.0f));
  CHECK(near(end.y, visibleCurveYAtX(f.project, f.roll, end.x), 1.0f));
  f.roll.setScrollY(f.joinPoint(0).y - 200.0f);
  f.roll.resized();
  saveRollSnapshot(f.roll, "transition-retime-100.png");

  // Notas cortas con saltos de altura: el conector se recorta a la nota y
  // sigue anclado al contorno en cada extremo.
  Fixture g;
  g.note(0).setEndFrame(90);
  g.note(1).setStartFrame(90);
  g.note(1).setEndFrame(140);
  g.note(2).setStartFrame(140);
  g.note(2).setEndFrame(240);
  auto &audio = g.project.getAudioData();
  for (int frame = 40; frame < 240; ++frame) {
    const float base = frame < 90 ? 60.0f : (frame < 140 ? 67.0f : 72.0f);
    audio.basePitch[static_cast<size_t>(frame)] = base;
    audio.deltaPitch[static_cast<size_t>(frame)] =
        frame < 90 ? (frame - 40) * 0.1f : 0.0f;
  }
  g.note(0).setTransitionOutMs(200);
  g.roll.setPixelsPerSecond(200.0f);
  g.roll.resized();
  path = g.roll.getTransitionJoinPathForTest(0);
  CHECK(!path.isEmpty());
  start = path.getPointAlongPath(0.0f);
  end = path.getPointAlongPath(path.getLength());
  CHECK(near(start.y, visibleCurveYAtX(g.project, g.roll, start.x), 1.0f));
  CHECK(near(end.y, visibleCurveYAtX(g.project, g.roll, end.x), 1.0f));
  const auto mid = path.getPointAlongPath(path.getLength() * 0.5f);
  CHECK(g.roll.findTransitionJoinAtForTest(mid.x, mid.y) == 0);
  g.roll.setScrollY(g.joinPoint(0).y - 200.0f);
  g.roll.resized();
  saveRollSnapshot(g.roll, "transition-short-jumps-200.png");

  std::printf("transicion: nota retimeada y notas cortas con saltos, anclas "
              "en el contorno\n");
}

void transitionCapIsSingleAndSurvives() {
  constexpr int kCap = 350;
  CHECK(Note::kMaxTransitionOutMs == kCap);
  Fixture f;

  // Modelo: un unico maximo, tambien para valores ya guardados fuera.
  f.note(0).setTransitionOutMs(500);
  CHECK(f.note(0).getTransitionOutMs() == kCap);
  f.note(0).setTransitionOutMs(kCap);
  CHECK(f.note(0).getTransitionOutMs() == kCap);
  f.note(0).setTransitionOutMs(0);

  // Inspector: el gesto llega al maximo y undo/redo lo conservan.
  f.note(0).setSelected(true);
  f.roll.setCurrentEditorTool(EditorTool::Pitch);
  f.roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  f.roll.setInspectorEditValue(500.0f);
  f.roll.endInspectorEdit();
  CHECK(f.note(0).getTransitionOutMs() == kCap);
  const auto inspector =
      f.roll.getInspectorValue(PianoRollComponent::InspectorParam::Transition);
  CHECK(inspector.has_value() && near(*inspector, static_cast<float>(kCap)));
  CHECK(f.history.undo());
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(f.history.redo());
  CHECK(f.note(0).getTransitionOutMs() == kCap);

  // Arrastre contextual: tambien llega al maximo y deja un undo.
  f.note(0).setTransitionOutMs(0);
  const auto p0 = f.joinPoint(0);
  CHECK(f.roll.beginTransitionJoinGestureAt(p0.x, p0.y));
  f.roll.updateTransitionJoinGestureAt(p0.x + 400.0f);
  CHECK(f.note(0).getTransitionOutMs() == kCap);
  f.roll.endTransitionJoinGesture();
  CHECK(f.note(1).getTransitionOutMs() == 0);
  CHECK(f.history.undo());
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(f.history.redo());
  CHECK(f.note(0).getTransitionOutMs() == kCap);

  // Geometria: 350 extiende el conector respecto a 250 y el modelo no pasa
  // del mismo techo.
  f.note(0).setTransitionOutMs(250);
  const float width250 = f.roll.getTransitionJoinPathForTest(0)
                             .getBounds().getWidth();
  f.note(0).setTransitionOutMs(kCap);
  const float width350 = f.roll.getTransitionJoinPathForTest(0)
                             .getBounds().getWidth();
  CHECK(width350 > width250 + 10.0f);
  f.note(0).setTransitionOutMs(999);
  CHECK(f.note(0).getTransitionOutMs() == kCap);
  CHECK(near(f.roll.getTransitionJoinPathForTest(0).getBounds().getWidth(),
             width350, 0.01f));

  // Reapertura: 350 vuelve intacto.
  f.note(0).setTransitionOutMs(kCap);
  const auto json = ProjectSerializer::toJson(f.project);
  Project reopened;
  CHECK(ProjectSerializer::fromJson(reopened, json));
  CHECK(reopened.getNotes().front().getTransitionOutMs() == kCap);

  std::printf("V5: inspector y arrastre llegan a 350 ms, undo/redo y "
              "reapertura\n");
}

void transitionVisualEvidence() {
  for (int direction = 0; direction < 2; ++direction) {
    Fixture f(direction == 1);
    f.roll.setCurrentEditorTool(EditorTool::Pitch);
    f.note(0).setSelected(true);
    f.roll.setScrollY(f.joinPoint(0).y - 200.0f);
    f.roll.resized();
    for (int ms : {0, 80, 160}) {
      f.note(0).setTransitionOutMs(ms);
      saveRollSnapshot(
          f.roll, juce::String("transition-") +
                      (direction == 0 ? "asc" : "desc") + "-" +
                      juce::String(ms) + ".png");
    }
  }
  std::printf("transicion: capturas 0/80/160 ascendente y descendente\n");
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  connectorsExistForContiguousJoins();
  hoverDoesNotEdit();
  dragAndSliderShareTheValue();
  outsideTheConnectorKeepsPitch();
  editUsesNewMixAndClearingDropsIt();
  singleJoinWithMultiSelectionAndRegions();
  pathReflectsDurationAndDirection();
  endpointsFollowTheVisibleContour();
  retimedAndShortNotesKeepTheAnchors();
  transitionCapIsSingleAndSurvives();
  transitionVisualEvidence();
  std::printf("TransitionContextTests passed\n");
  return 0;
}
