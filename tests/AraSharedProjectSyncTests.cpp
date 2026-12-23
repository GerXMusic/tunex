// 0.6.3: two processor instances referencing one ARA modification (for
// example the halves of a split take item) must adopt the newest shared
// archive before showing or publishing edits.
#include "../Source/Plugin/ARADocumentController.h"
#include "../Source/Plugin/PitchNetAudioModification.h"
#include "../Source/Plugin/PluginProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kSamples = 4800;

Project makeProject(float originalMidi, float editedMidi) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  audio.waveform.setSize(1, kSamples);
  audio.originalWaveform.setSize(1, kSamples);
  for (int i = 0; i < kSamples; ++i) {
    audio.waveform.setSample(0, i, 0.5f * std::sin(0.01f * i));
    audio.originalWaveform.setSample(0, i, 0.1f * std::sin(0.01f * i));
  }
  audio.melSpectrogram.assign(10, std::vector<float>(NUM_MELS, 1.0f));
  audio.f0.assign(10, 440.0f);
  audio.denseF0.assign(10, 440.0f);
  audio.voicedMask.assign(10, true);
  Note note(0, 10, editedMidi);
  note.setOriginalMidiNote(originalMidi);
  note.setDeltaPitch(std::vector<float>(10, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  return project;
}

juce::MemoryBlock saveArchive(const Project &project, bool selfContained) {
  juce::MemoryBlock archive;
  const auto mode = selfContained
                        ? ProjectSerializer::BinaryArchiveMode::selfContained
                        : ProjectSerializer::BinaryArchiveMode::hostBackedARA;
  CHECK(ProjectSerializer::toBinaryArchive(project, archive, mode));
  return archive;
}

float firstNoteMidi(const juce::MemoryBlock &archive) {
  Project project;
  CHECK(ProjectSerializer::fromBinaryArchive(project, archive.getData(),
                                             archive.getSize()));
  CHECK(!project.getNotes().empty());
  return project.getNotes()[0].getMidiNote();
}

void testArchiveRevision() {
  ARA::PlugIn::Document document(nullptr);
  juce::ARAAudioSource source(&document, nullptr);
  PitchNetAudioModification modification(&source, nullptr, nullptr);
  CHECK(modification.getProjectArchiveRevision() == 0);

  const auto first = saveArchive(makeProject(60.0f, 60.0f), false);
  const auto rev1 = modification.setProjectArchive(first.getData(), first.getSize());
  CHECK(rev1 == 1);
  CHECK(modification.getProjectArchiveRevision() == 1);

  // Rewriting identical bytes is not a new edit and must not invalidate caches.
  const auto same = modification.setProjectArchive(first.getData(), first.getSize());
  CHECK(same == rev1);
  CHECK(modification.getProjectArchiveRevision() == rev1);

  const auto second = saveArchive(makeProject(60.0f, 62.0f), false);
  const auto rev2 = modification.setProjectArchive(second.getData(), second.getSize());
  CHECK(rev2 == 2);
  CHECK(modification.getProjectArchiveRevision() == 2);

  juce::MemoryBlock copy;
  std::uint64_t revision = 0;
  CHECK(modification.copyProjectArchive(copy, &revision));
  CHECK(revision == rev2);
  CHECK(copy == second);
  std::cout << "shared modification archive revision: OK\n";
}

void testCrossInstanceSyncAndStaleWriteGuard() {
  juce::ScopedJuceInitialiser_GUI gui;
  ARA::PlugIn::Document document(nullptr);
  juce::ARAAudioSource source(&document, nullptr);
  PitchNetAudioModification modification(&source, nullptr, nullptr);
  PitchNetAudioModification otherModification(&source, nullptr, nullptr);
  PitchNetAudioProcessor processorA, processorB;
  const juce::String key = pitchnetModificationKey(modification);
  const juce::String otherKey = pitchnetModificationKey(otherModification);

  const auto initial = saveArchive(makeProject(60.0f, 60.0f), true);
  const auto rev1 = processorA.publishAraRegionArchive(
      &modification, key, initial.getData(), initial.getSize());
  CHECK(rev1 == 1);
  processorA.restoreAraRegionProject(key, initial.getData(), initial.getSize(), rev1);
  processorB.restoreAraRegionProject(key, initial.getData(), initial.getSize(), rev1);
  CHECK(!processorA.syncAraRegionWithSharedArchive(key, &modification));
  CHECK(!processorB.syncAraRegionWithSharedArchive(key, &modification));

  // Instance A edits a different modification: that must not block B.
  const auto other = saveArchive(makeProject(60.0f, 61.0f), false);
  const auto otherRev = processorA.publishAraRegionArchive(
      &otherModification, otherKey, other.getData(), other.getSize());
  CHECK(otherRev == 1);
  CHECK(modification.getProjectArchiveRevision() == rev1);

  // B edits the shared item (edit shell omits source waveforms/mel, exactly
  // like a host-backed archive written by another instance).
  const auto edited = saveArchive(makeProject(60.0f, 64.0f), false);
  const auto revB = processorB.publishAraRegionArchive(
      &modification, key, edited.getData(), edited.getSize());
  CHECK(revB == rev1 + 1);
  processorB.restoreAraRegionProject(key, edited.getData(), edited.getSize(), revB);

  // A still holds the first revision: publishing it now must be refused.
  const auto refused = processorA.publishAraRegionArchive(
      &modification, key, initial.getData(), initial.getSize());
  CHECK(refused == revB);
  CHECK(modification.getProjectArchiveRevision() == revB);
  juce::MemoryBlock stillEdited;
  CHECK(modification.copyProjectArchive(stillEdited));
  CHECK(std::abs(firstNoteMidi(stillEdited) - 64.0f) < 1e-3f);

  // Reopening/adopting the key in A restores the shared edit without asking
  // for source reanalysis: the old hydrated source buffers are reused.
  CHECK(processorA.syncAraRegionWithSharedArchive(key, &modification));
  std::uint64_t previewRevision = 0;
  bool fromCanvas = false;
  const Project *preview = processorA.getAraProjectForPreview(
      &modification, previewRevision, fromCanvas);
  CHECK(preview != nullptr && !fromCanvas);
  CHECK(preview->getNotes().size() == 1);
  CHECK(std::abs(preview->getNotes()[0].getMidiNote() - 64.0f) < 1e-3f);
  CHECK(preview->getAudioData().waveform.getNumSamples() > 0);
  CHECK(preview->getAudioData().originalWaveform.getNumSamples() > 0);
  CHECK(!preview->getAudioData().melSpectrogram.empty());
  CHECK(!processorA.araRegionProjectNeedsSourceHydration(key));
  CHECK(!processorA.syncAraRegionWithSharedArchive(key, &modification));

  std::cout << "cross-instance archive sync and stale write guard: OK\n";
}

} // namespace

int main() {
  testArchiveRevision();
  testCrossInstanceSyncAndStaleWriteGuard();
  return 0;
}
