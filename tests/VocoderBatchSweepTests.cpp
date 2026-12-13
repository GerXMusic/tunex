// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.5.18 V4: prototipo de batching de bloques Vocoder (solo test).
//
// Uso:
//   VocoderBatchSweepTests <models> <wav> <spans.json> [inicio_s] [duracion_s]
//                          [device]
//
// spans.json sale de dump_spans.py: {"spans": [[inicio,fin], ...]} en tramas
// relativas al item. Compara el camino actual (una inferencia por bloque) con
// agrupar 4 bloques o todos en una inferencia, midiendo muro y audio en cada
// bloque. Tambien imprime el tradeoff de cache: claves y audio invalidado por
// una edicion en un bloque.

#include "../Source/Audio/DSP/MelSpectrogram.h"
#include "../Source/Audio/FCPEPitchDetector.h"
#include "../Source/Audio/Vocoder.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "TestAssert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

float maxDiff(const std::vector<float> &a, const std::vector<float> &b, size_t from, size_t count)
{
    float maxAbs = 0.0f;
    for (size_t i = from; i < from + count && i < a.size() && i < b.size(); ++i)
        maxAbs = std::max(maxAbs, std::abs(a[i] - b[i]));
    return maxAbs;
}

double rmsDiff(const std::vector<float> &a, const std::vector<float> &b, size_t from, size_t count)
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

// Una inferencia por bloque (camino actual).
std::vector<float> renderPerBlock(Vocoder &vocoder,
                                  const std::vector<std::vector<float>> &mel,
                                  const std::vector<float> &f0,
                                  const std::vector<Span> &spans, size_t totalSamples)
{
    std::vector<float> out(totalSamples, 0.0f);
    for (const auto &span : spans)
    {
        std::vector<std::vector<float>> blockMel(
            mel.begin() + span.start, mel.begin() + span.end);
        std::vector<float> blockF0(f0.begin() + span.start, f0.begin() + span.end);
        auto part = vocoder.infer(blockMel, blockF0);
        const size_t dst = static_cast<size_t>(span.start) * HOP_SIZE;
        const size_t copy = std::min(part.size(), out.size() - dst);
        std::copy(part.begin(), part.begin() + static_cast<ptrdiff_t>(copy),
                  out.begin() + static_cast<ptrdiff_t>(dst));
    }
    return out;
}

// Agrupa `groupSize` bloques consecutivos por inferencia; los reparte.
std::vector<float> renderGrouped(Vocoder &vocoder,
                                 const std::vector<std::vector<float>> &mel,
                                 const std::vector<float> &f0,
                                 const std::vector<Span> &spans, size_t totalSamples,
                                 size_t groupSize)
{
    std::vector<float> out(totalSamples, 0.0f);
    for (size_t i = 0; i < spans.size(); i += groupSize)
    {
        const size_t last = std::min(i + groupSize, spans.size()) - 1;
        const int from = spans[i].start;
        const int to = spans[last].end;
        std::vector<std::vector<float>> groupMel(mel.begin() + from, mel.begin() + to);
        std::vector<float> groupF0(f0.begin() + from, f0.begin() + to);
        auto part = vocoder.infer(groupMel, groupF0);
        for (size_t k = i; k <= last; ++k)
        {
            const auto &span = spans[k];
            const size_t src = static_cast<size_t>(span.start - from) * HOP_SIZE;
            const size_t dst = static_cast<size_t>(span.start) * HOP_SIZE;
            const size_t count = static_cast<size_t>(span.end - span.start) * HOP_SIZE;
            const size_t copy = std::min(count, std::min(part.size() - src, out.size() - dst));
            std::copy(part.begin() + static_cast<ptrdiff_t>(src),
                      part.begin() + static_cast<ptrdiff_t>(src + copy),
                      out.begin() + static_cast<ptrdiff_t>(dst));
        }
    }
    return out;
}
} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 4)
    {
        std::printf("VocoderBatchSweepTests: herramienta de medida.\n"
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
    for (const auto &entry : *spansVar.getArray())
    {
        const auto *pair = entry.getArray();
        CHECK(pair != nullptr && pair->size() == 2);
        spans.push_back({static_cast<int>((*pair)[0]), static_cast<int>((*pair)[1])});
    }
    std::printf("Spans: %zu bloques\n", spans.size());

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

    // Tradeoff de cache por modo (claves y audio invalidado por una edicion).
    size_t spanSamples = 0;
    for (const auto &span : spans)
        spanSamples += static_cast<size_t>(span.end - span.start) * HOP_SIZE;
    std::printf("Cache: 15 bloques => 15 claves; editar un bloque invalida %.2f s. "
                "4 grupos => 4 claves; grupo medio %.2f s. 1 grupo => 1 clave; %.2f s.\n",
                spanSamples / sampleRate / spans.size(),
                spanSamples / sampleRate / 4.0, spanSamples / sampleRate);

    const juce::StringArray devices = onlyDevice.isNotEmpty()
                                          ? juce::StringArray(onlyDevice)
                                          : juce::StringArray("DirectML", "CPU");

    for (const auto &device : devices)
    {
        Vocoder vocoder;
        vocoder.setExecutionDevice(device);
        CHECK(vocoder.loadModel(models.getChildFile("pc_nsf_hifigan.onnx")));
        std::printf("\nDevice: %s\n", vocoder.getEffectiveExecutionDevice().toRawUTF8());

        // Calentar.
        std::vector<std::vector<float>> warmMel(mel.begin(), mel.begin() + 256);
        std::vector<float> warmF0(f0.begin(), f0.begin() + 256);
        (void)vocoder.infer(warmMel, warmF0);

        auto measure = [&](auto render) {
            auto first = render();
            const auto t0 = Clock::now();
            auto result = render();
            return std::make_pair(result, msSince(t0));
        };

        auto [current, currentMs] = measure([&] {
            return renderPerBlock(vocoder, mel, f0, spans, totalSamples);
        });
        auto [group4, group4Ms] = measure([&] {
            return renderGrouped(vocoder, mel, f0, spans, totalSamples, 4);
        });
        auto [group1, group1Ms] = measure([&] {
            return renderGrouped(vocoder, mel, f0, spans, totalSamples, spans.size());
        });

        std::printf("  actual 15 llamadas: %8.1f ms\n", currentMs);
        std::printf("  4 grupos           : %8.1f ms (%+.1f %%)\n", group4Ms,
                    100.0 * (group4Ms - currentMs) / currentMs);
        std::printf("  1 grupo            : %8.1f ms (%+.1f %%)\n", group1Ms,
                    100.0 * (group1Ms - currentMs) / currentMs);

        float worstMax = 0.0f;
        double worstRms = 0.0;
        for (const auto &span : spans)
        {
            const size_t from = static_cast<size_t>(span.start) * HOP_SIZE;
            const size_t count = static_cast<size_t>(span.end - span.start) * HOP_SIZE;
            worstMax = std::max(worstMax, maxDiff(current, group1, from, count));
            worstRms = std::max(worstRms, rmsDiff(current, group1, from, count));
        }
        std::printf("  audio 1 grupo vs actual: peor bloque max %.3e rms %.3e\n",
                    worstMax, worstRms);
        worstMax = 0.0f;
        worstRms = 0.0;
        for (const auto &span : spans)
        {
            const size_t from = static_cast<size_t>(span.start) * HOP_SIZE;
            const size_t count = static_cast<size_t>(span.end - span.start) * HOP_SIZE;
            worstMax = std::max(worstMax, maxDiff(current, group4, from, count));
            worstRms = std::max(worstRms, rmsDiff(current, group4, from, count));
        }
        std::printf("  audio 4 grupos vs actual: peor bloque max %.3e rms %.3e\n",
                    worstMax, worstRms);
    }

    std::printf("\nVocoderBatchSweepTests: OK\n");
    return 0;
}
