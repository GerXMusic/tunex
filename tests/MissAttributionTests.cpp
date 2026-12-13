// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.6.1 V2 (estudio): atribucion por etapa del miss in-product. Solo medida.
//
// Uso:
//   MissAttributionTests <models> <wav> <notes.json> [device] [inicio_s] [dur_s]
//
// Reproduce el item real en un Project (onda, mel, F0, 481 notas), marca +2 las
// 82 notas de la ventana, y corre la ruta de sintesis real con el vocoder real.
// Mide: planificacion (llamada -> primera inferencia), intervalo por bloque,
// commit (ultimo store -> fin), y microbenchmarks de hash/copias/cache y de
// publicacion (buildPublishAudio, archivo ARA, thumbnail, copia de Project).
//
// No toca el producto ni cambia defaults.

#include "../Source/Audio/DSP/MelSpectrogram.h"
#include "../Source/Audio/FCPEPitchDetector.h"
#include "../Source/Audio/Render/BlockCacheKey.h"
#include "../Source/Audio/Render/BlockRenderChain.h"
#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Audio/Vocoder.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/EngineBlocks.h"
#include "../Source/Models/Note.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "TestAssert.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double nowMs(Clock::time_point start) { return msSince(start); }

std::vector<float> loadSegment(const juce::File &file, double startSeconds,
                               double lengthSeconds, double &sampleRateOut) {
  juce::AudioFormatManager formats;
  formats.registerBasicFormats();
  std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
  CHECK(reader != nullptr);
  sampleRateOut = reader->sampleRate;
  const auto start = static_cast<juce::int64>(startSeconds * reader->sampleRate);
  const auto length = static_cast<juce::int64>(lengthSeconds * reader->sampleRate);
  CHECK(start >= 0 && length > 0);
  juce::AudioBuffer<float> buffer(1, static_cast<int>(length));
  CHECK(reader->read(&buffer, 0, static_cast<int>(length), start, true, false));
  const float *p = buffer.getReadPointer(0);
  return std::vector<float>(p, p + length);
}

// Copia literal de IncrementalSynthesizer::computeSynthesisRange (privada).
std::pair<int, int> synthRange(const Project &project, int dirtyStart,
                               int dirtyEnd) {
  const auto &mask = project.getAudioData().voicedMask;
  const int total = static_cast<int>(mask.size());
  if (total == 0)
    return {dirtyStart, dirtyEnd};
  dirtyStart = std::max(0, dirtyStart);
  dirtyEnd = std::min(total, dirtyEnd);
  constexpr int kPad = 24, kGap = 16;
  auto voiced = [&](int i) {
    return i >= 0 && i < total && static_cast<bool>(mask[static_cast<size_t>(i)]);
  };
  int start = dirtyStart, back = 0;
  while (start > 0) {
    if (voiced(start - 1)) { --start; back = 0; continue; }
    if (back < kGap) { --start; ++back; continue; }
    break;
  }
  start = std::max(0, start - kPad);
  int end = dirtyEnd, fwd = 0;
  while (end < total) {
    if (voiced(end)) { ++end; fwd = 0; continue; }
    if (fwd < kGap) { ++end; ++fwd; continue; }
    break;
  }
  end = std::min(total, end + kPad);
  return {start, end};
}

struct Watch {
  std::atomic<bool> stop{false};
  std::atomic<bool> running{false};
  std::mutex mutex;
  std::vector<double> schedules;
  std::vector<double> stores;
  std::vector<double> hitTimes;
  Clock::time_point t0;
  IncrementalSynthesizer *synth = nullptr;
};

void watchLoop(Watch *w) {
  int lastCount = -1;
  std::uint64_t lastStores = 0;
  std::uint64_t lastHits = 0;
  while (!w->stop.load(std::memory_order_relaxed)) {
    const int count = renderChain::getVocoderInferenceCallCount();
    if (count != lastCount) {
      lastCount = count;
      std::lock_guard<std::mutex> lock(w->mutex);
      w->schedules.push_back(nowMs(w->t0));
    }
    const auto st = w->synth->getBlockCacheStats();
    if (st.stores != lastStores) {
      lastStores = st.stores;
      std::lock_guard<std::mutex> lock(w->mutex);
      w->stores.push_back(nowMs(w->t0));
    }
    if (st.hits != lastHits) {
      lastHits = st.hits;
      std::lock_guard<std::mutex> lock(w->mutex);
      w->hitTimes.push_back(nowMs(w->t0));
    }
    std::this_thread::sleep_for(std::chrono::microseconds(600));
  }
}

struct PassResult {
  bool ok = false;
  int misses = 0, hits = 0, stores = 0;
  double totalMs = 0.0;
  double planningMs = 0.0;
  double commitMs = 0.0;
  double firstScheduleMs = 0.0;
  std::vector<double> schedules;
  std::vector<double> storesAt;
  std::vector<double> hitTimes;
};

PassResult runPass(IncrementalSynthesizer &synth, Project &project,
                   const char *label) {
  PassResult result;
  const auto before = synth.getBlockCacheStats();
  renderChain::resetVocoderInferenceCallCount();
  Watch watch;
  watch.synth = &synth;
  watch.t0 = Clock::now();
  std::thread watcher(watchLoop, &watch);

  std::atomic<bool> done{false};
  std::atomic<bool> success{false};
  const auto t0 = Clock::now();
  const int callsBefore = renderChain::getVocoderInferenceCallCount();
  synth.synthesizeRegion(nullptr, [&](bool ok) {
    success.store(ok);
    done.store(true);
  });
  std::printf("           [%s] post-call count=%d busy=%d\\n", label,
              renderChain::getVocoderInferenceCallCount() - callsBefore,
              synth.isSynthesizing() ? 1 : 0);
  const double deadline = juce::Time::getMillisecondCounterHiRes() + 240000.0;
  while (!done.load() &&
         juce::Time::getMillisecondCounterHiRes() < deadline)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(4);
  const double total = nowMs(t0);

  watch.stop.store(true);
  watcher.join();
  const auto after = synth.getBlockCacheStats();
  result.ok = success.load();
  result.totalMs = total;
  result.misses = static_cast<int>(after.misses - before.misses);
  result.hits = static_cast<int>(after.hits - before.hits);
  result.stores = static_cast<int>(after.stores - before.stores);
  {
    std::lock_guard<std::mutex> lock(watch.mutex);
    result.schedules = watch.schedules;
    result.storesAt = watch.stores;
    result.hitTimes = watch.hitTimes;
  }
  if (!result.storesAt.empty())
    result.commitMs = total - result.storesAt.back();
  else if (!result.hitTimes.empty())
    result.commitMs = total - result.hitTimes.back();
  if (!result.schedules.empty()) {
    result.firstScheduleMs = result.schedules.front();
    result.planningMs = result.firstScheduleMs;
  }
  std::printf("%-10s ok=%d miss=%d hit=%d store=%d total=%.1f ms "
              "plan=%.1f ms commit=%.1f ms\\n",
              label, result.ok ? 1 : 0, result.misses, result.hits,
              result.stores, result.totalMs, result.planningMs,
              result.commitMs);
  if (result.schedules.size() > 1) {
    std::printf("           intervalos entre llamadas (ms):");
    for (size_t i = 1; i < result.schedules.size(); ++i)
      std::printf(" %.0f", result.schedules[i] - result.schedules[i - 1]);
    std::printf("\\n");
  }
  return result;
}

template <typename Fn> double measureMs(Fn &&fn, int reps = 5) {
  (void)fn();
  std::vector<double> times;
  for (int i = 0; i < reps; ++i) {
    const auto t0 = Clock::now();
    (void)fn();
    times.push_back(msSince(t0));
  }
  std::sort(times.begin(), times.end());
  return times.empty() ? 0.0 : times[times.size() / 2];
}

void setOffsets(Project &project, const std::vector<int> &indices,
                float offset, int dirtyStart, int dirtyEnd) {
  for (int index : indices) {
    auto &note = project.getNotes()[static_cast<size_t>(index)];
    note.setPitchOffset(offset);
    note.markDirty();
  }
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  project.markNoteEditDirtyRange(dirtyStart, dirtyEnd);
}

} // namespace

int main(int argc, char **argv) {
  juce::ScopedJuceInitialiser_GUI gui;
  if (argc < 4) {
    std::printf("MissAttributionTests: herramienta de medida.\\n"
                "  uso: <models> <wav> <notes.json> [device] [inicio_s] "
                "[dur_s]\\n");
    return 0;
  }
  const juce::File models(juce::String::fromUTF8(argv[1]));
  const juce::File wav(juce::String::fromUTF8(argv[2]));
  const juce::File notesFile(juce::String::fromUTF8(argv[3]));
  const juce::String device = argc >= 5 ? juce::String(argv[4]) : "DirectML";
  const double startSeconds = argc >= 6 ? std::atof(argv[5]) : 50.88;
  const double lengthSeconds = argc >= 7 ? std::atof(argv[6]) : 37.925;
  CHECK(models.isDirectory());
  CHECK(wav.existsAsFile());
  CHECK(notesFile.existsAsFile());

  double sampleRate = 48000.0;
  // Margen de contexto: el rango de sintesis se expande a la frase conectada.
  constexpr double kMarginSeconds = 2.0;
  const auto audio = loadSegment(wav, startSeconds - kMarginSeconds,
                                 lengthSeconds + 2.0 * kMarginSeconds,
                                 sampleRate);
  const int totalFrames = static_cast<int>(audio.size()) / HOP_SIZE;
  const int baseFrame = static_cast<int>(
      std::lround((startSeconds - kMarginSeconds) * sampleRate / HOP_SIZE));
  std::printf("Audio: %.3f s, %zu muestras, %.0f Hz, %d tramas\\n",
              lengthSeconds, audio.size(), sampleRate, totalFrames);

  // Analisis real (una vez): mel + F0 del tramo.
  MelSpectrogram melComputer(static_cast<int>(sampleRate), N_FFT, HOP_SIZE,
                             NUM_MELS, FMIN, FMAX);
  auto mel = melComputer.compute(audio.data(), static_cast<int>(audio.size()));
  CHECK(!mel.empty());
  FCPEPitchDetector fcpe;
  CHECK(fcpe.loadModel(models.getChildFile("fcpe.onnx"),
                       models.getChildFile("mel_filterbank.bin"),
                       models.getChildFile("cent_table.bin")));
  auto f0 = fcpe.extractF0(audio.data(), static_cast<int>(audio.size()),
                           static_cast<int>(sampleRate));
  CHECK(!f0.empty());
  mel.resize(static_cast<size_t>(totalFrames));
  f0.resize(static_cast<size_t>(totalFrames), 0.0f);
  for (auto &row : mel)
    if (static_cast<int>(row.size()) != NUM_MELS)
      row.resize(NUM_MELS, 0.0f);

  // Proyecto con el item real y las 481 notas del editor.
  Project project;
  auto &data = project.getAudioData();
  data.sampleRate = static_cast<int>(sampleRate);
  data.waveform.setSize(1, static_cast<int>(audio.size()));
  data.originalWaveform.setSize(1, static_cast<int>(audio.size()));
  std::copy(audio.begin(), audio.end(), data.waveform.getWritePointer(0));
  std::copy(audio.begin(), audio.end(), data.originalWaveform.getWritePointer(0));
  data.melSpectrogram = mel;
  data.rawF0 = f0;
  data.cleanedF0 = f0;
  data.denseF0 = f0;
  data.f0 = f0;
  data.baseF0 = f0;
  data.voicedMask.resize(static_cast<size_t>(totalFrames), false);
  data.vadMask.resize(static_cast<size_t>(totalFrames), false);
  for (int i = 0; i < totalFrames; ++i) {
    const bool v = f0[static_cast<size_t>(i)] > 0.0f;
    data.voicedMask[static_cast<size_t>(i)] = v;
    data.vadMask[static_cast<size_t>(i)] = v;
  }

  auto notesJson = juce::JSON::parse(notesFile.loadFileAsString());
  auto *notesArray = notesJson.getProperty("notes", juce::var()).getArray();
  CHECK(notesArray != nullptr);
  std::vector<int> windowIndices;
  constexpr int kWindowStart = 4770, kWindowEnd = 8325; // tramas de fuente
  int dirtyStart = totalFrames, dirtyEnd = 0;
  for (const auto &entry : *notesArray) {
    const int srcStart = static_cast<int>(entry.getProperty("start_frame", 0));
    const int srcEnd = static_cast<int>(entry.getProperty("end_frame", 0));
    const float midi = static_cast<float>(entry.getProperty("midi", 0.0));
    const bool rest = static_cast<bool>(entry.getProperty("rest", false));
    if (srcEnd <= srcStart)
      continue;
    const int start = std::max(0, srcStart - baseFrame);
    const int end = std::min(totalFrames, srcEnd - baseFrame);
    if (end <= start)
      continue;
    Note note(start, end, midi);
    note.setOriginalMidiNote(midi);
    note.setRest(rest);
    note.setEngine(NoteEngine::Inherit);
    if (!rest)
      note.setOriginalDeltaPitch(
          std::vector<float>(static_cast<size_t>(end - start), 0.0f));
    project.addNote(note);
    if (!rest && srcStart >= kWindowStart && srcEnd <= kWindowEnd) {
      windowIndices.push_back(static_cast<int>(project.getNotes().size()) - 1);
      dirtyStart = std::min(dirtyStart, start);
      dirtyEnd = std::max(dirtyEnd, end);
    }
  }
  std::printf("Notas: %d, ventana: %zu (dirty [%d,%d))\\n",
              static_cast<int>(project.getNotes().size()), windowIndices.size(),
              dirtyStart, dirtyEnd);
  CHECK(!windowIndices.empty());

  setOffsets(project, windowIndices, 2.0f, dirtyStart, dirtyEnd);
  const auto dirty = project.getDirtyFrameRange();
  const auto range = synthRange(project, dirty.first, dirty.second);
  const auto plan = engineBlocks::buildPlan(
      project.getNotes(), range.first, range.second,
      SynthesisEngineType::Vocoder, data.originalWaveform, data.sampleRate,
      HOP_SIZE);
  int planFrames = 0;
  std::printf("Rango: [%d,%d) %d tramas; plan %zu bloques:", range.first,
              range.second, range.second - range.first, plan.size());
  for (const auto &block : plan) {
    std::printf(" %d", block.getNumFrames());
    planFrames += block.getNumFrames();
  }
  std::printf(" (suma %d tramas)\\n", planFrames);
  std::printf("Diag: dirtyNotes=%d f0Range=[%d,%d) basePitch=%zu deltaPitch=%zu "
              "adjF0=%zu mel=%zu f0=%zu\\n",
              project.hasDirtyNotes() ? 1 : 0, project.getF0DirtyRange().first,
              project.getF0DirtyRange().second, data.basePitch.size(),
              data.deltaPitch.size(),
              project.getAdjustedF0ForRange(range.first, range.second).size(),
              data.melSpectrogram.size(), data.f0.size());
  const auto probes = engineBlocks::commitRangesForNotes(
      project.getNotes(), plan, true, project.getF0DirtyRange().first,
      project.getF0DirtyRange().second, range.first, range.second);
  std::printf("Diag2: commitRanges=%zu\\n", probes.size());

  Vocoder vocoder;
  vocoder.setExecutionDevice(device);
  CHECK(vocoder.loadModel(models.getChildFile("pc_nsf_hifigan.onnx")));
  std::printf("Vocoder: %s (efectivo %s) hop %d sr %d loaded=%d\\n",
              device.toRawUTF8(), vocoder.getEffectiveExecutionDevice().toRawUTF8(),
              vocoder.getHopSize(), vocoder.getSampleRate(),
              vocoder.isLoaded() ? 1 : 0);
  {
    const size_t warm = std::min<size_t>(mel.size(), 64);
    std::vector<std::vector<float>> wm(mel.begin(), mel.begin() + warm);
    std::vector<float> wf(f0.begin(), f0.begin() + warm);
    (void)vocoder.infer(wm, wf);
  }
  vocoder.applySharedDevicePreference();
  std::printf("Tras applySharedDevicePreference: loaded=%d\\n",
              vocoder.isLoaded() ? 1 : 0);

  IncrementalSynthesizer synth;
  synth.setVocoder(&vocoder);
  synth.setProject(&project);
  synth.setSynthesisEngine(SynthesisEngineType::Vocoder);

  const auto passA = runPass(synth, project, "+2 miss");
  setOffsets(project, windowIndices, 0.0f, dirtyStart, dirtyEnd);
  const auto passB = runPass(synth, project, "0 miss");
  setOffsets(project, windowIndices, 2.0f, dirtyStart, dirtyEnd);
  const auto passC = runPass(synth, project, "+2 hit");

  // Inferencia con los tamanos de bloque medidos en el producto (V1:
  // block_cache_bytes por store -> 647,775,567,438,745,872,693,849,767,868,
  // 437,743,706,333 tramas; suma 9440).
  const int measuredBlocks[] = {647, 775, 567, 438, 745, 872,
                                693, 849, 767, 868, 437, 743,
                                706, 333};
  int measuredFrames = 0;
  for (int frames : measuredBlocks)
    measuredFrames += frames;
  std::vector<std::vector<std::vector<float>>> blockMel;
  std::vector<std::vector<float>> blockF0;
  for (size_t i = 0; i < sizeof(measuredBlocks) / sizeof(int); ++i) {
    const int count = measuredBlocks[i];
    const int from = std::min(static_cast<int>(mel.size()) - count - 1,
                              104 + static_cast<int>(i) * 180);
    blockMel.emplace_back(mel.begin() + from,
                          mel.begin() + from + count);
    blockF0.emplace_back(f0.begin() + from, f0.begin() + from + count);
  }
  std::printf("Bloques medidos en producto: %zu, %d tramas en total\\n",
              blockMel.size(), measuredFrames);
  double inferTotal = 0.0;
  std::printf("Inferencia por bloque (caliente):");
  for (size_t i = 0; i < blockMel.size(); ++i) {
    const auto t0 = Clock::now();
    auto out = vocoder.infer(blockMel[i], blockF0[i]);
    const double ms = msSince(t0);
    inferTotal += ms;
    std::printf(" %.0f", ms);
    CHECK(!out.empty());
  }
  std::printf("  total %.1f ms (%.2f ms/trama)\\n", inferTotal,
              measuredFrames > 0 ? inferTotal / measuredFrames : 0.0);

  // Hash y copias por bloque (lo que paga la cadena ademas de la inferencia).
  double hashMelMs = 0.0, hashF0Ms = 0.0, copyMs = 0.0, storeMs = 0.0;
  blockCache::BlockRenderCache cache;
  for (size_t i = 0; i < blockMel.size(); ++i) {
    hashMelMs += measureMs([&] { (void)blockCache::hashMel(blockMel[i]); });
    hashF0Ms += measureMs([&] { (void)blockCache::hashF0(blockF0[i]); });
    copyMs += measureMs([&] {
      auto m = blockMel[i];
      auto f = blockF0[i];
      (void)m; (void)f;
    });
    const auto output = vocoder.infer(blockMel[i], blockF0[i]);
    blockCache::Key key;
    key.formatVersion = blockCache::kFormatVersion;
    key.device = device.toStdString();
    key.sampleRate = vocoder.getSampleRate();
    key.hopSize = vocoder.getHopSize();
    key.engine = 2;
    key.melHash = static_cast<std::uint64_t>(i + 1);
    storeMs += measureMs([&] {
      blockCache::storeAudio(cache, key, std::vector<float>(output));
    });
  }
  std::printf("Hash mel %.1f ms, hash F0 %.1f ms, copias mel/F0 %.1f ms, "
              "store %.1f ms (total %zu bloques)\\n",
              hashMelMs, hashF0Ms, copyMs, storeMs, blockMel.size());

  // Publicacion del lado del plugin con el proyecto real (481 notas).
  volatile float sink = 0.0f;
  const double publishMs = measureMs([&] {
    auto out = project.buildPublishAudio();
    sink = sink + out.getSample(0, 0);
  });
  juce::MemoryBlock archive;
  const double archiveMs = measureMs([&] {
    archive.setSize(0);
    ProjectSerializer::toBinaryArchive(
        project, archive, ProjectSerializer::BinaryArchiveMode::hostBackedARA);
  });
  const double copyProjectMs = measureMs([&] {
    Project copy(project);
    sink = sink + copy.getAudioData().waveform.getSample(0, 0);
  });
  juce::AudioFormatManager formatManager;
  formatManager.registerBasicFormats();
  juce::AudioThumbnailCache thumbnailCache{8};
  juce::AudioThumbnail thumbnail(128, formatManager, thumbnailCache);
  const double thumbMs = measureMs([&] {
    thumbnail.reset(data.waveform.getNumChannels(), data.sampleRate,
                    data.waveform.getNumSamples());
    thumbnail.addBlock(0, data.waveform, 0, data.waveform.getNumSamples());
  });
  std::printf("Publicacion: buildPublishAudio %.2f ms, archivo ARA %.2f ms "
              "(%zu B), copia Project %.2f ms, thumbnail %.2f ms (sink %.3f)\\n",
              publishMs, archiveMs, archive.getSize(), copyProjectMs, thumbMs,
              static_cast<double>(sink));

  std::printf("\\nResumen: passA total %.1f (plan %.1f + inferencia~%.1f + "
              "commit %.1f); passC hit %.1f (commit %.1f)\\n",
              passA.totalMs, passA.planningMs, inferTotal, passA.commitMs,
              passC.totalMs, passC.commitMs);
  std::printf("MissAttributionTests: OK\\n");
  return 0;
}
