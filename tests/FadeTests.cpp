// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.13 - gain fades: model, JSON, reset, split/merge and undo.
//
// Criterion written before measuring:
//   1. The four fade fields clamp: length to 0..half of the note, curve to
//      -1..+1. A shorter note clamps the stored length.
//   2. JSON is additive: a note with fades round-trips exactly, a note without
//      fades keeps FORMAT_VERSION 5 and no new keys.
//   3. Restoring amplitude clears volume AND both fades; undo/redo restores.
//   4. Split keeps the outer fades only (left fade-in, right fade-out, both
//      clamped to their half); merge keeps the two outer fades.
//   5. The envelope is 0 at the outer border, 1 at the inner end, and linear /
//      convex / concave as documented.

#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/UI/PianoRoll/NoteSplitter.h"
#include "../Source/UI/PianoRoll/States/NoteEditState.h"
#include "../Source/Undo/ResetNoteEditsAction.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Utils/Core/NoteFadeEnvelope.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;

Project makeProject(int frames = 200) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  juce::AudioBuffer<float> buffer(1, frames * HOP_SIZE);
  double phase = 0.0;
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    const int frame = i / HOP_SIZE;
    if (frame >= 20 && frame < frames - 20) {
      phase += 2.0 * 3.14159265358979323846 * 261.6 / kSampleRate;
      buffer.setSample(0, i, 0.25f * static_cast<float>(std::sin(phase)));
    }
  }
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(static_cast<size_t>(frames),
                              std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(static_cast<size_t>(frames), 0.0f);
  audio.voicedMask.assign(static_cast<size_t>(frames), false);
  for (int f = 20; f < frames - 20; ++f) {
    audio.voicedMask[static_cast<size_t>(f)] = true;
    audio.denseF0[static_cast<size_t>(f)] = 261.6f;
  }
  Note note(20, frames - 20, 60.0f);
  note.setOriginalMidiNote(60.0f);
  note.setOriginalDeltaPitch(
      std::vector<float>(frames - 40, 0.0f));
  project.addNote(note);
  return project;
}

float envelopeAt(int start, int end, int inFrames, int outFrames,
                 float inCurve, float outCurve, int sample, int hop) {
  const NoteFadeEnvelope::Region region{start, end, inFrames, outFrames,
                                        inCurve, outCurve};
  return NoteFadeEnvelope::gainAtSample(region, sample, hop);
}

void modelClampsToHalfAndRange() {
  Note note(0, 101, 60.0f); // duration 101 -> half 50
  note.setFadeInFrames(30);
  note.setFadeOutFrames(90);
  note.setFadeInCurve(2.0f);
  note.setFadeOutCurve(-3.0f);
  CHECK(note.getFadeInFrames() == 30);
  CHECK(note.getFadeOutFrames() == 50);
  CHECK(std::abs(note.getFadeInCurve() - 1.0f) < 1.0e-6f);
  CHECK(std::abs(note.getFadeOutCurve() + 1.0f) < 1.0e-6f);
  CHECK(note.hasFadeEdits());

  // A shorter note clamps the STORED length, not only the getter.
  note.setEndFrame(60); // duration 60 -> half 30
  note.clampFadesToDuration();
  CHECK(note.getFadeInFrames() == 30);
  CHECK(note.getFadeOutFrames() == 30);
  note.setFadeOutFrames(0);
  note.setFadeInFrames(0);
  CHECK(!note.hasFadeEdits());

  std::printf("modelo: clamp a la mitad y a -1..+1, y recorte al acortar\n");
}

void jsonRoundTripsAdditively() {
  auto project = makeProject(120);
  auto &note = project.getNotes().front();
  note.setFadeInFrames(10);
  note.setFadeOutFrames(8);
  note.setFadeInCurve(0.5f);
  note.setFadeOutCurve(-0.5f);

  const auto json = ProjectSerializer::toJson(project, false, true);
  const auto notesVar = json.getProperty("notes", juce::var());
  const auto *notesArray = notesVar.getArray();
  CHECK(notesArray != nullptr && notesArray->size() == 1);
  const auto noteJson = notesArray->getReference(0);
  CHECK(static_cast<int>(noteJson.getProperty("fadeInFrames", 0)) == 10);
  CHECK(static_cast<int>(noteJson.getProperty("fadeOutFrames", 0)) == 8);
  CHECK(std::abs(static_cast<double>(
                     noteJson.getProperty("fadeInCurve", 0.0)) - 0.5) < 1.0e-6);
  CHECK(std::abs(static_cast<double>(
                     noteJson.getProperty("fadeOutCurve", 0.0)) + 0.5) < 1.0e-6);
  CHECK(static_cast<int>(json.getProperty("formatVersion", 0)) ==
        ProjectSerializer::FORMAT_VERSION);

  Project loaded;
  CHECK(ProjectSerializer::fromJson(loaded, json));
  CHECK(loaded.getNotes().size() == 1);
  const auto &restored = loaded.getNotes().front();
  CHECK(restored.getFadeInFrames() == 10);
  CHECK(restored.getFadeOutFrames() == 8);
  CHECK(std::abs(restored.getFadeInCurve() - 0.5f) < 1.0e-6f);
  CHECK(std::abs(restored.getFadeOutCurve() + 0.5f) < 1.0e-6f);

  // A note without fades does not grow the JSON.
  Project plain = makeProject(120);
  const auto plainJson = ProjectSerializer::toJson(plain, false, true);
  const auto plainNotesVar = plainJson.getProperty("notes", juce::var());
  const auto *plainNotes = plainNotesVar.getArray();
  CHECK(plainNotes != nullptr && plainNotes->size() == 1);
  const auto plainNote = plainNotes->getReference(0);
  CHECK(!plainNote.hasProperty("fadeInFrames"));
  CHECK(!plainNote.hasProperty("fadeOutFrames"));
  CHECK(!plainNote.hasProperty("fadeInCurve"));
  CHECK(!plainNote.hasProperty("fadeOutCurve"));

  std::printf("json: ida y vuelta exacta y claves solo cuando hay fade\n");
}

void resetClearsFades() {
  auto project = makeProject(200);
  Note *note = &project.getNotes().front();
  note->setVolumeDb(4.0f);
  note->setFadeInFrames(15);
  note->setFadeOutFrames(20);
  note->setFadeInCurve(0.4f);
  note->setFadeOutCurve(-0.6f);

  ResetNoteEditsAction action(project, {note}, /*pitch=*/false,
                              /*formant=*/false, /*amplitude=*/true,
                              "Restore Amplitude");
  action.redo();
  CHECK(note->getVolumeDb() == 0.0f);
  CHECK(note->getFadeInFrames() == 0);
  CHECK(note->getFadeOutFrames() == 0);
  CHECK(!note->hasFadeEdits());
  action.undo();
  CHECK(std::abs(note->getVolumeDb() - 4.0f) < 1.0e-6f);
  CHECK(note->getFadeInFrames() == 15);
  CHECK(note->getFadeOutFrames() == 20);
  CHECK(std::abs(note->getFadeInCurve() - 0.4f) < 1.0e-6f);
  CHECK(std::abs(note->getFadeOutCurve() + 0.6f) < 1.0e-6f);

  // hasAmplitudeEdits now sees a fade even at 0 dB.
  note->setVolumeDb(0.0f);
  CHECK(pianoRollEditState::hasAmplitudeEdits(*note));
  note->setFadeInFrames(0);
  note->setFadeOutFrames(0);
  CHECK(!pianoRollEditState::hasAmplitudeEdits(*note));

  std::printf("reset de amplitud: volumen y fades, undo/redo exacto\n");
}

void splitKeepsOuterFadesAndMergeKeepsThem() {
  auto project = makeProject(240);
  Note *note = &project.getNotes().front(); // 20..220, half 100
  note->setFadeInFrames(30);
  note->setFadeOutFrames(40);
  note->setFadeInCurve(0.7f);
  note->setFadeOutCurve(-0.4f);

  NoteSplitter splitter;
  splitter.setProject(&project);
  CHECK(splitter.splitNoteAtFrame(note, 120, /*addUndoAction=*/false));
  CHECK(project.getNotes().size() == 2);
  Note *left = project.getNoteAtFrame(20);
  Note *right = project.getNoteAtFrame(120);
  CHECK(left != nullptr && right != nullptr);
  CHECK(left->getFadeInFrames() == 30);
  CHECK(left->getFadeOutFrames() == 0);
  CHECK(right->getFadeInFrames() == 0);
  CHECK(right->getFadeOutFrames() == 40);
  CHECK(std::abs(left->getFadeInCurve() - 0.7f) < 1.0e-6f);
  CHECK(std::abs(right->getFadeOutCurve() + 0.4f) < 1.0e-6f);

  CHECK(splitter.mergeNotes(left, right));
  CHECK(project.getNotes().size() == 1);
  const auto &merged = project.getNotes().front();
  CHECK(merged.getFadeInFrames() == 30);
  CHECK(merged.getFadeOutFrames() == 40);
  CHECK(std::abs(merged.getFadeInCurve() - 0.7f) < 1.0e-6f);
  CHECK(std::abs(merged.getFadeOutCurve() + 0.4f) < 1.0e-6f);

  // A left fade longer than the left half is clamped on the left half only.
  Note *again = &project.getNotes().front();
  again->setFadeInFrames(90);
  CHECK(splitter.splitNoteAtFrame(again, 60, /*addUndoAction=*/false));
  Note *shortLeft = project.getNoteAtFrame(20);
  CHECK(shortLeft != nullptr);
  CHECK(shortLeft->getFadeInFrames() == 20); // half of 40 frames

  std::printf("corte: fade exterior conservado y topado; union conserva los "
              "dos exteriores\n");
}

void envelopeShape() {
  constexpr int hop = 256;
  const int start = 1000;
  const int end = 5000;
  const int inFrames = 8;
  const int inSamples = inFrames * hop; // 2048
  const int outFrames = 10;
  const int outSamples = outFrames * hop;

  CHECK(envelopeAt(start, end, inFrames, 0, 0.0f, 0.0f, start, hop) == 0.0f);
  CHECK(std::abs(envelopeAt(start, end, inFrames, 0, 0.0f, 0.0f,
                            start + inSamples, hop) - 1.0f) < 1.0e-6f);
  CHECK(envelopeAt(start, end, 0, outFrames, 0.0f, 0.0f, start, hop) == 1.0f);
  CHECK(std::abs(envelopeAt(start, end, 0, outFrames, 0.0f, 0.0f,
                            end - outSamples, hop) - 1.0f) < 1.0e-6f);
  // The fade-out border is outside the note and therefore unity; the last
  // audible sample is one step from it and essentially silent.
  CHECK(std::abs(envelopeAt(start, end, 0, outFrames, 0.0f, 0.0f, end - 1,
                            hop)) < 1.0e-3f);

  // Linear at the middle is 0.5; convex > 0.5; concave < 0.5.
  const float linear = envelopeAt(start, end, inFrames, 0, 0.0f, 0.0f,
                                  start + inSamples / 2, hop);
  const float convex = envelopeAt(start, end, inFrames, 0, 1.0f, 0.0f,
                                  start + inSamples / 2, hop);
  const float concave = envelopeAt(start, end, inFrames, 0, -1.0f, 0.0f,
                                   start + inSamples / 2, hop);
  CHECK(std::abs(linear - 0.5f) < 1.0e-6f);
  CHECK(convex > linear && concave < linear);
  CHECK(convex <= 1.0f && concave >= 0.0f);

  // Monotonic ramps for all three curves.
  for (float curve : {-1.0f, 0.0f, 1.0f}) {
    float previous = -1.0f;
    for (int i = 0; i <= inSamples; i += 64) {
      const float gain = envelopeAt(start, end, inFrames, 0, curve, 0.0f,
                                    start + i, hop);
      CHECK(gain >= previous - 1.0e-6f);
      previous = gain;
    }
    CHECK(std::abs(previous - 1.0f) < 1.0e-6f);
  }

  std::printf("envolvente: 0 en el borde, 1 en el extremo, lineal/convexa/"
              "concava monotona\n");
}

} // namespace

int main() {
  std::printf("FadeTests: modelo, JSON, reset, corte/union y envolvente\n");
  modelClampsToHalfAndRange();
  jsonRoundTripsAdditively();
  resetClearsFades();
  splitKeepsOuterFadesAndMergeKeepsThem();
  envelopeShape();
  std::printf("FadeTests passed\n");
  return 0;
}
