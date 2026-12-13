// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.5.18 V2: barrido del troceado del vocoder con el modelo real y audio real.
//
// Uso:
//   VocoderChunkSweepTests <models> <wav> [inicio_s] [duracion_s] [device]
//
// Corre el vocoder sobre el tramo real del item a 512/768/1024/1536 tramas
// (solape proporcional = tramas/64), compara el audio contra 1024 y mide el
// coste. Ademas compara "una inferencia larga" contra "N inferencias de
// bloque" con las mismas tramas: es la medida que decide el overhead por
// llamada de V4.
//
// El troceado se mueve con Vocoder::setTestChunking (hook de TEST); con 0,0
// queda el default de producto 1024/16.

#include "../Source/Audio/DSP/MelSpectrogram.h"
#include "../Source/Audio/FCPEPitchDetector.h"
#include "../Source/Audio/Vocoder.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "TestAssert.h"

#include <juce_dsp/juce_dsp.h>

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

struct Comparison
{
    float maxAbs = 0.0f;
    double rms = 0.0;
    size_t compared = 0;
};

Comparison compare(const std::vector<float> &a, const std::vector<float> &b)
{
    Comparison result;
    const size_t count = std::min(a.size(), b.size());
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i)
    {
        const float diff = std::abs(a[i] - b[i]);
        result.maxAbs = std::max(result.maxAbs, diff);
        sum += static_cast<double>(diff) * diff;
    }
    result.compared = count;
    result.rms = count > 0 ? std::sqrt(sum / count) : 0.0;
    return result;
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
    CHECK(start >= 0 && length > 0);
    juce::AudioBuffer<float> buffer(1, static_cast<int>(length));
    const bool ok = reader->read(&buffer, 0, static_cast<int>(length), start, true, false);
    CHECK(ok);
    const float *p = buffer.getReadPointer(0);
    return std::vector<float>(p, p + length);
}

// --- 0.6 V4: costuras y set de escucha ---------------------------------------

void writeWav(const juce::File &file, const std::vector<float> &samples, double sampleRate)
{
    file.deleteFile();
    std::unique_ptr<juce::FileOutputStream> stream(file.createOutputStream());
    CHECK(stream != nullptr);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(
        wav.createWriterFor(stream.get(), sampleRate, 1, 24, {}, 0));
    CHECK(writer != nullptr);
    stream.release(); // el writer es dueno
    juce::AudioBuffer<float> buffer(1, static_cast<int>(samples.size()));
    std::copy(samples.begin(), samples.end(), buffer.getWritePointer(0));
    CHECK(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

struct SeamMetrics
{
    float worstMax = 0.0f;
    double worstRms = 0.0;
    size_t worstSeam = 0;
    size_t seams = 0;
};

SeamMetrics measureSeams(const std::vector<float> &reference,
                         const std::vector<float> &candidate, size_t stepFrames,
                         int hopSize, int sampleRate)
{
    SeamMetrics result;
    const size_t window = static_cast<size_t>(sampleRate) / 50; // 20 ms
    const size_t total = std::min(reference.size(), candidate.size());
    for (size_t seam = stepFrames; seam * static_cast<size_t>(hopSize) < total;
         seam += stepFrames)
    {
        const size_t center = seam * static_cast<size_t>(hopSize);
        const size_t from = center > window ? center - window : 0;
        const size_t to = std::min(total, center + window);
        float maxAbs = 0.0f;
        double sum = 0.0;
        for (size_t i = from; i < to; ++i)
        {
            const float diff = std::abs(reference[i] - candidate[i]);
            maxAbs = std::max(maxAbs, diff);
            sum += static_cast<double>(diff) * diff;
        }
        const double rms = std::sqrt(sum / static_cast<double>(to - from));
        if (maxAbs > result.worstMax)
        {
            result.worstMax = maxAbs;
            result.worstRms = rms;
            result.worstSeam = center;
        }
        ++result.seams;
    }
    return result;
}

// Diferencia espectral (magnitud, dB) en una ventana de 2048 muestras.
double spectralDiffDb(const std::vector<float> &a, const std::vector<float> &b, size_t center)
{
    constexpr int order = 11;
    constexpr int size = 1 << order;
    if (center < size / 2 || center + size / 2 >= std::min(a.size(), b.size()))
        return 0.0;
    juce::dsp::FFT fft(order);
    std::vector<float> fa(2 * size, 0.0f), fb(2 * size, 0.0f);
    for (int i = 0; i < size; ++i)
    {
        const float hann =
            0.5f - 0.5f * std::cos(2.0f * 3.14159265f * i / (size - 1));
        fa[static_cast<size_t>(i)] = a[center - size / 2 + i] * hann;
        fb[static_cast<size_t>(i)] = b[center - size / 2 + i] * hann;
    }
    fft.performFrequencyOnlyForwardTransform(fa.data());
    fft.performFrequencyOnlyForwardTransform(fb.data());
    double worst = 0.0;
    for (int bin = 1; bin < size / 2; ++bin)
    {
        const double magA = fa[static_cast<size_t>(bin)] + 1.0e-9;
        const double magB = fb[static_cast<size_t>(bin)] + 1.0e-9;
        if (magA < 1.0e-4 && magB < 1.0e-4)
            continue; // bins sin energia
        worst = std::max(worst, std::abs(20.0 * std::log10(magB / magA)));
    }
    return worst;
}
} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 3)
    {
        // Herramienta de medida, no un test unitario: en CTest (sin argumentos)
        // no falla, solo dice como se usa.
        std::printf("VocoderChunkSweepTests: herramienta de medida.\n"
                    "  uso: <models> <wav> [inicio_s] [duracion_s] [device] [salida_dir]\n");
        return 0;
    }

    const juce::File models(juce::String::fromUTF8(argv[1]));
    const juce::File wav(juce::String::fromUTF8(argv[2]));
    CHECK(models.isDirectory());
    CHECK(wav.existsAsFile());

    const double startSeconds = argc >= 4 ? std::atof(argv[3]) : 50.88;
    const double lengthSeconds = argc >= 5 ? std::atof(argv[4]) : 37.925;
    const juce::String onlyDevice = argc >= 6 ? juce::String(argv[5]) : juce::String();
    const juce::File outDir = argc >= 7 ? juce::File(juce::String::fromUTF8(argv[6]))
                                        : juce::File();

    CHECK(OnnxRuntime::useLinkedRuntimeForTesting());
    CHECK(OnnxRuntime::isAvailable());

    double sampleRate = 48000.0;
    const auto audio = loadSegment(wav, startSeconds, lengthSeconds, sampleRate);
    std::printf("Audio: %.3f s, %zu samples, %.0f Hz\n", lengthSeconds, audio.size(), sampleRate);
    if (outDir != juce::File())
    {
        outDir.createDirectory();
        writeWav(outDir.getChildFile("original_segment.wav"), audio, sampleRate);
    }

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
    CHECK(frames > 0);
    std::vector<std::vector<float>> melTrimmed(mel.begin(), mel.begin() + frames);
    std::vector<float> f0Trimmed(f0.begin(), f0.begin() + frames);
    std::printf("Frames: %zu (%.2f s a hop %d)\n", frames,
                frames * static_cast<double>(HOP_SIZE) / sampleRate, HOP_SIZE);

    // 1024 primero: es la referencia contra la que se compara el resto.
    const int chunkSizes[] = {1024, 512, 768, 1536};
    const juce::StringArray devices = onlyDevice.isNotEmpty()
                                          ? juce::StringArray(onlyDevice)
                                          : juce::StringArray("DirectML", "CPU");

    for (const auto &device : devices)
    {
        Vocoder vocoder;
        vocoder.setExecutionDevice(device);
        const auto startedLoad = Clock::now();
        const bool loaded = vocoder.loadModel(models.getChildFile("pc_nsf_hifigan.onnx"));
        std::printf("\nDevice pedido: %s  efectivo: %s  load %.0f ms  ok=%d\n",
                    device.toRawUTF8(), vocoder.getEffectiveExecutionDevice().toRawUTF8(),
                    msSince(startedLoad), loaded ? 1 : 0);
        if (!loaded)
            continue;

        // Warm-up: la primera inferencia de una sesion paga la inicializacion
        // de kernels (sobre todo DirectML); no entra en el barrido.
        {
            Vocoder::setTestChunking(1024, 16);
            const size_t warmFrames = std::min<size_t>(frames, 256);
            std::vector<std::vector<float>> warmMel(melTrimmed.begin(),
                                                    melTrimmed.begin() +
                                                        static_cast<ptrdiff_t>(warmFrames));
            std::vector<float> warmF0(f0Trimmed.begin(),
                                      f0Trimmed.begin() + static_cast<ptrdiff_t>(warmFrames));
            (void)vocoder.infer(warmMel, warmF0);
        }

        std::vector<float> reference;
        double referenceMs = 0.0;
        for (int size : chunkSizes)
        {
            const size_t overlap = static_cast<size_t>(std::max(1, size / 64));
            Vocoder::setTestChunking(static_cast<size_t>(size), overlap);
            auto output = vocoder.infer(melTrimmed, f0Trimmed); // primera (caliente)
            const auto t0 = Clock::now();
            output = vocoder.infer(melTrimmed, f0Trimmed);      // medida
            const double elapsed = msSince(t0);
            CHECK(!output.empty());
            const auto hash = fnvHash(output);
            if (size == 1024)
            {
                reference = output;
                referenceMs = elapsed;
            }
            std::printf("  chunk %4d overlap %2zu: %8.2f ms  %zu muestras  peak %.3f  hash %016llx",
                        size, overlap, elapsed, output.size(), peakOf(output),
                        static_cast<unsigned long long>(hash));
            if (size != 1024 && !reference.empty())
            {
                const auto diff = compare(reference, output);
                std::printf("  vs1024 max %.3e rms %.3e", diff.maxAbs, diff.rms);
            }
            std::printf("\n");

            if (outDir != juce::File())
                writeWav(outDir.getChildFile("chunk_" + juce::String(size) + ".wav"),
                         output, sampleRate);

            if (size != 1024 && !reference.empty())
            {
                const size_t step = static_cast<size_t>(size) - overlap;
                const auto seams = measureSeams(reference, output, step, HOP_SIZE,
                                                static_cast<int>(sampleRate));
                const double worstDb = spectralDiffDb(reference, output,
                                                      seams.worstSeam);
                std::printf("      costuras %zu: peor max %.3e rms %.3e en %.3f s; "
                            "peor bin %.1f dB\n",
                            seams.seams, seams.worstMax, seams.worstRms,
                            seams.worstSeam / sampleRate, worstDb);
                if (outDir != juce::File() && seams.worstSeam > 0)
                {
                    const size_t half = static_cast<size_t>(sampleRate);
                    const size_t from = seams.worstSeam > half ? seams.worstSeam - half : 0;
                    const size_t to = std::min(reference.size(),
                                               seams.worstSeam + half);
                    const size_t toOut = std::min(output.size(), to);
                    std::vector<float> refExcerpt(reference.begin() + static_cast<ptrdiff_t>(from),
                                                  reference.begin() + static_cast<ptrdiff_t>(to));
                    std::vector<float> outExcerpt(output.begin() + static_cast<ptrdiff_t>(from),
                                                  output.begin() + static_cast<ptrdiff_t>(toOut));
                    writeWav(outDir.getChildFile("seam1024_" + juce::String(size) + ".wav"),
                             refExcerpt, sampleRate);
                    writeWav(outDir.getChildFile("seam" + juce::String(size) + ".wav"),
                             outExcerpt, sampleRate);
                }
            }
        }

        // V4: una inferencia larga contra N bloques, mismas tramas.
        Vocoder::setTestChunking(1024, 16);
        const auto longStart = Clock::now();
        auto longOutput = vocoder.infer(melTrimmed, f0Trimmed);
        const double longMs = msSince(longStart);
        std::printf("  largo 1 llamada (%zu tramas): %.2f ms, %zu muestras\n", frames,
                    longMs, longOutput.size());

        const size_t blocks = 15; // forma medida del item en V1
        std::vector<std::vector<std::vector<float>>> blockMel;
        std::vector<std::vector<float>> blockF0;
        std::vector<size_t> offsets;
        for (size_t i = 0; i < blocks; ++i)
        {
            const size_t from = frames * i / blocks;
            const size_t to = frames * (i + 1) / blocks;
            blockMel.emplace_back(melTrimmed.begin() + static_cast<ptrdiff_t>(from),
                                  melTrimmed.begin() + static_cast<ptrdiff_t>(to));
            blockF0.emplace_back(f0Trimmed.begin() + static_cast<ptrdiff_t>(from),
                                 f0Trimmed.begin() + static_cast<ptrdiff_t>(to));
            offsets.push_back(from);
        }
        std::vector<float> blockOutput(melTrimmed.size() * static_cast<size_t>(HOP_SIZE), 0.0f);
        const auto blocksStart = Clock::now();
        for (size_t i = 0; i < blocks; ++i)
        {
            auto part = vocoder.infer(blockMel[i], blockF0[i]);
            const size_t dst = offsets[i] * static_cast<size_t>(HOP_SIZE);
            const size_t copy = std::min(part.size(), blockOutput.size() - dst);
            std::copy(part.begin(), part.begin() + static_cast<ptrdiff_t>(copy),
                      blockOutput.begin() + static_cast<ptrdiff_t>(dst));
        }
        const double blocksMs = msSince(blocksStart);
        blockOutput.resize(longOutput.size());
        const auto blockDiff = compare(longOutput, blockOutput);
        std::printf("  %zu bloques (%zu tramas c/u): %.2f ms  largo %.2f ms  ratio %.2fx",
                    blocks, frames / blocks, blocksMs, longMs, blocksMs / longMs);
        std::printf("  audio bloques-vs-largo max %.3e rms %.3e\n", blockDiff.maxAbs,
                    blockDiff.rms);
    }

    Vocoder::setTestChunking(0, 0); // default 1024/16
    std::printf("\nVocoderChunkSweepTests: OK (default restaurado)\n");
    return 0;
}
