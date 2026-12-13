// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.6 V5 (estudio de viabilidad): arena de CPU del vocoder, solo medida.
//
// Uso:
//   VocoderArenaTests <models> <wav> <arena:on|off>
//
// Corre en CPU dos tamanos de trozo reales (232 y 357 tramas), mide mediana de
// 5 correlaciones y el audio por hash. La memoria se mide con RSS; para
// atribuirla, correr el ejecutable dos veces (on y off) en procesos nuevos.
// No cambia el default del producto.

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

uint64_t fnvHash(const std::vector<float> &samples)
{
    uint64_t hash = 1469598103934665603ull;
    for (float sample : samples)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &sample, sizeof(bits));
        hash ^= bits;
        hash *= 1099511628211ull;
    }
    return hash;
}

double median(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    return values.empty() ? 0.0 : values[values.size() / 2];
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
} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 4)
    {
        std::printf("VocoderArenaTests: herramienta de medida.\n"
                    "  uso: <models> <wav> <arena:on|off>\n");
        return 0;
    }

    const juce::File models(juce::String::fromUTF8(argv[1]));
    const juce::File wav(juce::String::fromUTF8(argv[2]));
    const juce::String arenaArg(juce::String::fromUTF8(argv[3]));
    CHECK(models.isDirectory());
    CHECK(wav.existsAsFile());
    const bool arenaOn = arenaArg.equalsIgnoreCase("on");
    std::printf("Arena de CPU: %s\n", arenaOn ? "ON" : "OFF (default del producto)");

    CHECK(OnnxRuntime::useLinkedRuntimeForTesting());
    CHECK(OnnxRuntime::isAvailable());

    const size_t wsStart = workingSetBytes();

    double sampleRate = 48000.0;
    const auto audio = loadSegment(wav, 50.88, 37.925, sampleRate);
    MelSpectrogram melComputer(static_cast<int>(sampleRate), N_FFT, HOP_SIZE, NUM_MELS,
                               FMIN, FMAX);
    const auto mel = melComputer.compute(audio.data(), static_cast<int>(audio.size()));
    FCPEPitchDetector fcpe;
    CHECK(fcpe.loadModel(models.getChildFile("fcpe.onnx"),
                         models.getChildFile("mel_filterbank.bin"),
                         models.getChildFile("cent_table.bin")));
    auto f0 = fcpe.extractF0(audio.data(), static_cast<int>(audio.size()),
                             static_cast<int>(sampleRate));
    const size_t frames = std::min(mel.size(), f0.size());
    CHECK(frames > 400);
    const size_t wsAfterAnalysis = workingSetBytes();

    Vocoder vocoder;
    vocoder.setExecutionDevice("CPU");
#if PITCHNET_BUILD_TESTS
    Vocoder::setTestCpuArena(arenaOn);
#endif
    CHECK(vocoder.loadModel(models.getChildFile("pc_nsf_hifigan.onnx")));
    const size_t wsAfterLoad = workingSetBytes();

    // Calentar fuera del tramo medido.
    {
        std::vector<std::vector<float>> warmMel(mel.begin(), mel.begin() + 128);
        std::vector<float> warmF0(f0.begin(), f0.begin() + 128);
        (void)vocoder.infer(warmMel, warmF0);
    }

    const size_t sizes[] = {232, 357};
    for (const size_t size : sizes)
    {
        const size_t from = frames / 2;
        std::vector<std::vector<float>> chunkMel(
            mel.begin() + static_cast<ptrdiff_t>(from),
            mel.begin() + static_cast<ptrdiff_t>(from + size));
        std::vector<float> chunkF0(f0.begin() + static_cast<ptrdiff_t>(from),
                                   f0.begin() + static_cast<ptrdiff_t>(from + size));
        (void)vocoder.infer(chunkMel, chunkF0); // primera, fuera de la medida
        std::vector<double> times;
        uint64_t hash = 0;
        for (int rep = 0; rep < 5; ++rep)
        {
            const auto t0 = Clock::now();
            auto out = vocoder.infer(chunkMel, chunkF0);
            times.push_back(msSince(t0));
            CHECK(!out.empty());
            hash = fnvHash(out);
        }
        const size_t wsNow = workingSetBytes();
        std::printf("T=%3zu: mediana %7.2f ms  (%7.2f..%7.2f)  hash %016llx  "
                    "RSS %.1f MB\n",
                    size, median(times), *std::min_element(times.begin(), times.end()),
                    *std::max_element(times.begin(), times.end()),
                    static_cast<unsigned long long>(hash),
                    static_cast<double>(wsNow) / (1024.0 * 1024.0));
    }
    const size_t wsEnd = workingSetBytes();
    std::printf("RSS: inicio %.1f MB, tras analisis %.1f MB, tras cargar modelo %.1f MB, "
                "final %.1f MB (delta modelo %.1f MB)\n",
                static_cast<double>(wsStart) / (1024.0 * 1024.0),
                static_cast<double>(wsAfterAnalysis) / (1024.0 * 1024.0),
                static_cast<double>(wsAfterLoad) / (1024.0 * 1024.0),
                static_cast<double>(wsEnd) / (1024.0 * 1024.0),
                static_cast<double>(wsEnd - wsAfterAnalysis) / (1024.0 * 1024.0));

#if PITCHNET_BUILD_TESTS
    Vocoder::setTestCpuArena(false); // restaurar el default (OFF en CPU)
#endif
    std::printf("\nVocoderArenaTests: OK\n");
    return 0;
}
