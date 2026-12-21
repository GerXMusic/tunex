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
#include "../Source/Models/DocumentNoteIndex.h"
#include "../Source/Models/DocumentNoteSelection.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/RegionPreview.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "TestAssert.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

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
  // 0.3.9: 80 px arriba = 80 % = 280 ms (100 % = 350 ms).
  f.roll.updateTransitionJoinGestureAt(p0.y - 80.0f);
  CHECK(f.note(0).getTransitionOutMs() == 280);
  const auto inspectorAfterDrag =
      f.roll.getInspectorValue(PianoRollComponent::InspectorParam::Transition);
  CHECK(inspectorAfterDrag.has_value() && near(*inspectorAfterDrag, 80.0f));
  f.roll.endTransitionJoinGesture();
  CHECK(!f.roll.isTransitionJoinDragActive());

  CHECK(f.history.canUndo());
  f.history.undo();
  CHECK(f.note(0).getTransitionOutMs() == 0);
  f.history.redo();
  CHECK(f.note(0).getTransitionOutMs() == 280);

  // Union vecina intacta.
  CHECK(f.note(1).getTransitionOutMs() == 0);

  // El deslizador escribe el mismo valor, y el gesto parte de el.
  f.note(0).setSelected(true);
  f.roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  f.roll.setInspectorEditValue(40.0f); // 40 % = 140 ms
  f.roll.endInspectorEdit();
  CHECK(f.note(0).getTransitionOutMs() == 140);
  p0 = f.joinPoint(0);
  f.roll.beginTransitionJoinGestureAt(p0.x, p0.y);
  f.roll.updateTransitionJoinGestureAt(p0.y - 30.0f); // 40 + 30 = 70 %
  CHECK(f.note(0).getTransitionOutMs() == 245);
  f.roll.endTransitionJoinGesture();
  CHECK(f.note(1).getTransitionOutMs() == 0);

  std::printf("transicion: gesto = deslizador, vecina intacta, undo/redo\n");
}

void editUsesNewMixAndClearingDropsIt() {
  Fixture f;
  f.note(0).setSelected(true);
  f.roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  f.roll.setInspectorEditValue(80.0f); // 80 % = 280 ms
  f.roll.endInspectorEdit();
  CHECK(f.note(0).getTransitionOutMs() == 280);
  CHECK(near(f.note(0).getTransitionMix(), Note::kNewTransitionBlendShare));
  CHECK(near(f.note(0).getTransitionMix(), 0.65f));

  f.roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  f.roll.setInspectorEditValue(0.0f);
  f.roll.endInspectorEdit();
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(f.note(0).getTransitionMix() == 0.0f);

  f.history.undo();
  CHECK(f.note(0).getTransitionOutMs() == 280);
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
  f.roll.updateTransitionJoinGestureAt(p0.y - 50.0f); // 50 % = 175 ms
  f.roll.endTransitionJoinGesture();
  CHECK(f.note(0).getTransitionOutMs() == 175);
  // 0.5.20: with all three notes selected, every selected note with a valid
  // outgoing join receives the same percentage. The last note has no
  // outgoing join and stays untouched.
  CHECK(f.note(1).getTransitionOutMs() == 175);
  CHECK(f.note(2).getTransitionOutMs() == 0);

  // Dos regiones distintas: la union entre ellas no es editable.
  Fixture g;
  g.project.getAudioData().segmentChunkRanges = {{0, 200}, {200, 360}};
  CHECK(g.roll.getEditableJoinCountForTest() == 1);
  CHECK(g.roll.getTransitionJoinPathForTest(1).isEmpty());

  std::printf("transicion: una union con multiseleccion y sin cruzar regiones\n");
}

Project makeVariableChain() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  juce::AudioBuffer<float> buffer(1, 800 * HOP_SIZE);
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(800, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(800, 0.0f);
  audio.voicedMask.assign(800, false);
  audio.f0.assign(800, 261.6f);
  audio.basePitch.assign(800, 0.0f);
  audio.deltaPitch.assign(800, 0.0f);
  audio.baseF0.assign(800, 0.0f);
  const int starts[4] = {20, 100, 340, 400};
  const int ends[4] = {100, 340, 400, 620};
  const float midis[4] = {60.0f, 62.0f, 64.0f, 65.0f};
  for (int i = 0; i < 4; ++i) {
    project.addNote(makeNote(starts[i], ends[i], midis[i]));
    for (int f = starts[i]; f < ends[i]; ++f)
      audio.basePitch[static_cast<size_t>(f)] = midis[i];
  }
  return project;
}

void mixedValuesMultiSelectionClickUndoAndEdges() {
  // Mixed starting values, partial selection, different note durations.
  {
    Project project = makeVariableChain();
    PianoRollComponent roll;
    PitchUndoManager history;
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.setCurrentEditorTool(EditorTool::Pitch);
    auto &notes = project.getNotes();
    notes[0].setTransitionOutMs(70);   // 20 %
    notes[1].setTransitionOutMs(280);  // 80 %, unselected left of join 1->2
    notes[2].setTransitionOutMs(140);  // 40 %
    notes[3].setTransitionOutMs(210);  // 60 %, no outgoing join
    notes[0].setSelected(true);
    notes[2].setSelected(true);
    notes[3].setSelected(true);

    // Click without dragging: no edit, no undo step.
    const auto path = roll.getTransitionJoinPathForTest(0);
    const auto grip = path.getPointAlongPath(path.getLength() * 0.5f);
    CHECK(roll.beginTransitionJoinGestureAt(grip.x, grip.y));
    CHECK(notes[0].isSelected() && notes[2].isSelected() &&
          notes[3].isSelected());
    CHECK(notes[0].getTransitionOutMs() == 70);
    roll.endTransitionJoinGesture();
    CHECK(notes[0].getTransitionOutMs() == 70);
    CHECK(notes[2].getTransitionOutMs() == 140);
    CHECK(!history.canUndo());

    // Drag from the connector's own 20 % to 50 % (+30 px): every selected
    // valid outgoing join becomes 175 ms. The right note of each join can be
    // outside the selection and still gets marked for the smoothed render.
    CHECK(roll.beginTransitionJoinGestureAt(grip.x, grip.y));
    roll.updateTransitionJoinGestureAt(grip.y - 30.0f);
    CHECK(notes[0].getTransitionOutMs() == 175);
    CHECK(notes[2].getTransitionOutMs() == 175);
    CHECK(notes[1].getTransitionOutMs() == 280);
    CHECK(notes[3].getTransitionOutMs() == 210);
    CHECK(notes[1].isSynthDirty()); // unselected right side of 0->1
    CHECK(notes[3].isSynthDirty()); // right side of 2->3
    roll.endTransitionJoinGesture();
    CHECK(notes[0].getTransitionOutMs() == 175);
    CHECK(notes[2].getTransitionOutMs() == 175);
    CHECK(near(notes[0].getTransitionMix(), Note::kNewTransitionBlendShare));
    CHECK(near(notes[2].getTransitionMix(), Note::kNewTransitionBlendShare));
    // One gesture = one undo; the unselected right note values stay.
    CHECK(history.undo());
    CHECK(notes[0].getTransitionOutMs() == 70);
    CHECK(notes[2].getTransitionOutMs() == 140);
    CHECK(notes[1].getTransitionOutMs() == 280);
    CHECK(notes[3].getTransitionOutMs() == 210);
    CHECK(notes[0].getTransitionMix() == 0.0f);
    CHECK(notes[2].getTransitionMix() == 0.0f);
    CHECK(!history.canUndo());
    CHECK(history.redo());
    CHECK(notes[0].getTransitionOutMs() == 175);
    CHECK(notes[2].getTransitionOutMs() == 175);
  }

  // Grabbing a connector whose left note is outside the selection edits only
  // that join and selects that note.
  {
    Project project = makeVariableChain();
    PianoRollComponent roll;
    PitchUndoManager history;
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.setCurrentEditorTool(EditorTool::Pitch);
    auto &notes = project.getNotes();
    notes[0].setTransitionOutMs(70);
    notes[2].setTransitionOutMs(140);
    notes[2].setSelected(true);
    const auto path = roll.getTransitionJoinPathForTest(0);
    const auto grip = path.getPointAlongPath(path.getLength() * 0.5f);
    CHECK(roll.beginTransitionJoinGestureAt(grip.x, grip.y));
    CHECK(notes[0].isSelected() && !notes[2].isSelected());
    roll.updateTransitionJoinGestureAt(grip.y - 30.0f);
    roll.endTransitionJoinGesture();
    CHECK(notes[0].getTransitionOutMs() == 175);
    CHECK(notes[2].getTransitionOutMs() == 140);
    CHECK(history.undo());
    CHECK(notes[0].getTransitionOutMs() == 70);
    CHECK(notes[2].getTransitionOutMs() == 140);
  }

  // Invalid edges: a region boundary leaves the crossing join out; the note
  // without an outgoing join keeps its value.
  {
    Project project = makeVariableChain();
    project.getAudioData().segmentChunkRanges = {{0, 300}, {300, 800}};
    PianoRollComponent roll;
    PitchUndoManager history;
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.setCurrentEditorTool(EditorTool::Pitch);
    auto &notes = project.getNotes();
    notes[0].setTransitionOutMs(70);
    notes[1].setTransitionOutMs(280);
    notes[2].setTransitionOutMs(140);
    for (auto &note : notes)
      note.setSelected(true);
    // Join 0 (20->100) is inside region 0; join 1 (100->340) crosses into
    // region 1 at frame 300 and is not editable; join 2 (340->400) is inside
    // region 1 and is targetable.
    CHECK(roll.getEditableJoinCountForTest() == 2);
    const auto path = roll.getTransitionJoinPathForTest(0);
    const auto grip = path.getPointAlongPath(path.getLength() * 0.5f);
    CHECK(roll.beginTransitionJoinGestureAt(grip.x, grip.y));
    roll.updateTransitionJoinGestureAt(grip.y - 30.0f);
    roll.endTransitionJoinGesture();
    CHECK(notes[0].getTransitionOutMs() == 175);
    CHECK(notes[1].getTransitionOutMs() == 280);
    CHECK(notes[2].getTransitionOutMs() == 175);
    CHECK(notes[3].getTransitionOutMs() == 0);
  }

  std::printf("0.5.20: multiseleccion, valores mezclados, clic sin editar, "
              "undo y bordes invalidos\n");
}

void multiItemTransitionBatchAndRender() {
  Project p0 = makeVariableChain();
  Project p1 = makeVariableChain();
  auto &n0 = p0.getNotes();
  auto &n1 = p1.getNotes();
  n0[0].setTransitionOutMs(70);
  n0[1].setTransitionOutMs(280);
  n0[2].setTransitionOutMs(140);
  n0[3].setTransitionOutMs(210);
  n1[0].setTransitionOutMs(70);
  n1[1].setTransitionOutMs(280);
  n1[2].setTransitionOutMs(140);
  n1[3].setTransitionOutMs(210);

  std::vector<DocumentNoteRegionSpec> specs;
  DocumentNoteRegionSpec s0;
  s0.key = "it0"; s0.name = "it0"; s0.modificationKey = "modA";
  s0.sourceKey = "a.wav"; s0.hostStartSeconds = 0.0;
  s0.hostEndSeconds = 20.0; s0.sourceStartSeconds = 0.0;
  s0.sourceEndSeconds = 20.0; s0.project = &p0;
  DocumentNoteRegionSpec s1 = s0;
  s1.key = "it1"; s1.name = "it1"; s1.modificationKey = "modB";
  s1.sourceKey = "b.wav"; s1.hostStartSeconds = 20.0;
  s1.hostEndSeconds = 40.0; s1.project = &p1;
  specs.push_back(s0);
  specs.push_back(s1);
  auto index = buildDocumentNoteIndex("track", specs);
  auto selection = std::make_shared<DocumentNoteSelection>();
  selection->selectAll(*index);

  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(900, 420);
  roll.setProject(&p0);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(true);
  roll.setDocumentNoteContext(index, selection);
  roll.resized();
  roll.setCurrentEditorTool(EditorTool::Pitch);

  int p0Renders = 0;
  int p1Renders = 0;
  roll.onPitchEditFinished = [&]() { ++p0Renders; };
  roll.getTrackEditTargets = [&]()
  {
    std::vector<TrackPitchMacroTarget> targets;
    TrackPitchMacroTarget a;
    a.project = &p0;
    a.isValid = [] { return true; };
    a.onChanged = [&](bool) { ++p0Renders; };
    targets.push_back(a);
    TrackPitchMacroTarget b;
    b.project = &p1;
    b.isValid = [] { return true; };
    b.onChanged = [&](bool) { ++p1Renders; };
    targets.push_back(b);
    return targets;
  };

  CHECK(selection->size() == 8);
  roll.beginInspectorEdit(PianoRollComponent::InspectorParam::Transition);
  roll.setInspectorEditValue(50.0f);
  roll.endInspectorEdit();
  CHECK(n0[0].getTransitionOutMs() == 175);
  CHECK(n0[1].getTransitionOutMs() == 175);
  CHECK(n0[2].getTransitionOutMs() == 175);
  CHECK(n0[3].getTransitionOutMs() == 210);
  CHECK(n1[0].getTransitionOutMs() == 175);
  CHECK(n1[1].getTransitionOutMs() == 175);
  CHECK(n1[2].getTransitionOutMs() == 175);
  CHECK(n1[3].getTransitionOutMs() == 210);
  CHECK(p0Renders == 1);
  CHECK(p1Renders == 1);
  CHECK(history.canUndo());
  CHECK(history.undo());
  CHECK(n0[0].getTransitionOutMs() == 70);
  CHECK(n0[1].getTransitionOutMs() == 280);
  CHECK(n0[2].getTransitionOutMs() == 140);
  CHECK(n1[0].getTransitionOutMs() == 70);
  CHECK(n1[2].getTransitionOutMs() == 140);
  CHECK(!history.canUndo());
  CHECK(p0Renders == 2);
  CHECK(p1Renders == 2);
  CHECK(history.redo());
  CHECK(n0[0].getTransitionOutMs() == 175);
  CHECK(n1[0].getTransitionOutMs() == 175);
  std::printf("0.5.20: lote por proyecto dueno, undo unico y render por "
              "proyecto afectado\n");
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

float noteCentreY(const PianoRollComponent &roll, const Note &note) {
  const float ppsY = roll.getPixelsPerSemitone();
  return (MAX_MIDI_NOTE - note.getAdjustedMidiNote()) * ppsY + ppsY * 0.5f;
}

float noteMidX(const PianoRollComponent &roll, const Note &note) {
  return static_cast<float>(
      framesToSeconds((note.getStartFrame() + note.getEndFrame()) / 2) *
      roll.getPixelsPerSecond());
}

void endpointsSitOnNoteBodiesAndMidpoints() {
  for (int direction = 0; direction < 2; ++direction) {
    Fixture f(direction == 1);
    f.note(0).setTransitionOutMs(200);

    for (float pps : {250.0f, 350.0f, 500.0f}) {
      f.roll.setPixelsPerSecond(pps);
      f.roll.resized();
      const auto path = f.roll.getTransitionJoinPathForTest(0);
      CHECK(!path.isEmpty());
      const auto start = path.getPointAlongPath(0.0f);
      const auto end = path.getPointAlongPath(path.getLength());
      // Y: centro del cuerpo de cada nota, no la curva blanca.
      CHECK(near(start.y, noteCentreY(f.roll, f.note(0)), 0.5f));
      CHECK(near(end.y, noteCentreY(f.roll, f.note(1)), 0.5f));
      // X: nunca pasa de la mitad de la nota.
      const float leftMid = noteMidX(f.roll, f.note(0));
      const float rightMid = noteMidX(f.roll, f.note(1));
      const float joinX = f.joinX(0);
      CHECK(start.x >= leftMid - 0.5f && start.x <= joinX + 0.5f);
      CHECK(end.x >= joinX - 0.5f && end.x <= rightMid + 0.5f);

      // Lo que se pinta es lo que recibe el raton.
      const auto mid = path.getPointAlongPath(path.getLength() * 0.5f);
      CHECK(f.roll.findTransitionJoinAtForTest(mid.x, mid.y) == 0);

      f.roll.setScrollY(f.joinPoint(0).y - 200.0f);
      f.roll.resized();
      saveRollSnapshot(
          f.roll, juce::String("transition-mid-") +
                      (direction == 0 ? "asc" : "desc") + "-" +
                      juce::String(static_cast<int>(pps)) + ".png");
    }
  }
  std::printf("transicion: extremos en los cuerpos y topados en la mitad, "
              "subida, bajada y tres zooms\n");
}

void retimedAndShortNotesKeepTheAnchors() {
  // Una nota retimeada mueve la union; el conector sigue en los cuerpos y no
  // pasa de la mitad de cada nota.
  Fixture f;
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
  CHECK(near(start.y, noteCentreY(f.roll, f.note(0)), 0.5f));
  CHECK(near(end.y, noteCentreY(f.roll, f.note(1)), 0.5f));
  CHECK(start.x >= noteMidX(f.roll, f.note(0)) - 0.5f);
  CHECK(end.x <= noteMidX(f.roll, f.note(1)) + 0.5f);
  f.roll.setScrollY(f.joinPoint(0).y - 200.0f);
  f.roll.resized();
  saveRollSnapshot(f.roll, "transition-retime-100.png");

  // Notas cortas: 350 ms supera media nota, asi que los dos extremos quedan
  // exactamente en la mitad y siguen sobre los cuerpos.
  Fixture g;
  g.note(0).setStartFrame(100);
  g.note(0).setEndFrame(140);
  g.note(1).setStartFrame(140);
  g.note(1).setEndFrame(180);
  g.note(2).setStartFrame(180);
  g.note(2).setEndFrame(240);
  g.note(0).setTransitionOutMs(350);
  g.roll.setPixelsPerSecond(200.0f);
  g.roll.resized();
  path = g.roll.getTransitionJoinPathForTest(0);
  CHECK(!path.isEmpty());
  start = path.getPointAlongPath(0.0f);
  end = path.getPointAlongPath(path.getLength());
  CHECK(near(start.x, noteMidX(g.roll, g.note(0)), 0.5f));
  CHECK(near(end.x, noteMidX(g.roll, g.note(1)), 0.5f));
  CHECK(near(start.y, noteCentreY(g.roll, g.note(0)), 0.5f));
  CHECK(near(end.y, noteCentreY(g.roll, g.note(1)), 0.5f));
  const auto mid = path.getPointAlongPath(path.getLength() * 0.5f);
  CHECK(g.roll.findTransitionJoinAtForTest(mid.x, mid.y) == 0);
  g.roll.setScrollY(g.joinPoint(0).y - 200.0f);
  g.roll.resized();
  saveRollSnapshot(g.roll, "transition-short-mid-200.png");

  std::printf("transicion: retime y notas cortas, extremos en los cuerpos y "
              "topados en la mitad\n");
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
  // 0.3.9: the inspector exposes the 0..100 % control; 100 % is the 350 ms cap.
  CHECK(inspector.has_value() && near(*inspector, 100.0f));
  CHECK(f.history.undo());
  CHECK(f.note(0).getTransitionOutMs() == 0);
  CHECK(f.history.redo());
  CHECK(f.note(0).getTransitionOutMs() == kCap);

  // Arrastre contextual: tambien llega al maximo y deja un undo.
  f.note(0).setTransitionOutMs(0);
  const auto p0 = f.joinPoint(0);
  CHECK(f.roll.beginTransitionJoinGestureAt(p0.x, p0.y));
  f.roll.updateTransitionJoinGestureAt(p0.y - 400.0f);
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
  // 0.3.9: 90 % still grows; the cap is reached at 100 %, not before.
  f.note(0).setTransitionOutMs(315);
  const float width315 = f.roll.getTransitionJoinPathForTest(0)
                             .getBounds().getWidth();
  CHECK(width315 > width250 + 5.0f);
  CHECK(width315 < width350 - 5.0f);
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
    for (int ms : {0, 80, 160, 350}) {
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
  mixedValuesMultiSelectionClickUndoAndEdges();
  multiItemTransitionBatchAndRender();
  pathReflectsDurationAndDirection();
  endpointsSitOnNoteBodiesAndMidpoints();
  retimedAndShortNotesKeepTheAnchors();
  transitionCapIsSingleAndSurvives();
  transitionVisualEvidence();
  std::printf("TransitionContextTests passed\n");
  return 0;
}
