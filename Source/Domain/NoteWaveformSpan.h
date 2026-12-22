#pragma once

// 0.6.1: 0.6.0 entrega el audio de una edicion de tiempo ya estirado en
// AudioData::waveform y en coordenadas de DESTINO. El tramo de fuente
// (srcStart..srcEnd) sigue siendo el del analisis y solo vale para la fuente
// original; leerlo sobre el render desplazaba el trozo de onda. Mientras el
// render no esta al dia (arrastre o render pendiente) se usa la fuente
// original estirada al ancho visual, que es el preview fiel.

#include "../Models/Project.h"
#include "../Utils/Core/Constants.h"

#include <algorithm>

namespace noteWaveformSpan
{
struct Span
{
    const float *samples = nullptr;
    int totalSamples = 0;
    int startSample = 0;
    int endSample = 0;
    int firstFrame = 0;
    int lastFrame = 0;
    bool destinationFrames = false;
};

inline bool waveformAlignedToDestination(const Note &note)
{
    if (note.hasTimingPreview())
        return false;
    const bool timingEdited =
        note.getStartFrame() != note.getSrcStartFrame() ||
        note.getEndFrame() != note.getSrcEndFrame();
    return timingEdited && note.hasRenderedEdit() &&
           note.getRenderedStartFrame() == note.getStartFrame() &&
           note.getRenderedEndFrame() == note.getEndFrame();
}

inline Span resolve(const Project &project, const Note &note,
                    bool originalPitchView)
{
    const auto &audioData = project.getAudioData();
    const bool hasOriginalWaveform =
        audioData.originalWaveform.getNumSamples() > 0;
    const bool timingEdited =
        note.getStartFrame() != note.getSrcStartFrame() ||
        note.getEndFrame() != note.getSrcEndFrame();
    const bool renderedAtCurrent =
        note.hasRenderedEdit() &&
        note.getRenderedStartFrame() == note.getStartFrame() &&
        note.getRenderedEndFrame() == note.getEndFrame();
    const bool useOriginalBuffer =
        originalPitchView || note.hasTimingPreview() ||
        (timingEdited && !renderedAtCurrent) ||
        (!timingEdited && note.hasRenderedEdit() && !renderedAtCurrent);
    const juce::AudioBuffer<float> *buffer =
        useOriginalBuffer
            ? (hasOriginalWaveform ? &audioData.originalWaveform
                                   : &audioData.waveform)
            : &audioData.waveform;

    Span span;
    span.destinationFrames = !useOriginalBuffer && timingEdited;
    span.firstFrame =
        span.destinationFrames ? note.getStartFrame() : note.getSrcStartFrame();
    span.lastFrame =
        span.destinationFrames ? note.getEndFrame() : note.getSrcEndFrame();
    span.samples = buffer->getNumSamples() > 0 ? buffer->getReadPointer(0)
                                               : nullptr;
    span.totalSamples = span.samples != nullptr ? buffer->getNumSamples() : 0;
    if (span.samples && span.totalSamples > 0)
    {
        const int startSample = static_cast<int>(
            framesToSeconds(static_cast<float>(span.firstFrame)) *
            audioData.sampleRate);
        const int endSample = static_cast<int>(
            framesToSeconds(static_cast<float>(span.lastFrame)) *
            audioData.sampleRate);
        span.startSample =
            std::max(0, std::min(startSample, span.totalSamples - 1));
        span.endSample =
            std::max(span.startSample + 1,
                     std::min(endSample, span.totalSamples));
    }
    return span;
}
} // namespace noteWaveformSpan
