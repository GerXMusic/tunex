// 0.5.21 (V1): con Pitch Offset global, los blobs y la curva F0 del mismo
// proyecto tienen que dibujarse a la misma altura visible.
//
// Criterio escrito ANTES de medir:
//   - Proyecto sintetico con nota estable (MIDI 60), F0 real, voz, energia y
//     frames no vacios.
//   - Se mide por la ruta real de dibujo (snapshot de PianoRollComponent):
//     centro del blob azul y centro de la curva blanca en el frame central.
//   - A 0 st coinciden dentro de 1 px.
//   - A -12 st la curva se dibuja 12 st mas abajo que el blob (12 * px/st),
//     con tolerancia de 1 px. Antes del parche el blob se queda en MIDI 60:
//     este CHECK es el rojo esperado de V1.

#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

constexpr int kSampleRate = 48000;
constexpr int kHop = HOP_SIZE;
constexpr int kTotalFrames = 240;
constexpr int kNoteStart = 50;
constexpr int kNoteEnd = 150;
constexpr int kProbeFrame = 100;
constexpr float kMidi = 60.0f;

float midiHz(float midi) {
  return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
}

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  juce::AudioBuffer<float> buffer(1, kTotalFrames * kHop);
  double phase = 0.0;
  for (int i = 0; i < buffer.getNumSamples(); ++i) {
    const int frame = i / kHop;
    float value = 0.0f;
    if (frame >= kNoteStart && frame < kNoteEnd) {
      phase += 2.0 * 3.14159265358979323846 * midiHz(kMidi) / kSampleRate;
      value = 0.3f * static_cast<float>(std::sin(phase));
    } else {
      phase = 0.0;
    }
    buffer.setSample(0, i, value);
  }
  audio.originalWaveform.makeCopyOf(buffer);
  audio.waveform.makeCopyOf(buffer);
  audio.melSpectrogram.assign(static_cast<size_t>(kTotalFrames),
                              std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.rawF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.cleanedF0.assign(static_cast<size_t>(kTotalFrames), 0.0f);
  audio.voicedMask.assign(static_cast<size_t>(kTotalFrames), false);
  for (int f = kNoteStart; f < kNoteEnd; ++f) {
    audio.voicedMask[static_cast<size_t>(f)] = true;
    audio.denseF0[static_cast<size_t>(f)] = midiHz(kMidi);
    audio.rawF0[static_cast<size_t>(f)] = midiHz(kMidi);
    audio.cleanedF0[static_cast<size_t>(f)] = midiHz(kMidi);
  }
  Note note(kNoteStart, kNoteEnd, kMidi);
  note.setSrcStartFrame(kNoteStart);
  note.setSrcEndFrame(kNoteEnd);
  note.setOriginalMidiNote(kMidi);
  note.setDeltaPitch(std::vector<float>(kNoteEnd - kNoteStart, 0.0f));
  note.setOriginalDeltaPitch(note.getDeltaPitch());
  project.addNote(note);
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  return project;
}

struct Measured {
  bool blobFound = false;
  bool curveFound = false;
  float blobCentreY = -1.0f;
  float curveCentreY = -1.0f;
};

bool isBlobPixel(juce::Colour c) {
  return c.getBlue() > 70 && c.getBlue() > c.getRed() + 25 &&
         c.getBlue() >= c.getGreen();
}

bool isCurvePixel(juce::Colour c) {
  return c.getRed() > 200 && c.getGreen() > 200 && c.getBlue() > 200;
}

Measured measure(PianoRollComponent &roll) {
  Measured result;
  const auto image =
      roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
  const int x = static_cast<int>(std::lround(
      PianoRollComponent::pianoKeysWidth +
      framesToSeconds(kProbeFrame) * roll.getPixelsPerSecond() -
      roll.getScrollX()));

  int blobTop = 1000000;
  int blobBottom = -1;
  int curveTop = 1000000;
  int curveBottom = -1;
  double curveSum = 0.0;
  int curveCount = 0;
  for (int y = PianoRollComponent::headerHeight; y < image.getHeight(); ++y) {
    const auto colour = image.getPixelAt(x, y);
    if (isBlobPixel(colour)) {
      blobTop = std::min(blobTop, y);
      blobBottom = std::max(blobBottom, y);
    }
    if (isCurvePixel(colour)) {
      curveTop = std::min(curveTop, y);
      curveBottom = std::max(curveBottom, y);
      curveSum += static_cast<double>(y);
      ++curveCount;
    }
  }
  if (blobBottom >= blobTop) {
    result.blobFound = true;
    result.blobCentreY = 0.5f * static_cast<float>(blobTop + blobBottom);
  }
  if (curveCount > 0) {
    result.curveFound = true;
    result.curveCentreY = static_cast<float>(curveSum / curveCount);
  }
  std::printf("x=%d blob=%d..%d (centro %.2f) curva=%d..%d (centro %.2f)\n",
              x, blobTop, blobBottom, result.blobCentreY, curveTop,
              curveBottom, result.curveCentreY);
  return result;
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  std::setvbuf(stdout, nullptr, _IONBF, 0);

  Project project = makeProject();
  PianoRollComponent roll;
  roll.setSize(900, 520);
  roll.setProject(&project);
  roll.setPixelsPerSecond(100.0f);
  roll.fitPitchRangeToView(40.0f, 70.0f);
  roll.setScrollX(0.0);

  const float pps = roll.getPixelsPerSemitone();
  std::printf("pixelsPerSemitone=%.3f\n", pps);

  project.setGlobalPitchOffset(0.0f);
  const Measured zero = measure(roll);
  CHECK(zero.blobFound);
  CHECK(zero.curveFound);
  const float diff0 = zero.curveCentreY - zero.blobCentreY;
  std::printf("offset=0 st: curva - blob = %.2f px (lim 1 px)\n", diff0);
  CHECK(std::abs(diff0) <= 1.0f);

  project.setGlobalPitchOffset(-12.0f);
  const Measured down = measure(roll);
  CHECK(down.blobFound);
  CHECK(down.curveFound);
  const float diff12 = down.curveCentreY - down.blobCentreY;
  const float expected = 12.0f * pps;
  std::printf("offset=-12 st: curva - blob = %.2f px, esperado %.2f px "
              "(12 st; lim 1 px) -> %s\n",
              diff12, expected,
              std::abs(std::abs(diff12) - expected) <= 1.0f ? "desfase 12 st"
                                                            : "alineado");
  // Regresion: el blob debe acompanar a la curva; en la base falla (rojo V1).
  CHECK(std::abs(diff12) <= 1.0f);

  std::printf("PitchOffsetUiTests: en verde\n");
  return 0;
}
