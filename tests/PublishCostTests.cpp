// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.6 V3 (estudio de viabilidad): coste de publicacion/commit, solo medida.
//
// Mide, sobre un buffer del tamano real del item (37,925 s a 48 kHz), lo que
// cuesta cada pieza del camino de publicacion: buildPublishAudio, la copia del
// buffer publicado, el thumbnail que arma setProcessedAudio, la copia profunda
// del Project y el archivo binario ARA. No toca el producto.

#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "TestAssert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double median(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    return values.empty() ? 0.0 : values[values.size() / 2];
}

template <typename Fn>
double measureMs(Fn &&fn, int reps = 7)
{
    (void)fn(); // calentar
    std::vector<double> times;
    for (int i = 0; i < reps; ++i)
    {
        const auto t0 = Clock::now();
        (void)fn();
        times.push_back(msSince(t0));
    }
    return median(times);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    constexpr int sampleRate = 48000;
    constexpr double seconds = 37.925;
    constexpr int frames = 3556; // item real a hop 512
    const int samples = static_cast<int>(seconds * sampleRate);

    Project project;
    auto &data = project.getAudioData();
    data.sampleRate = sampleRate;
    data.waveform.setSize(1, samples);
    data.originalWaveform.setSize(1, samples);
    for (int i = 0; i < samples; ++i)
    {
        const float value = 0.25f * std::sin(2.0f * 3.14159265f * 220.0f * i / sampleRate);
        data.waveform.setSample(0, i, value);
        data.originalWaveform.setSample(0, i, value);
    }
    data.melSpectrogram.assign(static_cast<size_t>(frames),
                               std::vector<float>(128, 0.1f));
    for (auto *series : {&data.rawF0, &data.cleanedF0, &data.denseF0, &data.f0,
                         &data.baseF0, &data.basePitch, &data.deltaPitch})
        series->assign(static_cast<size_t>(frames), 220.0f);
    data.voicedMask.assign(static_cast<size_t>(frames), true);
    data.vadMask.assign(static_cast<size_t>(frames), true);

    volatile float sink = 0.0f;

    const double buildOff = measureMs([&] {
        auto out = project.buildPublishAudio();
        sink = sink + out.getSample(0, 0);
    });
    project.setBypassProcessing(true);
    std::vector<float> bypassAudio;
    const double buildOn = measureMs([&] {
        auto out = project.buildPublishAudio();
        bypassAudio = out.getMagnitude(0, out.getNumSamples()) > 0.0f
                          ? std::vector<float>{out.getSample(0, 10)}
                          : std::vector<float>{};
    });
    project.setBypassProcessing(false);

    const double copyMs = measureMs([&] {
        juce::AudioBuffer<float> copy;
        copy.makeCopyOf(data.waveform);
        sink = sink + copy.getSample(0, 0);
    });

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();
    juce::AudioThumbnailCache thumbnailCache{8};
    juce::AudioThumbnail thumbnail(128, formatManager, thumbnailCache);
    const double thumbMs = measureMs([&] {
        thumbnail.reset(data.waveform.getNumChannels(), sampleRate,
                        data.waveform.getNumSamples());
        thumbnail.addBlock(0, data.waveform, 0, data.waveform.getNumSamples());
    });

    const double projectCopyMs = measureMs([&] {
        Project copy(project);
        sink = sink + copy.getAudioData().waveform.getSample(0, 0);
    });

    juce::MemoryBlock archive;
    const double archiveMs = measureMs([&] {
        archive.setSize(0);
        ProjectSerializer::toBinaryArchive(project, archive,
                                           ProjectSerializer::BinaryArchiveMode::hostBackedARA);
    });

    juce::MemoryBlock archiveCopy;
    const double archiveCopyMs = measureMs([&] {
        archiveCopy = archive;
    });

    std::printf("Buffer: %d muestras (%.3f s a %d Hz), mel %d x 128, %d notas (0)\n",
                samples, seconds, sampleRate, frames, 0);
    std::printf("  buildPublishAudio (sin bypass): %7.2f ms\n", buildOff);
    std::printf("  buildPublishAudio (bypass)    : %7.2f ms\n", buildOn);
    std::printf("  makeCopyOf (1 buffer)         : %7.2f ms\n", copyMs);
    std::printf("  thumbnail reset+addBlock      : %7.2f ms\n", thumbMs);
    std::printf("  copia profunda de Project     : %7.2f ms (sin notas)\n", projectCopyMs);
    std::printf("  archivo binario ARA           : %7.2f ms (%zu B)\n", archiveMs,
                archive.getSize());
    std::printf("  copia del archivo             : %7.2f ms\n", archiveCopyMs);
    std::printf("  suma publicacion (sin archivo): %7.2f ms\n",
                buildOff + copyMs + thumbMs);
    std::printf("\nPublishCostTests: OK (sink %.3f)\n", static_cast<double>(sink));
    return 0;
}
