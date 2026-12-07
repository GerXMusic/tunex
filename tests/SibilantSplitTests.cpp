// D-458/D-459 (0.4.13): «Separar S» de verdad.
//
// Criterio escrito ANTES de medir, contra 0.4.12:
//
//   1. El corte va donde está la S, no donde estaba en la fuente. Una nota
//      movida 20 tramas y estirada/encogida se corta en el mapa
//      destino = inicio + (fuente - inicioFuente) * largoDestino / largoFuente.
//      0.4.12 pasaba la trama de FUENTE como trama de DESTINO: en el caso
//      movido cortaba 20 tramas antes de tiempo y dejaba 20 tramas de S dentro
//      del cuerpo (~232 ms).
//   2. El macro edita toda la selección (o todas las notas del clip si no hay
//      selección), con UN solo deshacer.
//   3. Una nota que ya es solo S no se vuelve a cortar; una segunda pasada no
//      hace nada.
//   4. El corte deja las dos mitades sucias y un rango F0 sucio: sin eso el
//      editor mostraba dos notas y el motor no re-renderizaba (la S seguía
//      sonando dentro del cuerpo).
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRoll/VisualWaveformEnvelope.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;
// The vowel is frames [0, kVowelEnd); the «s» is [kVowelEnd, frameCount).
constexpr int kVowelEnd = 60;
constexpr int kTotalFrames = 80;

void fillAudio(Project &project)
{
  auto &audio = project.getAudioData();
  audio.sampleRate = SAMPLE_RATE;
  audio.melSpectrogram.assign(kTotalFrames, std::vector<float>(1, 0.0f));
  audio.voicedMask.assign(kTotalFrames, true);
  audio.f0.assign(kTotalFrames, 0.0f);
  audio.basePitch.assign(kTotalFrames, 57.0f);
  audio.deltaPitch.assign(kTotalFrames, 0.0f);
  audio.waveform.setSize(1, kTotalFrames * HOP_SIZE);

  float *samples = audio.waveform.getWritePointer(0);
  unsigned lcg = 12345u;
  for (int frame = 0; frame < kTotalFrames; ++frame)
  {
    const bool sibilant = frame >= kVowelEnd;
    for (int i = 0; i < HOP_SIZE; ++i)
    {
      const int sample = frame * HOP_SIZE + i;
      float value = 0.0f;
      if (sibilant)
      {
        lcg = lcg * 1664525u + 1013904223u;
        value = 0.12f * (static_cast<float>((lcg >> 9) & 0x3ffu) / 512.0f - 1.0f);
      }
      else
      {
        value = 0.2f * static_cast<float>(
                           std::sin(2.0 * kPi * 220.0 * sample / SAMPLE_RATE));
      }
      samples[sample] = value;
    }
    if (sibilant)
      audio.voicedMask[static_cast<size_t>(frame)] = false;
    else
      audio.f0[static_cast<size_t>(frame)] = 220.0f;
  }
}

// A single note with a real source span and the given destination span.
Note makeNote(int srcStart, int srcEnd, int dstStart, int dstEnd)
{
  const float midi = 57.0f; // A3, the tone of the synthetic vowel
  Note note(dstStart, dstEnd, midi);
  note.setSrcStartFrame(srcStart);
  note.setSrcEndFrame(srcEnd);
  note.setOriginalMidiNote(midi);
  note.setOriginalDeltaPitch(
      std::vector<float>(static_cast<size_t>(srcEnd - srcStart), 0.0f));
  note.setDeltaPitch(std::vector<float>(static_cast<size_t>(dstEnd - dstStart), 0.0f));
  return note;
}

struct Fixture
{
  Project project;
  PianoRollComponent roll;
  PitchUndoManager history{100};
  int renderRequests = 0;

  Fixture()
  {
    fillAudio(project);
    roll.setSize(1000, 420);
    roll.setProject(&project);
    roll.setUndoManager(&history);
    roll.resized();
    roll.onPitchEditFinished = [this] { ++renderRequests; };
  }

  Note &add(const Note &note) { return *project.addNote(note); }
};

Note *noteAtStart(Project &project, int start)
{
  for (auto &note : project.getNotes())
    if (note.getStartFrame() == start)
      return &note;
  return nullptr;
}

void testFrameDetector()
{
  auto project = std::make_unique<Project>();
  fillAudio(*project);
  const auto &audio = project->getAudioData();
  const int start = VisualWaveformEnvelope::findSibilantRunStart(
      audio.waveform.getReadPointer(0), audio.waveform.getNumSamples(),
      HOP_SIZE, audio.voicedMask, 2, kTotalFrames - 2);
  std::printf("detector: inicio de la S en la fuente %d (esperado %d)\n", start,
              kVowelEnd);
  CHECK(start == kVowelEnd);

  // The tail of the vowel is not a sibilant: the same rule the hatch uses.
  CHECK(!VisualWaveformEnvelope::isSibilantFrame(
      true, VisualWaveformEnvelope::measureFrame(
                audio.waveform.getReadPointer(0),
                audio.waveform.getNumSamples(), HOP_SIZE, kVowelEnd - 1)));
  CHECK(VisualWaveformEnvelope::isSibilantFrame(
      false, VisualWaveformEnvelope::measureFrame(
                 audio.waveform.getReadPointer(0),
                 audio.waveform.getNumSamples(), HOP_SIZE, kVowelEnd + 2)));
}

void testMovedNoteCutsAtTheS()
{
  Fixture f;
  // Source 0..80, destination 20..100: the note was moved 20 frames to the
  // right without changing its length. The «s» lives at source frame 60, so it
  // must be cut at 20 + 60 = 80.
  f.add(makeNote(0, kTotalFrames, 20, 100));
  f.project.getNotes().front().setSelected(true);

  // 0.4.12 formula: the source frame used as a destination frame -> 60.
  const int oldCut = kVowelEnd;
  const int expectedCut = 80;
  std::printf("nota movida: corte 0.4.12 %d, esperado %d (diferencia %d "
              "tramas, %.0f ms)\n",
              oldCut, expectedCut, expectedCut - oldCut,
              framesToSeconds(expectedCut - oldCut) * 1000.0f);

  CHECK(f.roll.separateSibilantsFromSelection());
  CHECK(f.project.getNotes().size() == 2);
  Note *vowel = noteAtStart(f.project, 20);
  Note *sibilant = noteAtStart(f.project, expectedCut);
  CHECK(vowel != nullptr);
  CHECK(sibilant != nullptr);
  CHECK(noteAtStart(f.project, oldCut) == nullptr);
  CHECK(vowel->getEndFrame() == expectedCut);
  CHECK(sibilant->getEndFrame() == 100);

  // The cut is a real edit: both halves are dirty and the render is asked for.
  CHECK(vowel->isDirty() && vowel->isSynthDirty());
  CHECK(sibilant->isDirty() && sibilant->isSynthDirty());
  CHECK(f.project.hasF0DirtyRange());
  CHECK(f.renderRequests == 1);
  std::printf("nota movida: render pedido %d vez/veces, rango F0 %d\n",
              f.renderRequests, f.project.hasF0DirtyRange() ? 1 : 0);
}

void testStretchedNoteCutsAtTheS()
{
  Fixture f;
  // Source 0..80 drawn into destination 20..60 (half length). The «s» at
  // source frame 60 maps to 20 + 60 * 40 / 80 = 50.
  f.add(makeNote(0, kTotalFrames, 20, 60));
  f.project.getNotes().front().setSelected(true);
  const int expectedCut = 50;
  CHECK(f.roll.separateSibilantsFromSelection());
  CHECK(f.project.getNotes().size() == 2);
  CHECK(noteAtStart(f.project, expectedCut) != nullptr);
}

void testWholeSelectionOneUndo()
{
  Fixture f;
  // Two notes, each with its own vowel and «s» in the source.
  f.add(makeNote(0, kTotalFrames, 0, 80));
  f.add(makeNote(0, kTotalFrames, 200, 280));
  for (auto &note : f.project.getNotes())
    note.setSelected(true);

  CHECK(f.roll.separateSibilantsFromSelection());
  CHECK(f.project.getNotes().size() == 4);
  CHECK(noteAtStart(f.project, kVowelEnd) != nullptr);
  CHECK(noteAtStart(f.project, 200 + kVowelEnd) != nullptr);
  CHECK(f.history.canUndo());

  // One Ctrl+Z puts both parents back.
  CHECK(f.history.undo());
  CHECK(f.project.getNotes().size() == 2);
  CHECK(noteAtStart(f.project, 0) != nullptr);
  CHECK(noteAtStart(f.project, 200) != nullptr);
  CHECK(f.history.redo());
  CHECK(f.project.getNotes().size() == 4);
  std::printf("lote: 2 notas -> 4 con un deshacer, rehacer vuelve a 4\n");
}

void testSecondPassDoesNothing()
{
  Fixture f;
  f.add(makeNote(0, kTotalFrames, 0, 80));
  f.project.getNotes().front().setSelected(true);
  CHECK(f.roll.separateSibilantsFromSelection());
  const size_t afterFirst = f.project.getNotes().size();
  // The «s» note is only noise now and the vowel has no sibilant left.
  f.project.getNotes().front().setSelected(true);
  const bool second = f.roll.separateSibilantsFromSelection();
  std::printf("segunda pasada: %s, notas %zu -> %zu\n",
              second ? "cortó" : "no cortó", afterFirst,
              f.project.getNotes().size());
  CHECK(!second);
  CHECK(f.project.getNotes().size() == afterFirst);
}

void testNoSelectionEditsTheWholeClip()
{
  Fixture f;
  f.add(makeNote(0, kTotalFrames, 0, 80));
  f.add(makeNote(0, kTotalFrames, 200, 280));
  // No selection at all.
  CHECK(f.roll.separateSibilantsFromSelection());
  CHECK(f.project.getNotes().size() == 4);
}

} // namespace

int main()
{
  juce::ScopedJuceInitialiser_GUI gui;
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  testFrameDetector();
  testMovedNoteCutsAtTheS();
  testStretchedNoteCutsAtTheS();
  testWholeSelectionOneUndo();
  testSecondPassDoesNothing();
  testNoSelectionEditsTheWholeClip();
  std::printf("SibilantSplitTests: en verde\n");
  return 0;
}
