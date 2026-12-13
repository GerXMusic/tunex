// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.6 V2 (estudio de viabilidad): batching por DIMENSION DE BATCH.
//
// Uso:
//   VocoderBatchDimSweepTests <models> <wav> <spans.json>
//                              [inicio_s] [duracion_s] [device]
//
// Compara el camino actual (una inferencia por bloque) con una sola Run de
// batch=N: mel [N,128,maxFrames], f0 [N,maxFrames], relleno 0 y recorte por
// bloque. Mide muro y audio por bloque; la cache por bloque no se toca.

#include "../Source/Audio/DSP/MelSpectrogram.h"
#include "../Source/Audio/FCPEPitchDetector.h"
#include "../Source/Audio/Vocoder.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "TestAssert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#endif

namespace
{
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

size_t workingSetBytes()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<size_t>(pmc.WorkingSetSize);
#endif
    return 0;
}

uint64_t hashSamples(const std::vector<float> &samples, size_t from, size_t count)
{
    uint64_t h = 1469598103934665603ull;
    const size_t end = std::min(from + count, samples.size());
    for (size_t i = from; i < end; ++i)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &samples[i], sizeof(bits));
        h ^= bits;
        h *= 1099511628211ull;
    }
    return h;
}

float maxDiff(const std::vector<float> &a, const std::vector<float> &b, size_t from,
              size_t count)
{
    float maxAbs = 0.0f;
    for (size_t i = from; i < from + count && i < a.size() && i < b.size(); ++i)
        maxAbs = std::max(maxAbs, std::abs(a[i] - b[i]));
    return maxAbs;
}

double rmsDiff(const std::vector<float> &a, const std::vector<float> &b, size_t from,
               size_t count)
{
    double sum = 0.0;
    size_t used = 0;
    for (size_t i = from; i < from + count && i < a.size() && i < b.size(); ++i)
    {
        const double d = static_cast<double>(a[i]) - b[i];
        sum += d * d;
        ++used;
    }
    return used > 0 ? std::sqrt(sum / used) : 0.0;
}

std::vector<float> loadSegment(const juce::File &file, double startSeconds,
                               double lengthSeconds, double &sampleRateOut)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    CHECK(reader != nullptr);
    sampleRateOut = reader->sampleRate;
    const auto start = static_cast<juce::int64>(startSeconds * reader->sampleRate);
    const auto length = static_cast<juce::int64>(lengthSeconds * reader->sampleRate);
    juce::AudioBuffer<float> buffer(1, static_cast<int>(length));
    const bool ok = reader->read(&buffer, 0, static_cast<int>(length), start, true, false);
    CHECK(ok);
    const float *p = buffer.getReadPointer(0);
    return std::vector<float>(p, p + length);
}

struct Span
{
    int start = 0;
    int end = 0;
};

double median(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    if (values.empty())
        return 0.0;
    return values[values.size() / 2];
}

// Una inferencia por bloque (camino actual).
std::vector<float> renderPerBlock(Vocoder &vocoder,
                                  const std::vector<std::vector<float>> &mel,
                                  const std::vector<float> &f0,
                                  const std::vector<Span> &spans,
                                  size_t totalSamples, double &msOut)
{
    std::vector<float> out(totalSamples, 0.0f);
    const auto t0 = Clock::now();
    for (const auto &span : spans)
    {
        std::vector<std::vector<float>> blockMel(mel.begin() + span.start,
                                                 mel.begin() + span.end);
        std::vector<float> blockF0(f0.begin() + span.start, f0.begin() + span.end);
        auto part = vocoder.infer(blockMel, blockF0);
        CHECK(!part.empty());
        const size_t dst = static_cast<size_t>(span.start) * HOP_SIZE;
        const size_t copy = std::min(part.size(), out.size() - dst);
        std::copy(part.begin(), part.begin() + static_cast<ptrdiff_t>(copy),
                  out.begin() + static_cast<ptrdiff_t>(dst));
    }
    msOut = msSince(t0);
    return out;
}

// Agrupa `groupSize` bloques consecutivos en UNA Run de batch=N.
std::vector<float> renderBatchDim(Vocoder &vocoder,
                                  const std::vector<std::vector<float>> &mel,
                                  const std::vector<float> &f0,
                                  const std::vector<Span> &spans,
                                  size_t totalSamples, size_t groupSize,
                                  double &totalMsOut, double &packMsOut,
                                  double &runMsOut, size_t &paddedFramesOut)
{
    std::vector<float> out(totalSamples, 0.0f);
    paddedFramesOut = 0;
    packMsOut = 0.0;
    runMsOut = 0.0;
    const auto t0 = Clock::now();
    for (size_t i = 0; i < spans.size(); i += groupSize)
    {
        const size_t last = std::min(i + groupSize, spans.size());
        std::vector<std::vector<std::vector<float>>> blocks;
        std::vector<std::vector<float>> f0Blocks;
        std::vector<size_t> frames;
        size_t maxFrames = 0;
        for (size_t k = i; k < last; ++k)
        {
            const auto &span = spans[k];
            blocks.emplace_back(mel.begin() + span.start, mel.begin() + span.end);
            f0Blocks.emplace_back(f0.begin() + span.start, f0.begin() + span.end);
            frames.push_back(static_cast<size_t>(span.end - span.start));
            maxFrames = std::max(maxFrames, frames.back());
        }
        paddedFramesOut += maxFrames * frames.size();

        double packMs = 0.0, runMs = 0.0;
        auto parts = vocoder.inferBatchForTesting(blocks, f0Blocks, frames, &packMs, &runMs);
        CHECK(parts.size() == frames.size());
        packMsOut += packMs;
        runMsOut += runMs;
        for (size_t k = 0; k < parts.size(); ++k)
        {
            const auto &span = spans[i + k];
            const size_t dst = static_cast<size_t>(span.start) * HOP_SIZE;
            const size_t copy = std::min(parts[k].size(), out.size() - dst);
            std::copy(parts[k].begin(), parts[k].begin() + static_cast<ptrdiff_t>(copy),
                      out.begin() + static_cast<ptrdiff_t>(dst));
        }
    }
    totalMsOut = msSince(t0);
    return out;
}
} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 4)
    {
        std::printf("VocoderBatchDimSweepTests: herramienta de medida.\n"
                    "  uso: <models> <wav> <spans.json> [inicio_s] [duracion_s] [device]\n");
        return 0;
    }

    const juce::File models(juce::String::fromUTF8(argv[1]));
    const juce::File wav(juce::String::fromUTF8(argv[2]));
    const juce::File spansFile(juce::String::fromUTF8(argv[3]));
    CHECK(models.isDirectory());
    CHECK(wav.existsAsFile());
    CHECK(spansFile.existsAsFile());
    const double startSeconds = argc >= 5 ? std::atof(argv[4]) : 50.88;
    const double lengthSeconds = argc >= 6 ? std::atof(argv[5]) : 37.925;
    const juce::String onlyDevice = argc >= 7 ? juce::String(argv[6]) : juce::String();

    const auto parsed = juce::JSON::parse(spansFile.loadFileAsString());
    auto *object = parsed.getDynamicObject();
    CHECK(object != nullptr);
    const auto spansVar = object->getProperty("spans");
    CHECK(spansVar.isArray());
    std::vector<Span> spans;
    size_t realFrames = 0;
    for (const auto &entry : *spansVar.getArray())
    {
        const auto *pair = entry.getArray();
        CHECK(pair != nullptr && pair->size() == 2);
        spans.push_back({static_cast<int>((*pair)[0]), static_cast<int>((*pair)[1])});
        realFrames += static_cast<size_t>(static_cast<int>((*pair)[1]) -
                                         static_cast<int>((*pair)[0]));
    }
    std::printf("Spans: %zu bloques, %zu tramas reales\n", spans.size(), realFrames);

    CHECK(OnnxRuntime::useLinkedRuntimeForTesting());
    CHECK(OnnxRuntime::isAvailable());

    double sampleRate = 48000.0;
    const auto audio = loadSegment(wav, startSeconds, lengthSeconds, sampleRate);
    MelSpectrogram melComputer(static_cast<int>(sampleRate), N_FFT, HOP_SIZE, NUM_MELS,
                               FMIN, FMAX);
    const auto melRaw = melComputer.compute(audio.data(), static_cast<int>(audio.size()));
    FCPEPitchDetector fcpe;
    CHECK(fcpe.loadModel(models.getChildFile("fcpe.onnx"),
                         models.getChildFile("mel_filterbank.bin"),
                         models.getChildFile("cent_table.bin")));
    auto f0Raw = fcpe.extractF0(audio.data(), static_cast<int>(audio.size()),
                                static_cast<int>(sampleRate));
    const size_t frames = std::min(melRaw.size(), f0Raw.size());
    std::vector<std::vector<float>> mel(melRaw.begin(), melRaw.begin() + frames);
    std::vector<float> f0(f0Raw.begin(), f0Raw.begin() + frames);
    const size_t totalSamples = frames * static_cast<size_t>(HOP_SIZE);
    for (const auto &span : spans)
        CHECK(span.end <= static_cast<int>(frames));
    std::printf("Frames: %zu, muestras: %zu\n", frames, totalSamples);

    const juce::StringArray devices = onlyDevice.isNotEmpty()
                                          ? juce::StringArray(onlyDevice)
                                          : juce::StringArray("DirectML", "CPU");

    for (const auto &device : devices)
    {
        Vocoder vocoder;
        vocoder.setExecutionDevice(device);
        CHECK(vocoder.loadModel(models.getChildFile("pc_nsf_hifigan.onnx")));
        std::printf("\nDevice: %s\n", vocoder.getEffectiveExecutionDevice().toRawUTF8());

        {
            std::vector<std::vector<float>> warmMel(mel.begin(), mel.begin() + 256);
            std::vector<float> warmF0(f0.begin(), f0.begin() + 256);
            (void)vocoder.infer(warmMel, warmF0);
        }

        // Diagnostico: batch=1 por el hook vs infer() del producto. Si no
        // coinciden, el diferencial de audio es del empaquetado, no del modelo.
        {
            const auto &span = spans.front();
            std::vector<std::vector<std::vector<float>>> blocks{
                std::vector<std::vector<float>>(mel.begin() + span.start,
                                                mel.begin() + span.end)};
            std::vector<std::vector<float>> f0Blocks{
                std::vector<float>(f0.begin() + span.start, f0.begin() + span.end)};
            std::vector<size_t> framesOne{static_cast<size_t>(span.end - span.start)};
            double packMs = 0.0, runMs = 0.0;
            auto batched = vocoder.inferBatchForTesting(blocks, f0Blocks, framesOne,
                                                        &packMs, &runMs);
            auto single = vocoder.infer(blocks.front(), f0Blocks.front());
            const size_t count = framesOne.front() * static_cast<size_t>(HOP_SIZE);
            const float maxd = batched.empty() ? -1.0f
                                               : maxDiff(single, batched.front(), 0, count);
            const double rmsd = batched.empty() ? -1.0
                                                : rmsDiff(single, batched.front(), 0, count);
            std::printf("  control batch=1 vs infer(): tam %zu/%zu, max %.3e rms %.3e\n",
                        batched.empty() ? 0 : batched.front().size(), single.size(),
                        maxd, rmsd);

            // El mismo bloque duplicado en batch=2: si la Run de batch cambia
            // el contenido, no es relleno (las dos entradas tienen el mismo
            // largo) sino ejecucion en lote.
            std::vector<std::vector<std::vector<float>>> dupBlocks{blocks.front(),
                                                                   blocks.front()};
            std::vector<std::vector<float>> dupF0{f0Blocks.front(), f0Blocks.front()};
            std::vector<size_t> dupFrames{framesOne.front(), framesOne.front()};
            auto dup = vocoder.inferBatchForTesting(dupBlocks, dupF0, dupFrames);
            if (dup.size() == 2)
            {
                std::printf("  control batch=2 (mismo bloque x2): max %.3e / %.3e, "
                            "rms %.3e / %.3e\n",
                            maxDiff(single, dup[0], 0, count),
                            maxDiff(single, dup[1], 0, count),
                            rmsDiff(single, dup[0], 0, count),
                            rmsDiff(single, dup[1], 0, count));
            }

            // Mismo largo, contenido distinto (+1 % en la F0 del segundo):
            // aisla el acoplamiento entre items del efecto del relleno.
            {
                auto otherF0 = f0Blocks.front();
                for (auto &value : otherF0)
                    if (value > 0.0f)
                        value *= 1.01f;
                std::vector<std::vector<std::vector<float>>> crossBlocks{blocks.front(),
                                                                         blocks.front()};
                std::vector<std::vector<float>> crossF0{f0Blocks.front(), otherF0};
                auto cross = vocoder.inferBatchForTesting(crossBlocks, crossF0, dupFrames);
                if (cross.size() == 2)
                    std::printf("  control batch=2 (mismo largo, F0 +1 %%): item0 max "
                                "%.3e rms %.3e\n",
                                maxDiff(single, cross[0], 0, count),
                                rmsDiff(single, cross[0], 0, count));
            }

            // Control del relleno sin batch: el mismo bloque + 64 tramas de
            // ceros por infer(). Si esto ya cambia el audio, la causa es el
            // relleno, no la dimension de batch.
            {
                const size_t padFrames = 64;
                auto padMel = blocks.front();
                std::vector<float> zeroFrame(static_cast<size_t>(NUM_MELS), 0.0f);
                for (size_t i = 0; i < padFrames; ++i)
                    padMel.push_back(zeroFrame);
                auto padF0 = f0Blocks.front();
                padF0.insert(padF0.end(), padFrames, 0.0f);
                auto padded = vocoder.infer(padMel, padF0);
                if (!padded.empty())
                {
                    const size_t half = count / 2;
                    std::printf("  control relleno 64 (infer, sin batch): max %.3e "
                                "rms %.3e; 1a mitad max %.3e, 2a mitad max %.3e\n",
                                maxDiff(single, padded, 0, count),
                                rmsDiff(single, padded, 0, count),
                                maxDiff(single, padded, 0, half),
                                maxDiff(single, padded, half, count - half));
                }
            }
        }

        std::vector<double> perCallTimes;
        std::vector<float> perBlockAudio;
        for (int rep = 0; rep < 3; ++rep)
        {
            double ms = 0.0;
            perBlockAudio = renderPerBlock(vocoder, mel, f0, spans, totalSamples, ms);
            perCallTimes.push_back(ms);
        }
        const size_t wsAfterPerCall = workingSetBytes();

        // Hashes de referencia por bloque (camino actual).
        std::vector<uint64_t> refHashes;
        for (const auto &span : spans)
            refHashes.push_back(hashSamples(perBlockAudio,
                                            static_cast<size_t>(span.start) * HOP_SIZE,
                                            static_cast<size_t>(span.end - span.start) * HOP_SIZE));

        std::printf("  15 llamadas:       %8.1f ms (mediana de 3) [RSS %.1f MB]\n",
                    median(perCallTimes),
                    static_cast<double>(wsAfterPerCall) / (1024.0 * 1024.0));

        const std::vector<size_t> groups = {spans.size(), 4, 2};
        for (const auto group : groups)
        {
            std::vector<double> totals, packs, runs;
            size_t padded = 0;
            std::vector<float> batchAudio;
            for (int rep = 0; rep < 3; ++rep)
            {
                double totalMs = 0.0, packMs = 0.0, runMs = 0.0;
                size_t paddedNow = 0;
                const size_t wsBefore = workingSetBytes();
                batchAudio = renderBatchDim(vocoder, mel, f0, spans, totalSamples, group,
                                            totalMs, packMs, runMs, paddedNow);
                const size_t wsAfter = workingSetBytes();
                if (rep == 0)
                {
                    std::printf("  batch=%-2zu (grupos de %-2zu) primera: %7.1f ms "
                                "(pack %.1f, run %.1f) RSS %+.1f MB, relleno %.1f %%\n",
                                group, group, totalMs, packMs,
                                runMs, static_cast<double>(static_cast<long long>(wsAfter) -
                                                           static_cast<long long>(wsBefore)) /
                                            (1024.0 * 1024.0),
                                100.0 * (static_cast<double>(paddedNow) /
                                         static_cast<double>(realFrames) - 1.0));
                }
                totals.push_back(totalMs);
                packs.push_back(packMs);
                runs.push_back(runMs);
                padded = paddedNow;
            }
            const double med = median(totals);
            const double base = median(perCallTimes);
            float worstMax = 0.0f;
            double worstRms = 0.0;
            size_t differingBlocks = 0;
            for (size_t k = 0; k < spans.size(); ++k)
            {
                const auto &span = spans[k];
                const size_t from = static_cast<size_t>(span.start) * HOP_SIZE;
                const size_t count = static_cast<size_t>(span.end - span.start) * HOP_SIZE;
                worstMax = std::max(worstMax, maxDiff(perBlockAudio, batchAudio, from, count));
                worstRms = std::max(worstRms, rmsDiff(perBlockAudio, batchAudio, from, count));
                if (hashSamples(batchAudio, from, count) != refHashes[k])
                    ++differingBlocks;
            }
            std::printf("  %-18s %8.1f ms (%+.1f %%) mediana de 3; pack %.1f run %.1f; "
                        "relleno %.1f %%\n",
                        group == spans.size() ? "1 Run batch=all:"
                                              : (group == 4 ? "grupos de 4:" : "grupos de 2:"),
                        med, 100.0 * (med - base) / base, median(packs), median(runs),
                        100.0 * (static_cast<double>(padded) /
                                 static_cast<double>(realFrames) - 1.0));
            std::printf("      audio vs 15 llamadas: peor max %.3e rms %.3e; "
                        "hashes distintos %zu/%zu\n",
                        worstMax, worstRms, differingBlocks, spans.size());
            if (group == spans.size())
            {
                // Detalle por bloque: los que no son el mas largo del lote se
                // rellenan; comprobar si la diferencia vive solo en la cola.
                for (size_t k = 0; k < spans.size(); ++k)
                {
                    const auto &span = spans[k];
                    const size_t from = static_cast<size_t>(span.start) * HOP_SIZE;
                    const size_t count =
                        static_cast<size_t>(span.end - span.start) * HOP_SIZE;
                    const float blockMax = maxDiff(perBlockAudio, batchAudio, from, count);
                    const double blockRms = rmsDiff(perBlockAudio, batchAudio, from, count);
                    const size_t tail = std::min<size_t>(count, 10 * static_cast<size_t>(HOP_SIZE));
                    const float tailMax = maxDiff(perBlockAudio, batchAudio,
                                                  from + count - tail, tail);
                    std::printf("      bloque %2zu: %3d tramas max %.2e rms %.2e "
                                "(cola 10 tramas %.2e)\n",
                                k, span.end - span.start, blockMax, blockRms, tailMax);
                }
            }
        }
    }

    std::printf("\nVocoderBatchDimSweepTests: OK\n");
    return 0;
}
