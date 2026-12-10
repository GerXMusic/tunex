// 0.5.13 (D-504): el slider de altura de onda cambia el dibujo de verdad.
//
// Criterio escrito ANTES de medir:
//   - Con la misma nota y vista, la silueta de onda al 400 % ocupa mas pixeles
//     que al 25 % (dibujo real, no solo el valor del slider).
//   - El valor del slider del workspace y el gain del piano roll coinciden.

#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/UI/PianoRollWorkspaceView.h"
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
  const int frames = 80;
  audio.waveform.setSize(1, frames * HOP_SIZE);
  audio.originalWaveform.setSize(1, frames * HOP_SIZE);
  for (int i = 0; i < frames * HOP_SIZE; ++i) {
    const float value = 0.5f * std::sin(0.03f * static_cast<float>(i));
    audio.waveform.setSample(0, i, value);
    audio.originalWaveform.setSample(0, i, value);
  }
  audio.melSpectrogram.assign(frames, std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(frames, 220.0f);
  audio.voicedMask.assign(frames, true);
  Note note(10, 60, 57.0f);
  note.setSrcStartFrame(10);
  note.setSrcEndFrame(60);
  note.setOriginalMidiNote(57.0f);
  note.setDeltaPitch(std::vector<float>(50, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  return project;
}

int paintedPixels(PianoRollComponent &roll) {
  const auto image = roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
  int count = 0;
  for (int y = 0; y < image.getHeight(); ++y)
    for (int x = 0; x < image.getWidth(); ++x) {
      const auto colour = image.getPixelAt(x, y);
      // La silueta clara de la onda destaca sobre el fondo oscuro del canvas.
      if (colour.getBrightness() > 0.55f && colour.getAlpha() > 0)
        ++count;
    }
  return count;
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;

  Project project = makeProject();
  PianoRollComponent roll;
  roll.setProject(&project);
  roll.setSize(900, 520);
  roll.fitPitchRangeToView(50.0f, 65.0f);

  roll.setWaveformVisualGain(0.25f);
  const int thin = paintedPixels(roll);
  roll.setWaveformVisualGain(4.0f);
  const int thick = paintedPixels(roll);
  std::printf("altura de onda: 25%%=%d px, 400%%=%d px\n", thin, thick);
  CHECK(thick > thin);

  PianoRollWorkspaceView view(roll);
  view.setSize(900, 560);
  view.setWaveformVisualGain(2.0f);
  CHECK(std::abs(roll.getWaveformVisualGain() - 2.0f) < 0.001f);
  CHECK(std::abs(view.getWaveformHeightSliderValue() - 200.0f) < 0.5f);

  // 0.5.14 (D-505): la altura de onda tambien manda en las capas cacheadas de
  // items vecinos. Con un proyecto activo vacio y un vecino con nota, el
  // unico dibujo de nota es el de la capa; el gain debe cambiarlo igual.
  {
    Project empty;
    empty.getAudioData().sampleRate = 48000;
    empty.getAudioData().waveform.setSize(1, 80 * HOP_SIZE);
    empty.getAudioData().originalWaveform.setSize(1, 80 * HOP_SIZE);
    empty.getAudioData().melSpectrogram.assign(80, std::vector<float>(NUM_MELS, 1.0f));
    empty.getAudioData().denseF0.assign(80, 220.0f);
    empty.getAudioData().voicedMask.assign(80, true);
    Project neighbour = makeProject();

    auto previews = std::make_shared<std::vector<MainViewRegionPreview>>();
    MainViewRegionPreview preview;
    preview.key = "neighbour";
    preview.active = false;
    preview.pinned = false;
    preview.hasContent = true;
    preview.project = &neighbour;
    preview.startSeconds = 0.0;
    preview.endSeconds = 10.0;
    preview.sourceStartSeconds = 0.0;
    preview.sourceEndSeconds = 10.0;
    preview.projectHostOffsetSeconds = 0.0;
    previews->push_back(preview);

    PianoRollComponent layerRoll;
    layerRoll.setProject(&empty);
    layerRoll.setSize(900, 520);
    layerRoll.setScrollX(0.0);
    layerRoll.setPixelsPerSecond(100.0f);
    layerRoll.setPixelsPerSemitone(20.0f);
    layerRoll.setRegionPreviews(previews);
    layerRoll.setWaveformVisualGain(1.0f);
    const int normalNeighbour = paintedPixels(layerRoll);
    layerRoll.setWaveformVisualGain(0.25f);
    const int thinNeighbour = paintedPixels(layerRoll);
    std::printf("capa vecina: 100%%=%d px, 25%%=%d px\n", normalNeighbour,
                thinNeighbour);
    CHECK(thinNeighbour < normalNeighbour);
  }

  std::printf("WaveformHeightTests passed\n");
  return 0;
}
