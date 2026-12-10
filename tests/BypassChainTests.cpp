// 0.5.9 (D-495): el bypass no es una edicion de audio.
//
// Criterio escrito ANTES de medir:
//   - 20 conmutaciones no agendan ni piden render (dirtyRevision no cambia,
//     onPitchEditFinished no se llama) y no ensucian notas.
//   - La vista (boton + curva gris) sigue al estado del documento en cada
//     conmutacion.
//   - La conmutacion es local: no hay barrido ni estado Rendering.

#include "../Source/Audio/EditorController.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kHop = HOP_SIZE;
constexpr int kFrames = 120;

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  audio.waveform.setSize(1, kFrames * kHop);
  audio.originalWaveform.setSize(1, kFrames * kHop);
  for (int i = 0; i < kFrames * kHop; ++i) {
    const float value = 0.25f * std::sin(0.01f * static_cast<float>(i));
    audio.waveform.setSample(0, i, value);
    audio.originalWaveform.setSample(0, i, value * 0.5f);
  }
  audio.melSpectrogram.assign(kFrames, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(kFrames, 220.0f);
  audio.voicedMask.assign(kFrames, true);
  Note note(10, 60, 57.0f);
  note.setOriginalMidiNote(57.0f);
  note.setDeltaPitch(std::vector<float>(50, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  return project;
}

} // namespace

// Friend of MainComponent (see there).
struct MainComponentTestAccess {
  MainComponent &mc;

  static void wire(MainComponent &component, EditorController &controller,
                   PitchUndoManager &history) {
    component.editorController = &controller;
    component.undoManager = &history;
    component.pianoRoll.setProject(controller.getProject());
    component.pianoRoll.setUndoManager(&history);
  }

  std::uint64_t dirtyRevision() const { return mc.dirtyRevision; }
  void applyBypass(bool bypassed) { mc.applyBypassProcessing(bypassed); }
  bool bypassView() const { return mc.pianoRoll.isBypassView(); }
};

int main() {
  juce::ScopedJuceInitialiser_GUI gui;

  EditorController controller(false);
  PitchUndoManager history(100);
  MainComponent mc(false);
  *controller.getProject() = makeProject();
  MainComponentTestAccess::wire(mc, controller, history);
  MainComponentTestAccess access{mc};

  int renderRequests = 0;
  int editFinishedCalls = 0;
  mc.setOnRequestBackendRender(
      [&renderRequests](const Project &) { ++renderRequests; });
  mc.setOnPitchEditFinished([&editFinishedCalls] { ++editFinishedCalls; });

  const auto revisionBefore = access.dirtyRevision();
  double worstMs = 0.0;
  bool viewMatched = true;
  bool notesClean = true;
  for (int i = 0; i < 20; ++i) {
    const bool wanted = !mc.getProject()->isBypassProcessing();
    const double start = juce::Time::getMillisecondCounterHiRes();
    access.applyBypass(wanted);
    worstMs = std::max(worstMs,
                       juce::Time::getMillisecondCounterHiRes() - start);
    if (mc.getProject()->isBypassProcessing() != wanted)
      viewMatched = false;
    if (access.bypassView() != wanted)
      viewMatched = false;
    if (mc.getProject()->hasDirtyNotes())
      notesClean = false;
  }

  std::printf("bypass x20: dirtyRevision %llu -> %llu | renders %d | "
              "finish %d | peor %.2f ms | vista %d | limpias %d\n",
              static_cast<unsigned long long>(revisionBefore),
              static_cast<unsigned long long>(access.dirtyRevision()),
              renderRequests, editFinishedCalls, worstMs, viewMatched ? 1 : 0,
              notesClean ? 1 : 0);

  CHECK(access.dirtyRevision() == revisionBefore);
  CHECK(renderRequests == 0);
  CHECK(editFinishedCalls == 0);
  CHECK(viewMatched);
  CHECK(notesClean);
  CHECK(!mc.getProject()->isBypassProcessing());

  std::printf("BypassChainTests: bypass sin render OK\n");
  return 0;
}
