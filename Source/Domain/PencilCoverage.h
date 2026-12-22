#pragma once

// 0.4.17 (D-464): one acoustic rule for the pencil coverage and for the F0
// drawing. The pencil only exists where the voice/source has a vowel-like
// frame. A silent frame, a sibilant/consonant or a real gap ends the trace:
// the curve stops there instead of returning to the note centre.

#include "../Models/Note.h"
#include "../Models/Project.h"
#include "../Utils/Core/Constants.h"
#include "NoteWaveformSpan.h"

#include <algorithm>
#include <cmath>

namespace PencilCoverage
{
constexpr float kAudibleRms = 0.008f;
constexpr float kSibilantZcr = 0.18f;

struct FrameAcoustics
{
    float zeroCrossingRate = 0.0f;
    float rms = 0.0f;
    bool valid = false;
};

inline FrameAcoustics measureFrame(const float* samples, int totalSamples,
                                   int hopSize, int frame)
{
    FrameAcoustics result;
    if (samples == nullptr || totalSamples <= 0 || hopSize <= 0 || frame < 0)
        return result;

    const int first = frame * hopSize;
    if (first >= totalSamples)
        return result;
    const int last = std::min(totalSamples, first + hopSize);
    if (last - first < 3)
        return result;

    int changes = 0;
    double sum = 0.0;
    for (int i = first + 1; i < last; ++i)
    {
        if (std::signbit(samples[i - 1]) != std::signbit(samples[i]))
            ++changes;
        sum += static_cast<double>(samples[i]) * samples[i];
    }

    result.zeroCrossingRate =
        static_cast<float>(changes) / static_cast<float>(last - first - 1);
    result.rms =
        static_cast<float>(std::sqrt(sum / static_cast<double>(last - first)));
    result.valid = true;
    return result;
}

inline int sourceFrameFor(const Note& note, int destinationFrame)
{
    const int dstStart = note.getStartFrame();
    const int dstLength = std::max(1, note.getEndFrame() - dstStart);
    const int srcStart = note.getSrcStartFrame();
    const int srcLength = std::max(1, note.getSrcEndFrame() - srcStart);
    const double offset = static_cast<double>(destinationFrame - dstStart);
    const int mapped = srcStart + static_cast<int>(std::lround(
                                    offset * static_cast<double>(srcLength) /
                                    static_cast<double>(dstLength)));
    return std::clamp(mapped, srcStart, srcStart + srcLength - 1);
}

// 0.6.1: 0.6.0 entrega el audio de una edicion de tiempo ya alineado en
// coordenadas de DESTINO dentro de waveform. Solo entonces la acustica se lee
// en destinationFrame; mientras el render no esta al dia (o en tests con la
// onda en dominio de fuente) se conserva la lectura en sourceFrameFor.
inline bool waveformAlignedToDestination(const Note& note)
{
    return noteWaveformSpan::waveformAlignedToDestination(note);
}

inline FrameAcoustics acousticsAt(const Project& project, const Note& note,
                                  int destinationFrame)
{
    const auto& audio = project.getAudioData();
    if (audio.waveform.getNumChannels() <= 0 ||
        audio.waveform.getNumSamples() <= 0)
        return {};
    const int frame = waveformAlignedToDestination(note)
                          ? destinationFrame
                          : sourceFrameFor(note, destinationFrame);
    return measureFrame(audio.waveform.getReadPointer(0),
                        audio.waveform.getNumSamples(), HOP_SIZE, frame);
}

// A frame the gesture may paint (and the pencil layer may ramp into/out of):
// a vowel, including a detector dropout on a vowel. Silence and a
// consonant/sibilant are not coverable. Without a waveform the old voice rule
// is kept for synthetic/legacy projects.
inline bool frameCoverable(const Project& project, const Note& note,
                           int destinationFrame)
{
    const auto& audio = project.getAudioData();
    const int sourceFrame = sourceFrameFor(note, destinationFrame);
    const bool voiced =
        audio.voicedMask.empty() ||
        (sourceFrame >= 0 &&
         sourceFrame < static_cast<int>(audio.voicedMask.size()) &&
         audio.voicedMask[static_cast<size_t>(sourceFrame)]);

    if (audio.waveform.getNumChannels() <= 0 ||
        audio.waveform.getNumSamples() <= 0)
        return voiced;

    const auto acoustics = acousticsAt(project, note, destinationFrame);
    if (!acoustics.valid || acoustics.rms <= kAudibleRms)
        return false;
    if (acoustics.zeroCrossingRate >= kSibilantZcr)
        return false;
    return true;
}

// The F0 drawing gate: a sibilant/consonant has no sung pitch, even when a
// false-positive voiced mask says otherwise. The main curve must break there.
inline bool frameNoisy(const Project& project, const Note& note,
                       int destinationFrame)
{
    const auto acoustics = acousticsAt(project, note, destinationFrame);
    return acoustics.valid && acoustics.rms > kAudibleRms &&
           acoustics.zeroCrossingRate >= kSibilantZcr;
}
} // namespace PencilCoverage
