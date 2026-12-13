// 0.5.9 (D-501): audición al tocar una nota, medida sin ratón.
//
// Criterio escrito ANTES de medir:
//   - Ajuste apagado: 0 reproducciones y motivo "setting_off".
//   - Ajuste activo y host reproduciendo: 0 reproducciones y "host_playing"
//     (la regla no cambia; se corrige el estado obsoleto).
//   - Ajuste activo y host parado: 20 de 20.
//   - Ajuste activo y nota no reproducible: motivo "note_not_playable".

#include "../Source/Audio/EditorController.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/MainComponent.h"
#include "../Source/Undo/PitchUndoManager.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = 48000;
  audio.waveform.setSize(1, 60 * HOP_SIZE);
  audio.originalWaveform.setSize(1, 60 * HOP_SIZE);
  for (int i = 0; i < 60 * HOP_SIZE; ++i) {
    const float value = 0.3f * std::sin(0.02f * static_cast<float>(i));
    audio.waveform.setSample(0, i, value);
    audio.originalWaveform.setSample(0, i, value);
  }
  audio.melSpectrogram.assign(60, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(60, 220.0f);
  audio.voicedMask.assign(60, true);
  Note note(10, 50, 57.0f);
  note.setSrcStartFrame(10);
  note.setSrcEndFrame(50);
  note.setOriginalMidiNote(57.0f);
  note.setDeltaPitch(std::vector<float>(40, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  return project;
}

} // namespace

struct MainComponentTestAccess {
  MainComponent &mc;
  static void wire(MainComponent &component, EditorController &controller,
                   PitchUndoManager &history) {
    component.editorController = &controller;
    component.undoManager = &history;
    component.pianoRoll.setProject(controller.getProject());
    component.pianoRoll.setUndoManager(&history);
  }
  void audition(const Note &note) { mc.auditionSelectedNote(note); }
  juce::String gate() const { return mc.lastAuditionGate; }
  int played() const { return mc.auditionPlayed.load(); }
  void enableSelectionAudition(bool on) { mc.selectionAuditionEnabled = on; }
};

int main() {
  juce::ScopedJuceInitialiser_GUI gui;

  EditorController controller(false);
  PitchUndoManager history(100);
  MainComponent mc(false);
  *controller.getProject() = makeProject();
  MainComponentTestAccess::wire(mc, controller, history);
  MainComponentTestAccess access{mc};

  int loops = 0;
  mc.auditionOutput.setPlayHostLoop(
      [&loops](const juce::AudioBuffer<float> &, double, bool, AuditionOutput::Source) {
        ++loops;
      });
  bool hostPlaying = false;
  mc.setOnQueryHostPlaying(
      [&hostPlaying] { return HostTransportSnapshot{hostPlaying, true, 0.0}; });

  auto *note = &controller.getProject()->getNotes()[0];

  // 1) Ajuste apagado.
  access.enableSelectionAudition(false);
  for (int i = 0; i < 5; ++i)
    access.audition(*note);
  CHECK(loops == 0);
  CHECK(access.gate() == "setting_off");

  // 2) Ajuste activo, host reproduciendo (estado vivo, no el flag cacheado).
  access.enableSelectionAudition(true);
  hostPlaying = true;
  loops = 0;
  for (int i = 0; i < 5; ++i)
    access.audition(*note);
  CHECK(loops == 0);
  CHECK(access.gate() == "host_playing");

  // 3) Ajuste activo, host parado: 20 de 20.
  hostPlaying = false;
  loops = 0;
  const int playedBefore = access.played();
  for (int i = 0; i < 20; ++i)
    access.audition(*note);
  const int played = access.played() - playedBefore;
  std::printf("audicion: loops %d | played %d | gate %s\n", loops, played,
              access.gate().toRawUTF8());
  CHECK(loops == 20);
  CHECK(played == 20);
  CHECK(access.gate() == "played");

  // 4) Nota no reproducible.
  controller.getProject()->getNotes()[0].setMuted(true);
  loops = 0;
  access.audition(*note);
  CHECK(loops == 0);
  CHECK(access.gate() == "note_not_playable");

  std::printf("AuditionGateTests: puertas de audición OK\n");
  return 0;
}
