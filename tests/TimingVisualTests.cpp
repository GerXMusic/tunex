// 0.6.1: tras una edicion de tiempo, el audio renderizado de 0.6.0 vive en
// audioData.waveform en coordenadas de DESTINO; la mascara de voz, la
// acustica de origen y la curva F0 siguen teniendo su parte de fuente. El
// dibujo no puede leer el tramo de fuente sobre la onda de destino:
//   - NoteRenderer debe muestrear la onda de destino (ya estirada) cuando el
//     render de la nota esta al dia; antes del render usa la fuente original
//     estirada al ancho visual.
//   - PitchCurveRenderer debe medir la energia en la trama de DESTINO que
//     dibuja, no en la trama de fuente mapeada.
//   - PencilCoverage (rayado/cobertura) debe medir la acustica en la trama de
//     destino; la voz sigue saliendo de sourceFrameFor.
//
// Criterios escritos antes de corregir: los probes de abajo fallan en 0.6.0
// (blob fino donde el render es fuerte, curva cortada donde el render suena)
// y pasan en 0.6.1.

#include "../Source/Domain/PencilCoverage.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iostream>
#include <vector>

namespace {

constexpr int kRate = SAMPLE_RATE; // 44100, igual que el resto del editor
constexpr int kHop = HOP_SIZE;
constexpr int kFrames = 140;
constexpr int kSrcStart = 50;
constexpr int kSrcEnd = 70;
constexpr int kDstStart = 44;
constexpr int kDstEnd = 70;
constexpr float kMidi = 66.0f;

double midiHz(float midi) {
  return 440.0 * std::pow(2.0, (static_cast<double>(midi) - 69.0) / 12.0);
}

void fillTone(juce::AudioBuffer<float> &buffer, int firstFrame, int lastFrame,
              double frequency, float amplitude) {
  const int first = std::max(0, firstFrame * kHop);
  const int last =
      std::min(buffer.getNumSamples(), lastFrame * kHop);
  double phase = 0.0;
  for (int i = first; i < last; ++i) {
    buffer.setSample(
        0, i,
        amplitude * static_cast<float>(
                       std::sin(2.0 * 3.14159265358979323846 * frequency *
                                static_cast<double>(i) / kRate)));
  }
}

void fillNoise(juce::AudioBuffer<float> &buffer, int firstFrame,
               int lastFrame, float amplitude) {
  const int first = std::max(0, firstFrame * kHop);
  const int last = std::min(buffer.getNumSamples(), lastFrame * kHop);
  for (int i = first; i < last; ++i)
    buffer.setSample(0, i, (i & 1) ? amplitude : -amplitude);
}

Project makeProject(bool rendered, bool withPreview = false) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kRate;
  audio.originalWaveform.setSize(1, kFrames * kHop);
  audio.waveform.setSize(1, kFrames * kHop);
  audio.originalWaveform.clear();
  audio.waveform.clear();
  audio.melSpectrogram.assign(static_cast<size_t>(kFrames),
                              std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(static_cast<size_t>(kFrames), 0.0f);
  audio.rawF0.assign(static_cast<size_t>(kFrames), 0.0f);
  audio.cleanedF0.assign(static_cast<size_t>(kFrames), 0.0f);
  audio.f0.assign(static_cast<size_t>(kFrames), 0.0f);
  audio.voicedMask.assign(static_cast<size_t>(kFrames), false);
  const auto hz = static_cast<float>(midiHz(kMidi));
  for (int frame = kSrcStart; frame < kSrcEnd; ++frame) {
    audio.voicedMask[static_cast<size_t>(frame)] = true;
    audio.denseF0[static_cast<size_t>(frame)] = hz;
    audio.rawF0[static_cast<size_t>(frame)] = hz;
    audio.cleanedF0[static_cast<size_t>(frame)] = hz;
  }

  Note note(kSrcStart, kSrcEnd, kMidi);
  note.setOriginalMidiNote(kMidi);
  note.setOriginalDeltaPitch(
      std::vector<float>(kSrcEnd - kSrcStart, 0.0f));
  project.addNote(note);
  Note &n = project.getNotes()[0];
  n.setStartFrame(kDstStart);
  n.setEndFrame(kDstEnd);
  if (withPreview) {
    n.setTimingPreviewStartFrame(static_cast<float>(kDstStart));
    n.setTimingPreviewEndFrame(static_cast<float>(kDstEnd));
  }
  if (rendered)
    n.setRenderedEdit(true);
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  return project;
}

void configureRoll(PianoRollComponent &roll, Project &project) {
  roll.setSize(900, 520);
  roll.setProject(&project);
  roll.setPixelsPerSecond(1000.0f);
  roll.fitPitchRangeToView(58.0f, 74.0f);
  roll.setScrollX(0.0);
}

float screenXForFrame(const PianoRollComponent &roll, int frame) {
  return static_cast<float>(PianoRollComponent::pianoKeysWidth) +
         framesToSeconds(frame) * roll.getPixelsPerSecond() -
         static_cast<float>(roll.getScrollX());
}

float screenYForVisibleMidi(const PianoRollComponent &roll, float visibleMidi) {
  return static_cast<float>(PianoRollComponent::headerHeight) +
         (MAX_MIDI_NOTE - visibleMidi) * roll.getPixelsPerSemitone() +
         roll.getPixelsPerSemitone() * 0.5f -
         static_cast<float>(roll.getScrollY());
}

int blobThicknessAt(const juce::Image &image, const PianoRollComponent &roll,
                    int frame) {
  const int x = static_cast<int>(std::lround(screenXForFrame(roll, frame)));
  const float centreY = screenYForVisibleMidi(roll, kMidi);
  const int row = std::max(4, static_cast<int>(roll.getPixelsPerSemitone()));
  const int top = std::max(PianoRollComponent::headerHeight,
                           static_cast<int>(centreY) - row * 2);
  const int bottom = std::min(image.getHeight() - 1,
                              static_cast<int>(centreY) + row * 2);
  int count = 0;
  for (int y = top; y <= bottom; ++y) {
    const auto c = image.getPixelAt(x, y);
    if (c.getBlue() > 70 && c.getBlue() > c.getRed() + 25 &&
        c.getBlue() >= c.getGreen())
      ++count;
  }
  return count;
}

int whiteCurvePixelsAt(const juce::Image &image, const PianoRollComponent &roll,
                       int frame) {
  const int centreX = static_cast<int>(std::lround(screenXForFrame(roll, frame)));
  const float centreY = screenYForVisibleMidi(roll, kMidi);
  const int row = std::max(4, static_cast<int>(roll.getPixelsPerSemitone()));
  const int top = std::max(PianoRollComponent::headerHeight,
                           static_cast<int>(centreY) - row * 2);
  const int bottom = std::min(image.getHeight() - 1,
                              static_cast<int>(centreY) + row * 2);
  int count = 0;
  for (int x = centreX - 2; x <= centreX + 2; ++x) {
    if (x < 0 || x >= image.getWidth())
      continue;
    for (int y = top; y <= bottom; ++y) {
      const auto c = image.getPixelAt(x, y);
      if (c.getRed() > 185 && c.getGreen() > 185 && c.getBlue() > 185)
        ++count;
    }
  }
  return count;
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  std::setvbuf(stdout, nullptr, _IONBF, 0);

  // ---- A: la onda del blob sale del tramo de destino ya renderizado --------
  {
    Project project = makeProject(/*rendered=*/true);
    auto &audio = project.getAudioData();
    // Fuente: nota de amplitud uniforme.
    fillTone(audio.originalWaveform, kSrcStart, kSrcEnd, midiHz(kMidi), 0.30f);
    // Render en destino: la nota expandida es fuerte al principio (44..50) y
    // queda como cola suave el resto (50..70). El tramo de fuente 50..70 cae
    // sobre la cola: leerlo daria un blob fino en toda la nota.
    fillTone(audio.waveform, kDstStart, 50, midiHz(kMidi), 0.40f);
    fillTone(audio.waveform, 50, kDstEnd, midiHz(kMidi), 0.04f);

    PianoRollComponent roll;
    configureRoll(roll, project);
    const auto image =
        roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
    const int loud = blobThicknessAt(image, roll, 46);
    const int quiet = blobThicknessAt(image, roll, 66);
    const int row = static_cast<int>(roll.getPixelsPerSemitone());
    std::printf("blob destino: grueso=%d px, cola=%d px, fila=%d px\n", loud,
                quiet, row);
    CHECK(loud >= row / 2);
    CHECK(loud > quiet + 2);
  }

  // ---- B: la curva mide energia en la trama de destino que dibuja ----------
  {
    Project project = makeProject(/*rendered=*/true);
    auto &audio = project.getAudioData();
    fillTone(audio.originalWaveform, kSrcStart, kSrcEnd, midiHz(kMidi), 0.30f);
    // Destino: suena 44..50, hay silencio real 50..56 y vuelve a sonar 56..70.
    // La trama de fuente mapeada para 44..50 cae en 50..55 (silencio): medir
    // ahi borraba la linea al principio de la nota expandida.
    fillTone(audio.waveform, kDstStart, 50, midiHz(kMidi), 0.30f);
    fillTone(audio.waveform, 56, kDstEnd, midiHz(kMidi), 0.30f);

    PianoRollComponent roll;
    configureRoll(roll, project);
    const auto image =
        roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
    const int audibleStart = whiteCurvePixelsAt(image, roll, 46);
    const int silentGap = whiteCurvePixelsAt(image, roll, 53);
    std::printf("curva destino: inicio audible=%d px, hueco=%d px\n",
                audibleStart, silentGap);
    CHECK(audibleStart > 0);
    CHECK(silentGap == 0);
  }

  // ---- C: PencilCoverage mide la acustica en destino -----------------------
  {
    Project project = makeProject(/*rendered=*/true);
    auto &audio = project.getAudioData();
    fillTone(audio.waveform, kDstStart, kDstEnd, 180.0, 0.20f);
    // En la trama de fuente 50 (que el mapa destino->origen asocia a 45) hay
    // ruido de alta ZCR; en destino 45 manda el tono limpio.
    fillNoise(audio.waveform, 50, 51, 0.25f);
    Note &note = project.getNotes()[0];
    const bool noisy = PencilCoverage::frameNoisy(project, note, 45);
    const bool coverable = PencilCoverage::frameCoverable(project, note, 45);
    std::printf("pencil destino 45: noisy=%d coverable=%d\n", noisy ? 1 : 0,
                coverable ? 1 : 0);
    CHECK(!noisy);
    CHECK(coverable);
    CHECK(PencilCoverage::frameNoisy(project, note, 50));
  }

  // ---- D: sin render al dia, el preview usa la fuente original --------------
  {
    Project project = makeProject(/*rendered=*/false);
    auto &audio = project.getAudioData();
    fillTone(audio.originalWaveform, kSrcStart, kSrcEnd, midiHz(kMidi), 0.30f);
    // waveform vacio (render pendiente): el preview debe salir de la fuente.
    PianoRollComponent roll;
    configureRoll(roll, project);
    const auto image =
        roll.createComponentSnapshot(roll.getLocalBounds(), true, 1.0f);
    const int row = static_cast<int>(roll.getPixelsPerSemitone());
    const int preview = blobThicknessAt(image, roll, 46);
    const int previewEnd = blobThicknessAt(image, roll, 66);
    std::printf("preview sin render: inicio=%d px, fin=%d px, fila=%d px\n",
                preview, previewEnd, row);
    CHECK(preview >= row / 2);
    CHECK(previewEnd >= row / 2);
  }

  std::cout << "Timing visual tests passed\n";
  return 0;
}
