// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.5.20 V2 - Nivelar.
//
// Criteria written before measuring:
//   - Levels are 20*log10(sourceAmplitude)+volumeDb, one vote per valid note.
//   - With notes at -30 and -10 dBFS, 50 % both gives -25 and -15 dBFS in the
//     audio; Up only gives -25 and -10; Down only -30 and -15.
//   - Every 10..50 % preset moves by the same law from the current levels.
//   - Manual prior gain is part of the level; gain limits clamp the result.
//   - Unselected neighbours and invalid notes (gap, deleted, muted, silence,
//     brief unvoiced noise) stay untouched and out of the mean.
//   - One undo/redo, save/reopen, publication of inactive items and rejection
//     of a stale render are checked.

#include "../Source/Domain/NoteLeveling.h"
#include "../Source/Models/DocumentNoteIndex.h"
#include "../Source/Models/DocumentNoteSelection.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Audio/Render/RenderMergePolicy.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/RegionPreview.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

namespace {

constexpr int kSampleRate = SAMPLE_RATE;

bool near(float a, float b, float tol = 1.0e-3f) {
  return std::abs(a - b) <= tol;
}

float ampFromDb(float db) { return std::pow(10.0f, db / 20.0f); }

float dbFromAmp(float amp) {
  return amp > 0.0f ? 20.0f * std::log10(amp) : -200.0f;
}

struct Spec {
  int start = 0;
  int end = 0;
  float sourceDb = -20.0f;
  float volumeDb = 0.0f;
  bool silentWaveform = false;
};

Project makeProject(const std::vector<Spec>& specs, int totalFrames) {
  Project project;
  auto& audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  const int totalSamples = totalFrames * HOP_SIZE;
  audio.waveform.setSize(1, totalSamples);
  audio.originalWaveform.setSize(1, totalSamples);
  for (int i = 0; i < totalSamples; ++i) {
    audio.waveform.setSample(0, i, 0.0f);
    audio.originalWaveform.setSample(0, i, 0.0f);
  }
  audio.melSpectrogram.assign(static_cast<size_t>(totalFrames),
                              std::vector<float>(NUM_MELS, 0.0f));
  audio.denseF0.assign(static_cast<size_t>(totalFrames), 0.0f);
  audio.f0.assign(static_cast<size_t>(totalFrames), 0.0f);
  audio.voicedMask.assign(static_cast<size_t>(totalFrames), true);

  int index = 0;
  for (const auto& spec : specs) {
    Note note(spec.start, spec.end, 60.0f + static_cast<float>(index));
    note.setOriginalMidiNote(60.0f + static_cast<float>(index));
    note.setDeltaPitch(std::vector<float>(
        static_cast<size_t>(std::max(0, spec.end - spec.start)), 0.0f));
    note.setVolumeDb(spec.volumeDb);
    project.addNote(note);
    if (!spec.silentWaveform) {
      const float source = ampFromDb(spec.sourceDb);
      const float current = source * ampFromDb(spec.volumeDb);
      const int first = spec.start * HOP_SIZE;
      const int last = std::min(totalSamples, spec.end * HOP_SIZE);
      for (int s = first; s < last; ++s) {
        audio.originalWaveform.setSample(0, s, source);
        audio.waveform.setSample(0, s, current);
      }
    }
    ++index;
  }
  for (auto& note : project.getNotes())
    NoteAmplitude::update(note, audio);
  return project;
}

void selectOnly(Project& project, const std::vector<int>& indices) {
  project.deselectAllNotes();
  auto& notes = project.getNotes();
  for (int i : indices)
    if (i >= 0 && i < static_cast<int>(notes.size()))
      DocumentNoteSelection::setNoteSelected(
          project, notes[static_cast<size_t>(i)], true);
}

float audioLevelDb(const Project& project, int noteIndex) {
  const auto& note = project.getNotes()[static_cast<size_t>(noteIndex)];
  const auto& waveform = project.getAudioData().waveform;
  const int first = note.getStartFrame() * HOP_SIZE + HOP_SIZE;
  const int last = note.getEndFrame() * HOP_SIZE - HOP_SIZE;
  const int samples = std::max(0, last - first);
  if (samples <= 0 || waveform.getNumSamples() <= 0)
    return -200.0f;
  const float* data = waveform.getReadPointer(0);
  double sum = 0.0;
  for (int s = first; s < last && s < waveform.getNumSamples(); ++s)
    sum += static_cast<double>(data[s]) * static_cast<double>(data[s]);
  return dbFromAmp(static_cast<float>(std::sqrt(sum / samples)));
}

bool nearDb(float a, float b, float tol = 0.05f) {
  return std::abs(a - b) <= tol;
}

struct RollCase {
  PianoRollComponent roll;
  PitchUndoManager history;
  int amplitudeEvents = 0;
  int finishedEvents = 0;
  RollCase(Project& project) {
    roll.setSize(900, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.onAmplitudeEdited = [this] { ++amplitudeEvents; };
    roll.onPitchEditFinished = [this] { ++finishedEvents; };
  }
};

void presetsAndModesInAudio() {
  // 50 % both, Up only and Down only in audio.
  {
    Project project = makeProject({{0, 50, -30.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(near(project.getNotes()[0].getVolumeDb(), 5.0f));
    CHECK(near(project.getNotes()[1].getVolumeDb(), -5.0f));
    CHECK(nearDb(audioLevelDb(project, 0), -25.0f));
    CHECK(nearDb(audioLevelDb(project, 1), -15.0f));
    CHECK(f.history.getUndoName() == "Level Notes");
    f.history.undo();
    CHECK(near(project.getNotes()[0].getVolumeDb(), 0.0f));
    CHECK(near(project.getNotes()[1].getVolumeDb(), 0.0f));
    CHECK(nearDb(audioLevelDb(project, 0), -30.0f));
    CHECK(nearDb(audioLevelDb(project, 1), -10.0f));
    CHECK(f.history.canRedo());
    f.history.redo();
    CHECK(near(project.getNotes()[0].getVolumeDb(), 5.0f));
    CHECK(nearDb(audioLevelDb(project, 0), -25.0f));
  }
  {
    Project project = makeProject({{0, 50, -30.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Up));
    CHECK(near(project.getNotes()[0].getVolumeDb(), 5.0f));
    CHECK(near(project.getNotes()[1].getVolumeDb(), 0.0f));
    CHECK(nearDb(audioLevelDb(project, 0), -25.0f));
    CHECK(nearDb(audioLevelDb(project, 1), -10.0f));
  }
  {
    Project project = makeProject({{0, 50, -30.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Down));
    CHECK(near(project.getNotes()[0].getVolumeDb(), 0.0f));
    CHECK(near(project.getNotes()[1].getVolumeDb(), -5.0f));
    CHECK(nearDb(audioLevelDb(project, 0), -30.0f));
    CHECK(nearDb(audioLevelDb(project, 1), -15.0f));
  }

  // Five presets, both directions, measured from the current levels each time.
  for (const int percent : {10, 20, 30, 40, 50}) {
    Project project = makeProject({{0, 50, -30.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(percent, NoteLeveling::Mode::Both));
    const float move = static_cast<float>(percent) / 10.0f;
    CHECK(near(project.getNotes()[0].getVolumeDb(), move));
    CHECK(near(project.getNotes()[1].getVolumeDb(), -move));
    CHECK(nearDb(audioLevelDb(project, 0), -30.0f + move));
    CHECK(nearDb(audioLevelDb(project, 1), -10.0f - move));
  }
  std::printf("nivelar: presets 10..50 y control unilateral en audio OK\n");
}

void manualGainFadesNeighboursAndLimits() {
  // Manual prior gain +3 dB on the quiet note: level = source + volumeDb.
  {
    Project project = makeProject({{0, 50, -30.0f, 3.0f}, {50, 100, -10.0f, 0.0f}}, 100);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    // Levels -27 and -10, mean -18.5; deltas +4.25 and -4.25.
    CHECK(near(project.getNotes()[0].getVolumeDb(), 7.25f));
    CHECK(near(project.getNotes()[1].getVolumeDb(), -4.25f));
    CHECK(nearDb(audioLevelDb(project, 0), -22.75f));
    CHECK(nearDb(audioLevelDb(project, 1), -14.25f));
  }

  // Unselected neighbour outside the selection is untouched.
  {
    Project project = makeProject({{0, 50, -30.0f, 0.0f},
                                   {50, 100, -10.0f, 0.0f},
                                   {100, 150, -6.0f, 0.0f}}, 150);
    selectOnly(project, {0, 1});
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(near(project.getNotes()[0].getVolumeDb(), 5.0f));
    CHECK(near(project.getNotes()[1].getVolumeDb(), -5.0f));
    CHECK(near(project.getNotes()[2].getVolumeDb(), 0.0f));
    CHECK(nearDb(audioLevelDb(project, 2), -6.0f));
    // Empty selection in clip mode uses the active item: neighbour now joins.
    project.deselectAllNotes();
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(near(project.getNotes()[2].getVolumeDb(), 0.0f) == false);
  }

  // Fades stay configured; amplitude is scaled without touching the envelope.
  {
    Project project = makeProject({{0, 50, -30.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
    auto& n0 = project.getNotes()[0];
    n0.setFadeInFrames(6);
    n0.setFadeOutFrames(4);
    n0.setFadeInCurve(0.5f);
    n0.setFadeOutCurve(-0.3f);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(n0.getFadeInFrames() == 6);
    CHECK(n0.getFadeOutFrames() == 4);
    CHECK(near(n0.getFadeInCurve(), 0.5f));
    CHECK(near(n0.getFadeOutCurve(), -0.3f));
    CHECK(near(n0.getVolumeDb(), 5.0f));
  }

  // Gain limits: very quiet note clamps at +12 dB; loud note clamps at -24 dB.
  {
    Project project = makeProject({{0, 50, -80.0f, 0.0f}, {50, 100, -10.0f, -10.0f}}, 100);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(near(project.getNotes()[0].getVolumeDb(), NoteLeveling::kMaxVolumeDb));
    CHECK(near(project.getNotes()[1].getVolumeDb(), NoteLeveling::kMinVolumeDb));
    CHECK(nearDb(audioLevelDb(project, 0), -68.0f));
    CHECK(nearDb(audioLevelDb(project, 1), -34.0f));
  }
  std::printf("nivelar: ganancia previa, vecinos, fades y limites OK\n");
}

void invalidNotesAndNoOp() {
  // Only two valid notes; muted, deleted, gap, silent, rest and a one-frame
  // unvoiced noise burst are excluded from the mean and untouched.
  {
    Project project = makeProject(
        {{0, 50, -30.0f, 0.0f},     // valid
         {60, 110, -10.0f, 0.0f},   // muted
         {120, 170, -20.0f, 0.0f},  // deleted + rest
         {180, 230, -20.0f, 0.0f},  // gap
         {240, 290, -200.0f, 0.0f, true}, // silence
         {300, 301, -10.0f, 0.0f},  // brief unvoiced noise
         {310, 350, -20.0f, 0.0f},  // rest
         {370, 420, -10.0f, 0.0f}}, // valid
        450);
    auto& notes = project.getNotes();
    notes[1].setMuted(true);
    notes[2].setDeleted(true);
    notes[2].setRest(true);
    notes[3].setGap(true);
    notes[3].setDeleted(true);
    notes[3].setRest(true);
    notes[6].setRest(true);
    project.getAudioData().voicedMask[300] = false;
    project.getAudioData().voicedMask[301] = false;
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(near(notes[0].getVolumeDb(), 5.0f));
    CHECK(near(notes[7].getVolumeDb(), -5.0f));
    for (int i : {1, 2, 3, 4, 5, 6})
      CHECK(near(notes[static_cast<size_t>(i)].getVolumeDb(), 0.0f));
    CHECK(nearDb(audioLevelDb(project, 0), -25.0f));
    CHECK(nearDb(audioLevelDb(project, 7), -15.0f));
  }

  // Fewer than two valid notes: no edit, no undo.
  {
    Project project = makeProject({{0, 50, -30.0f, 0.0f},
                                   {50, 100, -10.0f, 0.0f}}, 100);
    project.getNotes()[1].setMuted(true);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(!f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(near(project.getNotes()[0].getVolumeDb(), 0.0f));
    CHECK(!f.history.canUndo());
  }

  // Equal levels: no edit.
  {
    Project project = makeProject({{0, 50, -30.0f, 10.0f},
                                   {50, 100, -20.0f, 0.0f}}, 100);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(!f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(!f.history.canUndo());
  }

  // Old project without sourceAmplitude: recover the RMS from the source.
  {
    Project project = makeProject({{0, 50, -30.0f, 0.0f},
                                   {50, 100, -10.0f, 0.0f}}, 100);
    for (auto& note : project.getNotes())
      note.setSourceAmplitude(0.0f);
    project.selectAllNotes();
    RollCase f(project);
    CHECK(f.roll.levelNotes(50, NoteLeveling::Mode::Both));
    CHECK(project.getNotes()[0].getSourceAmplitude() > 0.0f);
    CHECK(project.getNotes()[1].getSourceAmplitude() > 0.0f);
    CHECK(near(project.getNotes()[0].getVolumeDb(), 5.0f));
    CHECK(near(project.getNotes()[1].getVolumeDb(), -5.0f));
  }
  std::printf("nivelar: exclusiones, menos de dos, niveles iguales y RMS viejo OK\n");
}

void multiItemPublishUndoAndStaleRender() {
  Project p0 = makeProject({{0, 50, -30.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
  Project p1 = makeProject({{0, 50, -20.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
  const Project stale = p0; // a render requested before the leveling edit

  std::vector<DocumentNoteRegionSpec> specs;
  DocumentNoteRegionSpec s0;
  s0.key = "it0"; s0.name = "it0"; s0.modificationKey = "modA";
  s0.sourceKey = "a.wav"; s0.hostStartSeconds = 0.0;
  s0.hostEndSeconds = 2.0; s0.sourceStartSeconds = 0.0;
  s0.sourceEndSeconds = 2.0; s0.project = &p0;
  DocumentNoteRegionSpec s1 = s0;
  s1.key = "it1"; s1.name = "it1"; s1.modificationKey = "modB";
  s1.sourceKey = "b.wav"; s1.hostStartSeconds = 2.0;
  s1.hostEndSeconds = 4.0; s1.project = &p1;
  specs.push_back(s0);
  specs.push_back(s1);
  auto index = buildDocumentNoteIndex("track", specs);
  auto selection = std::make_shared<DocumentNoteSelection>();
  CHECK(selection->selectAll(*index));

  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(900, 420);
  roll.setProject(&p0);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(true);
  roll.setDocumentNoteContext(index, selection);
  roll.resized();

  int p0Renders = 0;
  int p1Renders = 0;
  int amplitudeEvents = 0;
  roll.onPitchEditFinished = [&] { ++p0Renders; };
  roll.onAmplitudeEdited = [&] { ++amplitudeEvents; };
  roll.getTrackEditTargets = [&]()
  {
    std::vector<TrackPitchMacroTarget> targets;
    TrackPitchMacroTarget a;
    a.project = &p0;
    a.isValid = [] { return true; };
    a.onChanged = [&](bool render) { if (render) ++p0Renders; };
    targets.push_back(a);
    TrackPitchMacroTarget b;
    b.project = &p1;
    b.isValid = [] { return true; };
    b.onChanged = [&](bool render) { if (render) ++p1Renders; };
    targets.push_back(b);
    return targets;
  };

  CHECK(selection->size() == 4);
  CHECK(roll.levelNotes(50, NoteLeveling::Mode::Both));
  // Global mean of the four selected notes is -17.5 dB.
  CHECK(near(p0.getNotes()[0].getVolumeDb(), 6.25f));
  CHECK(near(p0.getNotes()[1].getVolumeDb(), -3.75f));
  CHECK(near(p1.getNotes()[0].getVolumeDb(), 1.25f));
  CHECK(near(p1.getNotes()[1].getVolumeDb(), -3.75f));
  CHECK(nearDb(audioLevelDb(p0, 0), -23.75f));
  CHECK(nearDb(audioLevelDb(p1, 0), -18.75f));
  CHECK(p0Renders == 1);
  CHECK(p1Renders == 1);
  CHECK(amplitudeEvents == 1);
  CHECK(history.canUndo());

  // A render from the old model cannot overwrite the new adjustment.
  CHECK(!mergeRenderedState(p0, stale));
  CHECK(near(p0.getNotes()[0].getVolumeDb(), 6.25f));
  CHECK(nearDb(audioLevelDb(p0, 0), -23.75f));

  history.undo();
  CHECK(near(p0.getNotes()[0].getVolumeDb(), 0.0f));
  CHECK(near(p0.getNotes()[1].getVolumeDb(), 0.0f));
  CHECK(near(p1.getNotes()[0].getVolumeDb(), 0.0f));
  CHECK(near(p1.getNotes()[1].getVolumeDb(), 0.0f));
  CHECK(nearDb(audioLevelDb(p0, 0), -30.0f));
  CHECK(nearDb(audioLevelDb(p1, 0), -20.0f));
  CHECK(p0Renders == 2);
  CHECK(p1Renders == 2);
  CHECK(amplitudeEvents == 2);
  CHECK(!history.canUndo());

  CHECK(history.canRedo());
  history.redo();
  CHECK(near(p0.getNotes()[0].getVolumeDb(), 6.25f));
  CHECK(near(p1.getNotes()[1].getVolumeDb(), -3.75f));
  CHECK(p0Renders == 3);
  CHECK(p1Renders == 3);
  CHECK(amplitudeEvents == 3);

  // Save/reopen keeps volumeDb and the processed waveform.
  juce::MemoryBlock archive;
  CHECK(ProjectSerializer::toBinaryArchive(
      p0, archive, ProjectSerializer::BinaryArchiveMode::selfContained));
  Project reopened;
  CHECK(ProjectSerializer::fromBinaryArchive(reopened, archive.getData(),
                                             archive.getSize()));
  CHECK(reopened.getNotes().size() == 2);
  CHECK(near(reopened.getNotes()[0].getVolumeDb(), 6.25f));
  CHECK(near(reopened.getNotes()[1].getVolumeDb(), -3.75f));
  CHECK(nearDb(audioLevelDb(reopened, 0), -23.75f));
  CHECK(nearDb(audioLevelDb(reopened, 1), -13.75f));
  std::printf("nivelar: lote por item, publicacion, undo/redo, render viejo y "
              "guardar/reabrir OK\n");
}

void trackViewEmptySelectionUsesVisibleTrack() {
  Project a = makeProject({{0, 50, -30.0f, 0.0f}, {50, 100, -10.0f, 0.0f}}, 100);
  Project b = makeProject({{0, 50, -20.0f, 0.0f}}, 100);
  std::vector<DocumentNoteRegionSpec> specs;
  DocumentNoteRegionSpec sa;
  sa.key = "itA"; sa.name = "itA"; sa.modificationKey = "modA";
  sa.sourceKey = "a.wav"; sa.hostStartSeconds = 0.0;
  sa.hostEndSeconds = 2.0; sa.sourceStartSeconds = 0.0;
  sa.sourceEndSeconds = 2.0; sa.project = &a;
  DocumentNoteRegionSpec sb = sa;
  sb.key = "itB"; sb.name = "itB"; sb.modificationKey = "modB";
  sb.sourceKey = "b.wav"; sb.hostStartSeconds = 2.0;
  sb.hostEndSeconds = 3.0; sb.project = &b;
  specs.push_back(sa);
  specs.push_back(sb);
  auto index = buildDocumentNoteIndex("track", specs);
  auto selection = std::make_shared<DocumentNoteSelection>();
  PitchUndoManager history;
  PianoRollComponent roll;
  roll.setSize(900, 420);
  roll.setProject(&a);
  roll.setUndoManager(&history);
  roll.setTrackViewMode(true);
  roll.setDocumentNoteContext(index, selection);
  roll.resized();
  // Mean of the visible track notes: (-30, -10, -20) = -20.
  CHECK(roll.levelNotes(50, NoteLeveling::Mode::Both));
  CHECK(near(a.getNotes()[0].getVolumeDb(), 5.0f));
  CHECK(near(a.getNotes()[1].getVolumeDb(), -5.0f));
  CHECK(near(b.getNotes()[0].getVolumeDb(), 0.0f));
  history.undo();
  CHECK(near(b.getNotes()[0].getVolumeDb(), 0.0f));
  CHECK(near(a.getNotes()[0].getVolumeDb(), 0.0f));
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  presetsAndModesInAudio();
  manualGainFadesNeighboursAndLimits();
  invalidNotesAndNoOp();
  multiItemPublishUndoAndStaleRender();
  trackViewEmptySelectionUsesVisibleTrack();
  std::printf("LevelingMacroTests passed\n");
  return 0;
}
