// A2 (D-411) - zoom-out sin lag: medicion de pintura con control.
//
// Criterio escrito ANTES de medir:
//   - Proyecto sintetico de 300 notas de 0,8 s (una cancion de ~4 min),
//     pintado en un piano roll de 1600x900 a 5 niveles de zoom, del detalle
//     (500 px/s) a la cancion entera (el zoom-out minimo del componente, que
//     muestra el timeline completo).
//   - Por nivel se mide: notas visibles, ms de pintura (media y maximo de 5
//     pasadas tras un calentamiento) y heap por pasada (operador new del
//     ejecutable: bytes y numero de allocations).
//   - El defecto es que el coste por nota depende de su longitud en muestras.
//     Al alejar crecen las notas visibles y el coste por frame se dispara:
//     el criterio es bytes por nota visible y ms totales acotados en el
//     zoom-out, con el zoom de detalle como control.
//   - Tope acordado: en la vista de cancion entera, <= 32 KB de heap por nota
//     visible y <= 40 ms por pasada. Choca con el baseline y no depende de la
//     velocidad de la maquina.
//
// Baseline medido el 2026-11-29 (antes del arreglo), 300 notas visibles en la
// vista de cancion entera: ver la salida del ejecutable en el informe de A2.

#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/PianoRollComponent.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

// --- Medida de heap: el operador new de este ejecutable -------------------
namespace {
std::atomic<long long> gAllocCount{0};
std::atomic<long long> gAllocBytes{0};
std::atomic<bool> gCounting{false};

struct CountingScope {
  CountingScope() {
    gAllocCount.store(0, std::memory_order_relaxed);
    gAllocBytes.store(0, std::memory_order_relaxed);
    gCounting.store(true, std::memory_order_relaxed);
  }
  ~CountingScope() { gCounting.store(false, std::memory_order_relaxed); }
};
} // namespace

void *operator new(std::size_t size) {
  if (gCounting.load(std::memory_order_relaxed)) {
    gAllocCount.fetch_add(1, std::memory_order_relaxed);
    gAllocBytes.fetch_add(static_cast<long long>(size),
                          std::memory_order_relaxed);
  }
  void *p = std::malloc(size == 0 ? 1 : size);
  if (p == nullptr)
    throw std::bad_alloc();
  return p;
}
void *operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

namespace {

constexpr int kNoteCount = 300;
constexpr double kNoteSeconds = 0.8;
constexpr double kGapSeconds = 0.05;
constexpr double kSampleRate = 44100.0; // SAMPLE_RATE del proyecto
constexpr int kWidth = 1600;
constexpr int kHeight = 900;

struct ZoomLevel {
  const char *name;
  float requestedPps;
};

// Senal cantada sintetica: portadora de tres armonicos con AM lenta y una
// rampa de ataque/relajacion por nota, para que la envolvente tenga forma.
std::vector<float> makeSong(int totalSamples, double seconds) {
  std::vector<float> samples(static_cast<size_t>(totalSamples), 0.0f);
  const int noteSamples = static_cast<int>(kNoteSeconds * kSampleRate);
  for (int i = 0; i < totalSamples; ++i) {
    const double t = static_cast<double>(i) / kSampleRate;
    const double local =
        std::fmod(t, kNoteSeconds + kGapSeconds) / kNoteSeconds;
    if (local >= 1.0)
      continue; // hueco de silencio entre notas
    const double ramp = std::min(1.0, std::min(local / 0.04, (1.0 - local) / 0.06));
    const double am = 0.30 + 0.20 * std::sin(2.0 * 3.14159265358979323846 *
                                              2.0 * local);
    const double carrier =
        std::sin(2.0 * 3.14159265358979323846 * 190.0 * t) +
        0.5 * std::sin(2.0 * 3.14159265358979323846 * 380.0 * t) +
        0.25 * std::sin(2.0 * 3.14159265358979323846 * 570.0 * t);
    samples[static_cast<size_t>(i)] =
        static_cast<float>(ramp * am * carrier * 0.35);
  }
  (void)seconds;
  (void)noteSamples;
  return samples;
}

Project makeProject() {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = kSampleRate;
  const double totalSeconds =
      kNoteCount * (kNoteSeconds + kGapSeconds) + kGapSeconds;
  const int totalSamples = static_cast<int>(totalSeconds * kSampleRate);
  const auto signal = makeSong(totalSamples, totalSeconds);
  audio.originalWaveform.setSize(1, totalSamples);
  audio.originalWaveform.copyFrom(0, 0, signal.data(), totalSamples);
  audio.waveform.setSize(1, totalSamples);
  audio.waveform.copyFrom(0, 0, signal.data(), totalSamples);

  for (int i = 0; i < kNoteCount; ++i) {
    const double startSeconds = i * (kNoteSeconds + kGapSeconds) + 0.05;
    const int startFrame = secondsToFrames(static_cast<float>(startSeconds));
    const int endFrame = secondsToFrames(
        static_cast<float>(startSeconds + kNoteSeconds - 0.05));
    const float midi = 55.0f + static_cast<float>(i % 12);
    Note note(startFrame, endFrame, midi);
    note.setOriginalMidiNote(midi);
    note.setDeltaPitch(std::vector<float>(
        static_cast<size_t>(std::max(1, endFrame - startFrame)), 0.0f));
    note.setOriginalDeltaPitch(note.getDeltaPitch());
    project.addNote(note);
  }
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  return project;
}

int countVisibleNotes(const Project &project, double scrollX, float pps,
                      double widthPixels) {
  const double visibleStart = scrollX / pps;
  const double visibleEnd = (scrollX + widthPixels) / pps;
  int visible = 0;
  for (const auto &note : project.getNotes()) {
    if (note.isRest())
      continue;
    const double start = framesToSeconds(note.getVisualStartFrame());
    const double end = framesToSeconds(note.getVisualEndFrame());
    if (end < visibleStart || start > visibleEnd)
      continue;
    ++visible;
  }
  return visible;
}

double nowMs() {
  return static_cast<double>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count()) /
         1000.0;
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  std::printf("A2: zoom-out del piano roll, 300 notas de 0,8 s\n");

  auto project = makeProject();
  PianoRollComponent pianoRoll;
  pianoRoll.setSize(kWidth, kHeight);
  pianoRoll.setProject(&project);

  juce::Image image(juce::Image::ARGB, kWidth, kHeight, true);
  auto paintOnce = [&pianoRoll, &image] {
    juce::Graphics g(image);
    pianoRoll.paint(g);
  };

  const ZoomLevel levels[] = {
      {"detalle 500 px/s", 500.0f},
      {"media 300 px/s", 300.0f},
      {"lejos 120 px/s", 120.0f},
      {"muy lejos 40 px/s", 40.0f},
      {"cancion entera", 0.0f}, // 0 -> zoom-out minimo del componente
  };

  constexpr int kMeasuredPaints = 5;
  std::vector<long long> allocations;
  std::vector<long long> bytes;
  std::vector<double> meanMs;
  std::vector<int> visible;

  for (const auto &level : levels) {
    pianoRoll.setPixelsPerSecond(level.requestedPps > 0.0f
                                     ? level.requestedPps
                                     : MIN_PIXELS_PER_SECOND);
    pianoRoll.setScrollX(0.0);
    const float pps = pianoRoll.getPixelsPerSecond();
    const int visibleNotes =
        countVisibleNotes(project, pianoRoll.getScrollX(), pps, kWidth);

    paintOnce(); // calentamiento (fuentes, curvas, waveform)
    pianoRoll.resetPaintStats();
    long long allocs = 0;
    long long allocBytes = 0;
    {
      CountingScope scope;
      paintOnce();
      allocs = gAllocCount.load();
      allocBytes = gAllocBytes.load();
    }
    pianoRoll.resetPaintStats();
    double totalMs = 0.0;
    for (int i = 0; i < kMeasuredPaints; ++i) {
      const double start = nowMs();
      paintOnce();
      totalMs += nowMs() - start;
    }

    allocations.push_back(allocs);
    bytes.push_back(allocBytes);
    meanMs.push_back(totalMs / static_cast<double>(kMeasuredPaints));
    visible.push_back(visibleNotes);
    std::printf("A2 %-18s pps=%7.2f notas=%4d  %7.2f ms/paint  "
                "%8lld allocs  %10lld B  %8.1f B/nota\n",
                level.name, pps, visibleNotes,
                meanMs.back(), allocs, allocBytes,
                visibleNotes > 0 ? static_cast<double>(allocBytes) / visibleNotes
                                 : 0.0);
  }

  // Control: el zoom de detalle tiene pocas notas; la vista de cancion las
  // tiene casi todas. El coste por nota visible es lo que no puede crecer.
  const double bytesPerNoteDetail =
      visible[0] > 0 ? static_cast<double>(bytes[0]) / visible[0] : 0.0;
  const double bytesPerNoteSong =
      visible[4] > 0 ? static_cast<double>(bytes[4]) / visible[4] : 0.0;
  std::printf("A2 control: B/nota detalle=%.1f cancion=%.1f\n",
              bytesPerNoteDetail, bytesPerNoteSong);

  CHECK(visible.front() < visible.back());
  CHECK(visible.back() == kNoteCount);
  CHECK(bytesPerNoteSong <= 32.0 * 1024.0);
  CHECK(meanMs.back() <= 40.0);

  // Diagnostico (no es criterio): cuanto de la vista de cancion entera es la
  // waveform de las notas y cuanto el resto del lienzo. Sin muestras, la nota
  // cae en la rama de barra plana de siempre y no se construye envolvente.
  {
    const double start = nowMs();
    for (int i = 0; i < 3; ++i)
      paintOnce();
    const double withWave = (nowMs() - start) / 3.0;
    project.getAudioData().waveform.setSize(1, 0);
    project.getAudioData().originalWaveform.setSize(1, 0);
    paintOnce();
    const double startNoWave = nowMs();
    for (int i = 0; i < 3; ++i)
      paintOnce();
    const double withoutWave = (nowMs() - startNoWave) / 3.0;
    std::printf("A2 diagnostico cancion entera: con waveform %.2f ms, "
                "sin waveform %.2f ms\n",
                withWave, withoutWave);
  }

  std::printf("A2: PianoRollZoomPerfTests en verde\n");
  return 0;
}
