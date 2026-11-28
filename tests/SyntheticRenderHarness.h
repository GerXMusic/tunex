// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// Oráculo sintético determinista del render (V1, D-393).
//
// Una partitura corta y fija -tres notas separadas por silencio real de D-129-
// se convierte en señal y en Project con la misma receta siempre, y se renderiza
// por el camino de producción: `renderPlan::build` + un pase por bloque de
// `IncrementalSynthesizer`, igual que `EditorController::runIncrementalPass`.
//
// No se guardan WAVs. Cada escenario compara dos renders de la MISMA ejecución
// (hash de los bits, o max|diff|) y deja impresas las huellas (hash, pico, RMS,
// salto máximo). Los hashes no se congelan como constantes: cambian con la
// arquitectura y con el compilador, y la matriz congelada sería falsa en macOS.
// La regla es la del proyecto: el audio de una edición no cambia; si cambia, se
// ve en el diff, no en un número que hay que re-aprender.
//
// Todo lo que este fichero imprime es instrumento de medida; el criterio lo pone
// cada test.

#pragma once

#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/RenderPlan.h"
#include "../Source/Utils/Core/Constants.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace synthetic {

constexpr int kSampleRate = 48000;
constexpr int kHop = HOP_SIZE;
constexpr double kPi = 3.14159265358979323846;

struct NoteSpec
{
    int startFrame = 0;
    int endFrame = 0;
    float midi = 60.0f;
};

struct Score
{
    int totalFrames = 0;
    std::vector<NoteSpec> notes;

    // Tres notas con 8 tramas de silencio entre ellas (~85 ms): el plan produce
    // un bloque por nota y la costura de cada bloque cae en un silencio.
    static Score threeNotes()
    {
        Score score;
        score.totalFrames = 420;
        score.notes = {{40, 140, 57.0f}, {148, 248, 60.0f}, {256, 356, 62.0f}};
        return score;
    }
};

inline float midiHz(float midi)
{
    return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
}

// Señal de la partitura: tres parciales, fase nueva en cada nota y fades de
// 10 ms en los bordes. Sin ruido, sin estado repartido: el mismo Score da los
// mismos bits en cualquier ejecución.
inline juce::AudioBuffer<float> makeSignal(const Score &score)
{
    juce::AudioBuffer<float> buffer(1, score.totalFrames * kHop);
    buffer.clear();
    const int fade = kSampleRate / 100; // 10 ms
    for (const auto &spec : score.notes)
    {
        const int first = spec.startFrame * kHop;
        const int last = spec.endFrame * kHop;
        const double frequency = static_cast<double>(midiHz(spec.midi));
        double phase = 0.0;
        for (int i = first; i < last; ++i)
        {
            phase += 2.0 * kPi * frequency / kSampleRate;
            float value = 0.30f * static_cast<float>(std::sin(phase)) +
                          0.12f * static_cast<float>(std::sin(2.0 * phase)) +
                          0.06f * static_cast<float>(std::sin(3.0 * phase));
            const int fromStart = i - first;
            const int fromEnd = last - 1 - i;
            if (fromStart < fade)
                value *= static_cast<float>(fromStart) / static_cast<float>(fade);
            if (fromEnd < fade)
                value *= static_cast<float>(fromEnd) / static_cast<float>(fade);
            buffer.setSample(0, i, value);
        }
    }
    return buffer;
}

inline Project makeProject(const Score &score)
{
    Project project;
    auto &audio = project.getAudioData();
    audio.sampleRate = kSampleRate;
    const auto signal = makeSignal(score);
    audio.originalWaveform.makeCopyOf(signal);
    audio.waveform.makeCopyOf(signal);

    audio.melSpectrogram.assign(static_cast<size_t>(score.totalFrames),
                                std::vector<float>(NUM_MELS, 1.0f));
    audio.denseF0.assign(static_cast<size_t>(score.totalFrames), 0.0f);
    audio.voicedMask.assign(static_cast<size_t>(score.totalFrames), false);

    for (const auto &spec : score.notes)
    {
        for (int frame = spec.startFrame; frame < spec.endFrame; ++frame)
        {
            audio.voicedMask[static_cast<size_t>(frame)] = true;
            audio.denseF0[static_cast<size_t>(frame)] = midiHz(spec.midi);
        }
        Note note(spec.startFrame, spec.endFrame, spec.midi);
        note.setOriginalMidiNote(spec.midi);
        note.setOriginalDeltaPitch(
            std::vector<float>(spec.endFrame - spec.startFrame, 0.0f));
        project.addNote(note);
    }

    PitchCurveProcessor::rebuildBaseFromNotes(project);
    return project;
}

// Primer render de un proyecto recién analizado: no hay notas sucias, así que
// el único ancla es el rango F0 completo (el mismo camino que usa el test de
// referencia de CommitSeamTests).
inline void markWholeRangeDirty(Project &project)
{
    for (auto &note : project.getNotes())
        note.clearDirty();
    project.setF0DirtyRange(
        0, static_cast<int>(project.getAudioData().melSpectrogram.size()));
}

// Un pase, en el hilo de mensajes, como lo lanza el editor. `block` no nulo es
// el bloque del plan inmutable (D-292); nulo es el recorrido sin plan.
inline bool renderAndWait(Project &project, SynthesisEngineType engine,
                          const renderPlan::Block *block = nullptr,
                          const char *label = "render", int timeoutMs = 60000)
{
    IncrementalSynthesizer synthesizer;
    synthesizer.setProject(&project);
    synthesizer.setSynthesisEngine(engine);
    if (block != nullptr)
        synthesizer.setRenderPlanBlock(*block);

    std::atomic<bool> finished{false};
    std::atomic<bool> success{false};
    synthesizer.synthesizeRegion(
        nullptr, [&](bool ok)
        {
            success.store(ok);
            finished.store(true);
        });

    const double deadline =
        juce::Time::getMillisecondCounterHiRes() + static_cast<double>(timeoutMs);
    while (!finished.load() &&
           juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    if (!finished.load())
    {
        std::cout << label << ": el render no terminó en " << timeoutMs << " ms\n";
        return false;
    }
    return success.load();
}

// Cadena del producto: el plan se construye UNA vez y cada pase recibe su
// bloque. Un plan solo-F0 (edición de curva) hace un pase sin bloque.
// Devuelve el número de pases, o -1 si alguno falló.
inline int renderPlanChain(Project &project, SynthesisEngineType engine,
                           const char *label = "chain",
                           std::uint64_t revision = 0)
{
    const auto plan = renderPlan::build(project, engine, revision);
    if (plan.empty())
        return 0;
    int passes = 0;
    for (const auto &block : plan.blocks)
    {
        if (!renderAndWait(project, engine, &block, label))
            return -1;
        ++passes;
    }
    if (plan.blocks.empty() && plan.f0StartFrame >= 0)
    {
        if (!renderAndWait(project, engine, nullptr, label))
            return -1;
        ++passes;
    }
    return passes;
}

// FNV-1a de 64 bits sobre los bits de las muestras de un canal en [first, last).
inline std::uint64_t hashSamples(const juce::AudioBuffer<float> &buffer,
                                 int firstSample, int lastSample)
{
    std::uint64_t hash = 1469598103934665603ull;
    const int n = std::min({buffer.getNumSamples(), lastSample});
    const float *data = buffer.getReadPointer(0);
    for (int i = std::max(0, firstSample); i < n; ++i)
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, data + i, sizeof(bits));
        for (int byte = 0; byte < 4; ++byte)
        {
            hash ^= static_cast<std::uint64_t>((bits >> (byte * 8)) & 0xFFu);
            hash *= 1099511628211ull;
        }
    }
    return hash;
}

inline std::uint64_t hashFrames(const juce::AudioBuffer<float> &buffer,
                                int firstFrame, int lastFrame)
{
    return hashSamples(buffer, firstFrame * kHop, lastFrame * kHop);
}

struct Features
{
    std::uint64_t hash = 0;
    float peak = 0.0f;
    float rms = 0.0f;
    float maxStep = 0.0f;
    int samples = 0;
};

inline Features measure(const juce::AudioBuffer<float> &buffer, int firstFrame,
                        int lastFrame)
{
    Features f;
    const int first = std::max(0, firstFrame * kHop);
    const int last = std::min(buffer.getNumSamples(), lastFrame * kHop);
    f.samples = std::max(0, last - first);
    f.hash = hashSamples(buffer, first, last);
    const float *data = buffer.getReadPointer(0);
    double sum = 0.0;
    for (int i = first; i < last; ++i)
    {
        const float v = data[i];
        f.peak = std::max(f.peak, std::abs(v));
        sum += static_cast<double>(v) * v;
        if (i > first)
            f.maxStep = std::max(f.maxStep, std::abs(v - data[i - 1]));
    }
    if (f.samples > 0)
        f.rms = static_cast<float>(std::sqrt(sum / f.samples));
    return f;
}

inline float db(float amplitude)
{
    return 20.0f * std::log10(std::max(amplitude, 1.0e-9f));
}

inline float maxAbsDiff(const juce::AudioBuffer<float> &a,
                        const juce::AudioBuffer<float> &b, int firstFrame,
                        int lastFrame)
{
    float worst = 0.0f;
    const int n = std::min({a.getNumSamples(), b.getNumSamples(), lastFrame * kHop});
    for (int i = std::max(0, firstFrame * kHop); i < n; ++i)
        worst = std::max(worst, std::abs(a.getSample(0, i) - b.getSample(0, i)));
    return worst;
}

inline void printFeatures(const char *label, const Features &f)
{
    std::printf("%-22s hash=%016llx pico=%.4f rms=%.1f dBFS salto=%.4f\n",
                label, static_cast<unsigned long long>(f.hash), f.peak,
                db(f.rms), f.maxStep);
}

} // namespace synthetic
