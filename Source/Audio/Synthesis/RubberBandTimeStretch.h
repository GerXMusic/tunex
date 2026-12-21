#pragma once

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

/**
 * Rubber Band R3 (Finer) offline time stretcher used by TuneX timing edits.
 *
 * One request stretches a mono source span to an exact destination length,
 * keeping pitch untouched (pitch ratio 1.0). R3 is always requested with
 * OptionEngineFiner and the wrapper refuses to run if the linked library did
 * not activate the R3 engine.
 */
class RubberBandTimeStretch
{
public:
    struct Result
    {
        bool ok = false;
        bool cancelled = false;
        int engineVersion = 0;
        std::string error;
        std::vector<float> samples;
    };

    /// Stretch a mono span to exactly targetOutputSamples. The output keeps
    /// pitch intact (pitch scale 1.0).
    static Result stretch(const float* input, int inputSamples,
                          int targetOutputSamples, int sampleRate,
                          const std::atomic<bool>* cancelFlag = nullptr);

    struct ContextResult
    {
        bool ok = false;
        bool cancelled = false;
        int engineVersion = 0;
        std::string error;
        /// Full stretched output, including the stretched context on both sides.
        std::vector<float> samples;
        /// Index in samples where the requested body starts.
        int bodyOffset = 0;
        /// Length of the requested body (targetOutputSamples).
        int bodyLength = 0;
    };

    /// Stretch the body [bodyStart, bodyEnd) of a larger mono source slice to
    /// exactly targetOutputSamples, keeping the stretched context around it.
    /// Absolute positions are in samples and share the same origin as
    /// sourceStartSample.
    static ContextResult stretchWithContextFull(const float* source,
                                                int sourceSamples,
                                                int sourceStartSample,
                                                int bodyStart, int bodyEnd,
                                                int targetOutputSamples,
                                                int contextSamples,
                                                int sampleRate,
                                                const std::atomic<bool>* cancelFlag = nullptr);

    /// Same as stretchWithContextFull, returning only the body.
    static Result stretchWithContext(const float* source, int sourceSamples,
                                     int sourceStartSample, int bodyStart,
                                     int bodyEnd, int targetOutputSamples,
                                     int contextSamples, int sampleRate,
                                     const std::atomic<bool>* cancelFlag = nullptr);
};
