// 0.5.9 (D-494/D-496): invariante de persistencia del audio editado.
//
// Criterio escrito ANTES de medir:
//   - Lo que se guarda como waveform es el render procesado, no la vista de
//     bypass: buildPersistenceAudio() es independiente de bypassProcessing.
//   - El archivo guarda modelRevision (huella del modelo al guardar) y
//     audioRevision (huella del modelo que produjo el audio guardado).
//   - Al cargar, si audioRevision != modelRevision el audio se descarta y se
//     marca para re-render (needsRender); si coinciden se usa tal cual.
//   - Un render tardío (modelo distinto al de la petición) no pisa el waveform
//     ni las notas de una edición más nueva.
//   - Archivos viejos (sin revisiones) siguen cargando como hoy.

#include "../Source/Audio/Render/OfflineAudioPolicy.h"
#include "../Source/Audio/Render/RenderMergePolicy.h"
#include "../Source/Audio/Render/RestoredAudioPolicy.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kSamples = 4800;

std::uint64_t hashBuffer(const juce::AudioBuffer<float> &buffer) {
  juce::uint64 h = 1469598103934665603ull;
  const auto *data = buffer.getReadPointer(0);
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    juce::uint32 bits = 0;
    std::memcpy(&bits, data + i, sizeof(bits));
    for (int b = 0; b < 4; ++b) {
      h ^= (bits >> (8 * b)) & 0xFFu;
      h *= 1099511628211ull;
    }
  }
  return h;
}

Project makeProject(float midiNote) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  audio.waveform.setSize(1, kSamples);
  audio.originalWaveform.setSize(1, kSamples);
  for (int i = 0; i < kSamples; ++i) {
    const float processed = 0.5f * std::sin(0.01f * i);
    const float original = 0.1f * std::sin(0.01f * i);
    audio.waveform.setSample(0, i, processed);
    audio.originalWaveform.setSample(0, i, original);
  }
  audio.melSpectrogram.assign(10, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(10, 440.0f);
  audio.voicedMask.assign(10, true);
  Note note(0, 10, midiNote);
  note.setOriginalMidiNote(midiNote);
  note.setDeltaPitch(std::vector<float>(10, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  return project;
}

bool saveArchive(const Project &project, juce::MemoryBlock &archive) {
  return ProjectSerializer::toBinaryArchive(
      project, archive, ProjectSerializer::BinaryArchiveMode::hostBackedARA);
}

} // namespace

int main() {
  // A) Persistencia independiente del bypass.
  {
    Project project = makeProject(62.0f);
    project.setBypassProcessing(true);
    const auto persisted = project.buildPersistenceAudio();
    CHECK(hashBuffer(persisted) == hashBuffer(project.getAudioData().waveform));
    // Control: la vista de bypass sí cambia.
    CHECK(hashBuffer(project.buildPublishAudio()) !=
          hashBuffer(project.getAudioData().waveform));
    project.setBypassProcessing(false);
  }

  // B) Archivo editado con audio actual: la waveform viaja y se usa tal cual.
  {
    Project project = makeProject(62.0f);
    project.getNotes()[0].setMidiNote(64.0f);
    project.markNoteEditDirtyRange(0, 10);
    project.clearAllDirty(); // el render ya cerró: audio y modelo coinciden
    juce::MemoryBlock archive;
    CHECK(saveArchive(project, archive));
    Project restored;
    CHECK(ProjectSerializer::fromBinaryArchive(restored, archive.getData(),
                                               archive.getSize()));
    CHECK(restored.getAudioData().waveform.getNumSamples() > 0);
    CHECK(hashBuffer(restored.getAudioData().waveform) ==
          hashBuffer(project.getAudioData().waveform));
    CHECK(restored.getModelRevision() != 0);
    CHECK(restored.getAudioRevision() == restored.getModelRevision());
    const auto decision = decideRestoredAudio(
        restored.getModelRevision(), restored.getAudioRevision(), true);
    CHECK(decision.useProcessedAudio);
    CHECK(!decision.needsRender);
    CHECK(hashBuffer(restored.buildPublishAudio()) ==
          hashBuffer(project.getAudioData().waveform));
  }

  // C) Audio más viejo que el modelo: se descarta y se marca re-render.
  {
    Project project = makeProject(62.0f);
    project.getNotes()[0].setMidiNote(64.0f);
    project.markNoteEditDirtyRange(0, 10);
    juce::MemoryBlock archive;
    CHECK(saveArchive(project, archive));
    Project restored;
    CHECK(ProjectSerializer::fromBinaryArchive(restored, archive.getData(),
                                               archive.getSize()));
    CHECK(restored.getAudioRevision() != 0);
    CHECK(restored.getAudioRevision() != restored.getModelRevision());
    const auto decision = decideRestoredAudio(
        restored.getModelRevision(), restored.getAudioRevision(), true);
    CHECK(!decision.useProcessedAudio);
    CHECK(decision.needsRender);
  }

  // G) Guardar con bypass ON persiste el render procesado, no el original.
  {
    Project project = makeProject(62.0f);
    project.getNotes()[0].setMidiNote(64.0f);
    project.markNoteEditDirtyRange(0, 10);
    project.clearAllDirty();
    project.setBypassProcessing(true);
    juce::MemoryBlock archive;
    CHECK(saveArchive(project, archive));
    Project restored;
    CHECK(ProjectSerializer::fromBinaryArchive(restored, archive.getData(),
                                               archive.getSize()));
    CHECK(restored.isBypassProcessing());
    CHECK(hashBuffer(restored.getAudioData().waveform) ==
          hashBuffer(project.getAudioData().waveform));
    CHECK(hashBuffer(restored.getAudioData().waveform) !=
          hashBuffer(project.getAudioData().originalWaveform));
    restored.setBypassProcessing(false);
    CHECK(hashBuffer(restored.buildPublishAudio()) ==
          hashBuffer(project.getAudioData().waveform));
  }

  // D) Render tardío: no pisa una edición más nueva.
  {
    Project live = makeProject(64.0f);
    Project rendered = makeProject(60.0f);
    const auto before = hashBuffer(live.getAudioData().waveform);
    const bool merged = mergeRenderedState(live, rendered);
    CHECK(!merged);
    CHECK(hashBuffer(live.getAudioData().waveform) == before);
    CHECK(live.getNotes()[0].getMidiNote() == 64.0f);
  }

  // E) Render del mismo modelo: se acepta y fija audioRevision.
  {
    Project live = makeProject(60.0f);
    Project rendered = makeProject(60.0f);
    rendered.getAudioData().waveform.setSample(0, 0, 0.25f);
    const auto merged = mergeRenderedState(live, rendered);
    CHECK(merged);
    CHECK(live.getAudioData().waveform.getSample(0, 0) == 0.25f);
    CHECK(live.getAudioRevision() == live.computeModelFingerprint());
  }

  // F) Archivo viejo (sin revisiones): se confía en el audio guardado.
  {
    const auto decision = decideRestoredAudio(0, 0, true);
    CHECK(decision.useProcessedAudio);
    CHECK(!decision.needsRender);
  }

  // H) Offline: nunca se sirve audio de un modelo anterior.
  {
    CHECK(offlineMayServeAudio(true, 7, 7));   // realtime al día
    CHECK(offlineMayServeAudio(true, 8, 7));   // realtime atrasado: se oye
    CHECK(offlineMayServeAudio(false, 7, 7));  // offline al día: se sirve
    CHECK(!offlineMayServeAudio(false, 8, 7)); // offline atrasado: falla visible
    CHECK(offlineMayServeAudio(false, 0, 0));  // legado: comportamiento previo
  }

  std::printf("RenderPersistenceTests: invariante de persistencia OK\n");
  return 0;
}
