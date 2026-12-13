// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.5.18 V3: barrido de hilos/afinidad/spinning de ONNX Runtime en CPU.
//
// Uso:
//   VocoderThreadSweepTests <models> <wav> [inicio_s] [duracion_s]
//
// Con el modelo real y un tramo real del item, mide por configuracion de
// session options (intra 0/6/8/16, inter 1, spinning on/off): muro, CPU del
// proceso, nucleos efectivos y audio (hash/diff contra el default). El default
// del producto no se toca: el hook solo existe con PITCHNET_BUILD_TESTS.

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
#include <iterator>
#include <memory>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double processCpuSeconds()
{
#ifdef _WIN32
    FILETIME creation, exit, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
        return -1.0;
    auto toU64 = [](const FILETIME &ft)
    {
        ULARGE_INTEGER value;
        value.LowPart = ft.dwLowDateTime;
        value.HighPart = ft.dwHighDateTime;
        return value.QuadPart;
    };
    return static_cast<double>(toU64(kernel) + toU64(user)) / 1e7;
#else
    return -1.0;
#endif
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

float peakOf(const std::vector<float> &samples)
{
    float peak = 0.0f;
    for (float sample : samples)
        peak = std::max(peak, std::abs(sample));
    return peak;
}

float maxDiff(const std::vector<float> &a, const std::vector<float> &b)
{
    float maxAbs = 0.0f;
    const size_t count = std::min(a.size(), b.size());
    for (size_t i = 0; i < count; ++i)
        maxAbs = std::max(maxAbs, std::abs(a[i] - b[i]));
    return maxAbs;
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

struct Config
{
    const char *name;
    int intra;
    int inter;
    int spinning;
};
} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 3)
    {
        std::printf("VocoderThreadSweepTests: herramienta de medida.\n"
                    "  uso: <models> <wav> [inicio_s] [duracion_s]\n");
        return 0;
    }

    const juce::File models(juce::String::fromUTF8(argv[1]));
    const juce::File wav(juce::String::fromUTF8(argv[2]));
    CHECK(models.isDirectory());
    CHECK(wav.existsAsFile());
    const double startSeconds = argc >= 4 ? std::atof(argv[3]) : 50.88;
    const double lengthSeconds = argc >= 5 ? std::atof(argv[4]) : 37.925;

    CHECK(OnnxRuntime::useLinkedRuntimeForTesting());
    CHECK(OnnxRuntime::isAvailable());

    double sampleRate = 48000.0;
    const auto audio = loadSegment(wav, startSeconds, lengthSeconds, sampleRate);
    MelSpectrogram melComputer(static_cast<int>(sampleRate), N_FFT, HOP_SIZE, NUM_MELS,
                               FMIN, FMAX);
    const auto mel = melComputer.compute(audio.data(), static_cast<int>(audio.size()));
    CHECK(!mel.empty());
    FCPEPitchDetector fcpe;
    CHECK(fcpe.loadModel(models.getChildFile("fcpe.onnx"),
                         models.getChildFile("mel_filterbank.bin"),
                         models.getChildFile("cent_table.bin")));
    auto f0 = fcpe.extractF0(audio.data(), static_cast<int>(audio.size()),
                             static_cast<int>(sampleRate));
    const size_t frames = std::min(mel.size(), f0.size());
    std::vector<std::vector<float>> melTrimmed(mel.begin(), mel.begin() + frames);
    std::vector<float> f0Trimmed(f0.begin(), f0.begin() + frames);
    std::printf("Frames: %zu (%.2f s, hop %d, %.0f Hz)\n", frames,
                frames * static_cast<double>(HOP_SIZE) / sampleRate, HOP_SIZE, sampleRate);

    const Config configs[] = {
        {"default (intra 0, inter 0, spin default)", 0, 0, -1},
        {"intra 6, inter 1", 6, 1, -1},
        {"intra 8, inter 1", 8, 1, -1},
        {"intra 16, inter 1", 16, 1, -1},
        {"intra 8, inter 1, spin off", 8, 1, 0},
        {"intra 8, inter 1, spin on", 8, 1, 1},
    };

    const size_t sizes[] = {1024, 386}; // chunk completo y bloque mayor de V1
    std::vector<std::vector<float>> references(std::size(sizes));
    for (const auto &config : configs)
    {
        Vocoder::setTestSessionOptions(config.intra, config.inter, config.spinning);
        Vocoder vocoder;
        vocoder.setExecutionDevice("CPU");
        const auto loadStart = Clock::now();
        const bool loaded = vocoder.loadModel(models.getChildFile("pc_nsf_hifigan.onnx"));
        const double loadMs = msSince(loadStart);
        std::printf("\n%s  (efectivo %s, load %.0f ms, ok=%d)\n", config.name,
                    vocoder.getEffectiveExecutionDevice().toRawUTF8(), loadMs, loaded ? 1 : 0);
        if (!loaded)
            continue;

        for (size_t sizeIndex = 0; sizeIndex < std::size(sizes); ++sizeIndex)
        {
            const size_t size = sizes[sizeIndex];
            const size_t count = std::min(size, frames);
            std::vector<std::vector<float>> blockMel(melTrimmed.begin(),
                                                     melTrimmed.begin() +
                                                         static_cast<ptrdiff_t>(count));
            std::vector<float> blockF0(f0Trimmed.begin(),
                                       f0Trimmed.begin() + static_cast<ptrdiff_t>(count));
            const size_t warm = std::min<size_t>(count, 256);
            std::vector<std::vector<float>> warmMel(blockMel.begin(),
                                                    blockMel.begin() +
                                                        static_cast<ptrdiff_t>(warm));
            std::vector<float> warmF0(blockF0.begin(),
                                      blockF0.begin() + static_cast<ptrdiff_t>(warm));
            (void)vocoder.infer(warmMel, warmF0); // calienta la sesion

            auto output = vocoder.infer(blockMel, blockF0);
            const double cpu0 = processCpuSeconds();
            const auto wall0 = Clock::now();
            output = vocoder.infer(blockMel, blockF0);
            const double wallMs = msSince(wall0);
            const double cpuMs = (processCpuSeconds() - cpu0) * 1000.0;
            const double cores = wallMs > 0.0 ? cpuMs / wallMs : 0.0;
            std::printf("  %4zu tramas: %8.1f ms muro | %8.1f ms CPU | %.1f nucleos | "
                        "peak %.3f | hash %016llx",
                        count, wallMs, cpuMs, cores, peakOf(output),
                        static_cast<unsigned long long>(fnvHash(output)));
            if (references[sizeIndex].empty())
                references[sizeIndex] = output;
            else
                std::printf(" | maxdiff %.3e", maxDiff(references[sizeIndex], output));
            std::printf("\n");
        }
    }

    Vocoder::setTestSessionOptions(0, 0, -1); // default
    std::printf("\nVocoderThreadSweepTests: OK (default restaurado)\n");
    return 0;
}
