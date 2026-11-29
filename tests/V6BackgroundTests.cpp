// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V6 (D-406): memoria y escalabilidad background, SOLO con medicion.
//
// Este ejecutable es el banco de la fase. Mide lo que el plan de V6 pide antes
// de tocar nada:
//   1. Coste por cadena al variar notas y bloques (plan + commit por pase).
//   2. Coste aislado de la busqueda `sortedPosition` (y de la expansion de
//      frase, que recorre lo mismo) con muchas notas sucias.
//   3. Memoria que retiene `LastGoodRegistry` por bloque publicado.
//   4. Copias que hace una actualizacion del cache realtime, y que hace la
//      secuencia duplicada que usaba el editor (bind + invalidate).
//
// Los numeros se imprimen; las comprobaciones de comportamiento (mismos
// rangos de commit, mismo audio servido) se quedan como red permanente. Donde
// la medida no justifica un cambio, el handoff lo documenta como NO-GO y este
// fichero conserva la medida como control.
#include "../Source/Audio/RealtimePitchProcessor.h"
#include "../Source/Audio/Render/RenderSafety.h"
#include "../Source/Models/EngineBlocks.h"
#include "../Source/Models/Project.h"
#include "../Source/Plugin/Ara/ProcessedRegionData.h"
#include "../Source/Utils/Core/Constants.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <vector>

namespace {

double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

struct Timing {
  double p50Ms = 0.0;
  double maxMs = 0.0;
};

Timing summarize(std::vector<double> samples) {
  Timing result;
  if (samples.empty())
    return result;
  std::sort(samples.begin(), samples.end());
  result.p50Ms = samples[samples.size() / 2];
  result.maxMs = samples.back();
  return result;
}

// --------------------------------------------------------------- notas falsas

// Notas contiguas (gap = 0) o separadas por `gapFrames` de silencio. Todas
// empiezan en `noteFrames` y se marcan sucias; `dirtyCount` limita cuantas
// quedan sucias (el resto se limpia) para separar el coste del ancla del coste
// del recorrido de notas.
std::vector<Note> makeNotes(int noteCount, int noteFrames, int gapFrames,
                            int dirtyCount) {
  std::vector<Note> notes;
  notes.reserve(static_cast<size_t>(noteCount));
  int start = 0;
  for (int i = 0; i < noteCount; ++i) {
    Note note;
    note.setStartFrame(start);
    note.setEndFrame(start + noteFrames);
    note.setSrcStartFrame(start);
    note.setSrcEndFrame(start + noteFrames);
    note.setMidiNote(60.0f);
    note.setOriginalMidiNote(60.0f);
    if (i < dirtyCount)
      note.markDirty();
    notes.push_back(note);
    start += noteFrames + gapFrames;
  }
  return notes;
}

int totalFramesFor(int noteCount, int noteFrames, int gapFrames) {
  return (noteCount - 1) * (noteFrames + gapFrames) + noteFrames;
}

std::vector<engineBlocks::Block> makeBlocks(int totalFrames, int blockCount) {
  std::vector<engineBlocks::Block> blocks;
  if (blockCount <= 0 || totalFrames <= 0)
    return blocks;
  for (int i = 0; i < blockCount; ++i) {
    engineBlocks::Block block;
    block.startFrame = (totalFrames * i) / blockCount;
    block.endFrame = (totalFrames * (i + 1)) / blockCount;
    block.engine = SynthesisEngineType::Psola;
    if (block.endFrame > block.startFrame)
      blocks.push_back(block);
  }
  return blocks;
}

std::uint64_t hashRanges(const std::vector<engineBlocks::CommitRange> &ranges) {
  std::uint64_t hash = 1469598103934665603ull;
  auto mix = [&hash](std::uint64_t value) {
    hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
  };
  mix(ranges.size());
  for (const auto &range : ranges) {
    mix(static_cast<std::uint64_t>(range.startFrame));
    mix(static_cast<std::uint64_t>(range.endFrame));
  }
  return hash;
}

// ------------------------------------------------------- 1. coste por cadena

// Un pase hace lo mismo que `IncrementalSynthesizer::synthesizeRegion` en su
// parte de metadatos: `buildPlan` sobre la ventana del bloque y
// `commitRangesForNotes` sobre el plan. Repetirlo por bloque es el coste por
// cadena que V6 quiere saber si merece un contexto compartido.
void measureChainCost() {
  struct Case {
    int notes;
    int blocks;
  };
  const Case cases[] = {{200, 1},  {200, 16},  {200, 64},
                        {2000, 1}, {2000, 16}, {2000, 64},
                        {8000, 1}, {8000, 16}, {8000, 64}};

  std::printf("\n== coste por cadena (plan + commit por bloque) ==\n");
  std::printf("%8s %8s %12s %12s %10s\n", "notas", "bloques", "total_p50_ms",
              "bloque_max_ms", "alloc_B");

  for (const auto &testCase : cases) {
    const int noteFrames = 40;
    const int gapFrames = 40;
    const int totalFrames =
        totalFramesFor(testCase.notes, noteFrames, gapFrames);
    auto notes = makeNotes(testCase.notes, noteFrames, gapFrames,
                           testCase.notes);
    const auto blocks = makeBlocks(totalFrames, testCase.blocks);
    const int hop = HOP_SIZE;
    juce::AudioBuffer<float> source(1, totalFrames * hop);
    source.clear();

    std::vector<double> totals;
    double worstBlockMs = 0.0;
    for (int repetition = 0; repetition < 5; ++repetition) {
      const auto before = v1probe::sampleHeap();
      const double t0 = nowMs();
      double blockWorst = 0.0;
      for (const auto &block : blocks) {
        const double b0 = nowMs();
        const auto windowPlan = engineBlocks::buildPlan(
            notes, block.startFrame, block.endFrame,
            SynthesisEngineType::Psola, source, 48000, hop);
        const auto ranges = engineBlocks::commitRangesForNotes(
            notes, windowPlan, true, -1, -1, block.startFrame,
            block.endFrame);
        blockWorst = std::max(blockWorst, nowMs() - b0);
        CHECK(!ranges.empty() || windowPlan.empty());
      }
      const double elapsed = nowMs() - t0;
      const auto after = v1probe::sampleHeap();
      totals.push_back(elapsed);
      worstBlockMs = std::max(worstBlockMs, blockWorst);
      if (repetition == 4) {
        const auto delta = v1probe::between(before, after);
        const auto timing = summarize(totals);
        std::printf("%8d %8d %12.3f %12.3f %10lld\n", testCase.notes,
                    testCase.blocks, timing.p50Ms, worstBlockMs,
                    delta.available ? delta.bytes : -1LL);
      }
    }
  }

  std::printf("(coste de referencia de un pase completo: ver V2/V5; el plan y\n"
              " el commit son la parte de metadatos)\n");
}

// ---------------------------------------------- 2. sortedPosition / frase

// Aisla lo que el plan de V6 llama "busquedas sortedPosition repetidas": un
// ancla sucia por nota hace una busqueda lineal (y una expansion de frase que
// tambien recorre notas contiguas). Se mide con 1 ancla y con la mitad de las
// notas sucias, en notas contiguas y separadas.
void measureSortedPosition() {
  std::printf("\n== busqueda por ancla (commitRangesForNotes) ==\n");
  std::printf("%8s %8s %8s %10s %10s  %s\n", "notas", "gap", "sucias",
              "p50_ms", "max_ms", "huella_de_rangos");

  const int noteCount = 8000;
  const int noteFrames = 40;
  // V6 (D-406): las huellas son las del baseline cuadratico; el indice
  // precomputado tiene que devolver EXACTAMENTE los mismos rangos.
  struct Expected {
    int dirty;
    int gap;
    std::uint64_t hash;
  };
  const Expected expected[] = {
      {1, 0, 0x78603d130649c15dull},
      {1, 40, 0x78603d130644a311ull},
      {noteCount / 2, 0, 0x78603d130649c15dull},
      {noteCount / 2, 40, 0x40191e3f18bc3300ull},
  };

  for (const auto &testCase : expected) {
    const int totalFrames =
        totalFramesFor(noteCount, noteFrames, testCase.gap);
    auto notes = makeNotes(noteCount, noteFrames, testCase.gap, testCase.dirty);
    auto plan = makeBlocks(totalFrames, 1);
    std::vector<double> times;
    std::uint64_t rangesHash = 0;
    for (int repetition = 0; repetition < 5; ++repetition) {
      const double t0 = nowMs();
      const auto ranges = engineBlocks::commitRangesForNotes(
          notes, plan, true, -1, -1, 0, totalFrames);
      times.push_back(nowMs() - t0);
      rangesHash = hashRanges(ranges);
    }
    const auto timing = summarize(times);
    std::printf("%8d %8d %8d %10.3f %10.3f  %016llx\n", noteCount,
                testCase.gap, testCase.dirty, timing.p50Ms, timing.maxMs,
                static_cast<unsigned long long>(rangesHash));
    CHECK(rangesHash == testCase.hash);
  }
}

// ------------------------------------------------------- copia de F0 / voiced

// El plan de V6 se pregunta si merece la pena compartir sourceF0/sourceVoiced
// por cadena. La primitiva es la copia que hace `synthesizeRegion`: el F0 del
// ARCHIVO entero (no del bloque) y su mascara, una vez por pase. Se mide con un
// archivo de 5 min a 48 kHz, hop 512, que es el caso largo realista.
void measureF0CopyPrimitive() {
  std::printf("\n== copia de sourceF0/sourceVoiced por pase (primitiva) ==\n");
  const int frames = (5 * 60 * 48000) / HOP_SIZE;
  std::vector<float> f0(static_cast<size_t>(frames), 220.0f);
  std::vector<std::uint8_t> voiced(static_cast<size_t>(frames), 1);
  std::vector<float> f0Destination;
  std::vector<std::uint8_t> voicedDestination;
  const long long bytes =
      static_cast<long long>(frames) * (sizeof(float) + sizeof(std::uint8_t));

  std::vector<double> times;
  for (int repetition = 0; repetition < 5; ++repetition) {
    const double t0 = nowMs();
    for (int block = 0; block < 64; ++block) {
      f0Destination = f0;
      voicedDestination = voiced;
    }
    times.push_back(nowMs() - t0);
    CHECK(f0Destination.size() == f0.size());
    CHECK(voicedDestination.size() == voiced.size());
  }
  const auto timing = summarize(times);
  std::printf("5 min: %d tramas, %lld B por bloque; 64 bloques p50=%.3f ms "
              "max=%.3f ms (%.2f MB copiados)\n",
              frames, bytes, timing.p50Ms, timing.maxMs,
              static_cast<double>(bytes) * 64.0 / (1024.0 * 1024.0));
}

// ------------------------------------------------ publicacion ARA: copia vs move

void measureAraPayloadCopies() {
  std::printf("\n== publicacion ARA: copia vs movimiento ==\n");
  const int samples = 1000000;
  const int channels = 2;
  juce::AudioBuffer<float> buffer(channels, samples);
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < samples; ++i)
      buffer.setSample(ch, i, 0.25f + 0.001f * static_cast<float>(i % 97));
  const long long audioBytes =
      static_cast<long long>(samples) * channels * sizeof(float);

  long long copyBytes = -1;
  {
    auto payload = std::make_shared<ara_publication::ProcessedRegionData>();
    const auto before = v1probe::sampleHeap();
    payload->setAudio(buffer, 44100.0, 0);
    const auto after = v1probe::sampleHeap();
    const auto delta = v1probe::between(before, after);
    copyBytes = delta.available ? delta.bytes : -1;
    CHECK(payload->audio.getNumSamples() == samples);
    CHECK(payload->audio.getNumChannels() == channels);
    CHECK(payload->audio.getSample(1, 12345) == buffer.getSample(1, 12345));
    CHECK(payload->hasAudio());
  }

  long long moveBytes = -1;
  {
    juce::AudioBuffer<float> source;
    source.makeCopyOf(buffer);
    const float expected = source.getSample(1, 12345);
    auto payload = std::make_shared<ara_publication::ProcessedRegionData>();
    const auto before = v1probe::sampleHeap();
    payload->setAudio(std::move(source), 44100.0, 0);
    const auto after = v1probe::sampleHeap();
    const auto delta = v1probe::between(before, after);
    moveBytes = delta.available ? delta.bytes : -1;
    // El dueno cede el buffer: no queda una segunda copia viva.
    CHECK(source.getNumSamples() == 0);
    CHECK(source.getNumChannels() == 0);
    CHECK(payload->audio.getNumSamples() == samples);
    CHECK(payload->audio.getSample(1, 12345) == expected);
    CHECK(payload->hasAudio());
  }

  std::printf("region=%lld B de audio: copia=%+lld B  movimiento=%+lld B\n",
              audioBytes, copyBytes, moveBytes);
  if (copyBytes >= 0 && moveBytes >= 0) {
    CHECK(copyBytes >= audioBytes);   // la copia existe
    CHECK(moveBytes < audioBytes / 2); // el movimiento no la repite
  }
}

// ------------------------------------------------ 3. last-good por bloque

void measureLastGoodRetention() {
  std::printf("\n== last-good: memoria retenida por bloque ==\n");
  const int sampleCounts[] = {4096, 1000000, 4000000};
  for (int samples : sampleCounts) {
    renderSafety::LastGoodRegistry registry;
    renderSafety::LastGoodRegistry::Stamp stamp;
    stamp.revision = 1;
    stamp.sourceEpoch = 2;
    stamp.startFrame = 0;
    stamp.endFrame = samples / HOP_SIZE;
    const auto before = v1probe::sampleHeap();
    registry.publish(stamp);
    const auto after = v1probe::sampleHeap();
    const auto delta = v1probe::between(before, after);
    std::printf("bloque=%8d muestras  retenido=%+lld B (control: %lld B de "
                "audio)\n",
                samples, delta.available ? delta.bytes : -1LL,
                static_cast<long long>(samples) * 2 * sizeof(float));
    CHECK(registry.size() == 1);
    CHECK(registry.isValid(stamp));
    // V6 (D-406): el sello no arrastra el audio: ni el bloque grande.
    if (delta.available)
      CHECK(delta.bytes < 4096);
  }
}

// ------------------------------------------ 4. copias del cache realtime

Project makeConstantProject(int numSamples, int channels, float value) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = 44100;
  audio.waveform.setSize(channels, numSamples);
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < numSamples; ++i)
      audio.waveform.setSample(ch, i, value);
  return project;
}

void measureRealtimeRefreshCopies() {
  std::printf("\n== cache realtime: copias por actualizacion ==\n");
  const int seconds = 30;
  auto project = makeConstantProject(44100 * seconds, 1, 0.1f);
  const long long waveformBytes =
      static_cast<long long>(project.getAudioData().waveform.getNumSamples()) *
      project.getAudioData().waveform.getNumChannels() * sizeof(float);

  // Lo que hace `IMainView::bindRealtimeProcessor` desde V6: `setProject`
  // refresca. Una actualizacion = UN snapshot.
  {
    RealtimePitchProcessor processor;
    processor.prepareToPlay(44100.0, 64);
    CHECK(processor.snapshotCount() == 0);
    processor.setProject(&project);
    processor.waitForPendingUpdate();
    std::printf("bind (setProject)      : snapshots=%llu bytes=%llu "
                "(waveform=%lld B)\n",
                static_cast<unsigned long long>(processor.snapshotCount()),
                static_cast<unsigned long long>(processor.snapshotBytes()),
                waveformBytes);
    CHECK(processor.snapshotCount() == 1);
    CHECK(processor.snapshotBytes() ==
          static_cast<std::uint64_t>(waveformBytes));
    CHECK(processor.isReady());
  }

  // Control: la secuencia que usaba el editor (bind + un `invalidate()` extra)
  // copiaba el waveform entero dos veces. El SourceGuard realtime-refresh
  // impide que la segunda vuelva; este control sigue midiendo lo que costaba.
  {
    RealtimePitchProcessor processor;
    processor.prepareToPlay(44100.0, 64);
    processor.setProject(&project);
    processor.invalidate();
    processor.waitForPendingUpdate();
    std::printf("bind + invalidate extra: snapshots=%llu bytes=%llu\n",
                static_cast<unsigned long long>(processor.snapshotCount()),
                static_cast<unsigned long long>(processor.snapshotBytes()));
    CHECK(processor.snapshotCount() == 2);
    CHECK(processor.snapshotBytes() ==
          static_cast<std::uint64_t>(waveformBytes) * 2);
    CHECK(processor.isReady());
  }

  // El refresco unico sigue sirviendo el audio nuevo, no el anterior: se
  // cambia la onda en sitio (como un commit del sintetizador) y se vuelve a
  // enlazar; el cache publicado debe ser el nuevo.
  {
    RealtimePitchProcessor processor;
    processor.prepareToPlay(44100.0, 64);
    processor.setProject(&project);
    processor.waitForPendingUpdate();
    CHECK(processor.isReady());
    juce::AudioBuffer<float> input(1, 64), output(1, 64);
    juce::AudioPlayHead::PositionInfo position;
    position.setIsPlaying(true);
    position.setTimeInSamples(0);
    processor.processBlock(input, output, &position);
    CHECK(std::abs(output.getSample(0, 0) - 0.1f) < 1.0e-4f);

    auto &waveform = project.getAudioData().waveform;
    for (int i = 0; i < waveform.getNumSamples(); ++i)
      waveform.setSample(0, i, -0.4f);
    processor.setProject(&project); // el unico refresco
    processor.waitForPendingUpdate();
    CHECK(processor.snapshotCount() == 2);
    input.clear();
    for (int i = 0; i < 16; ++i) { // cubre el fade de 512
      position.setTimeInSamples(i * 64);
      processor.processBlock(input, output, &position);
    }
    CHECK(std::abs(output.getSample(0, 63) + 0.4f) < 1.0e-3f);
  }
}

} // namespace

int main() {
  juce::MessageManager::getInstance();
  measureChainCost();
  measureSortedPosition();
  measureF0CopyPrimitive();
  measureLastGoodRetention();
  measureRealtimeRefreshCopies();
  measureAraPayloadCopies();
  std::printf("\nV6 background measurements done\n");
  return 0;
}
