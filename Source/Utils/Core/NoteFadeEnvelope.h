#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

/**
 * 0.3.13: per-note gain fades.
 *
 * A fade covers the first `fadeInFrames` analysis frames of the note (or the
 * last `fadeOutFrames`), with `t` running 0 at the outer note edge to 1 at the
 * inner end of the fade. The gain is
 *
 *     g(t) = t + curve * t * (1 - t)      (clamped to 0..1)
 *
 * so `curve = 0` is the linear ramp, `-1` is concave (slow start, "inward")
 * and `+1` is convex (fast start, "outward"). At the outer edge t = 0 and
 * g = 0 exactly; at the inner end t = 1 and g = 1 exactly.
 *
 * The envelope is 1 outside every note. It is multiplied after NoteGainCurve
 * (volume/mute) in IncrementalSynthesizer, so the two amplitude edits compose
 * without changing each other's law.
 */
namespace NoteFadeEnvelope
{
struct Region
{
    int start = 0;       // sample, inclusive
    int end = 0;         // sample, exclusive
    int fadeInFrames = 0;
    int fadeOutFrames = 0;
    float fadeInCurve = 0.0f;
    float fadeOutCurve = 0.0f;
};

inline float curveGain(float t, float curve)
{
    t = std::clamp(t, 0.0f, 1.0f);
    curve = std::clamp(curve, -1.0f, 1.0f);
    return std::clamp(t + curve * t * (1.0f - t), 0.0f, 1.0f);
}

inline int fadeSamplesForFrames(int frames, int hopSize)
{
    return std::max(0, frames) * std::max(1, hopSize);
}

/** Gain of one region at one absolute sample. 1 outside the note. */
inline float gainAtSample(const Region& region, int sample, int hopSize)
{
    if (sample < region.start || sample >= region.end)
        return 1.0f;

    const int fadeInSamples =
        fadeSamplesForFrames(region.fadeInFrames, hopSize);
    const int fadeOutSamples =
        fadeSamplesForFrames(region.fadeOutFrames, hopSize);
    float gain = 1.0f;

    if (fadeInSamples > 0 && sample < region.start + fadeInSamples)
    {
        const float t = static_cast<float>(sample - region.start) /
                        static_cast<float>(fadeInSamples);
        gain *= curveGain(t, region.fadeInCurve);
    }
    if (fadeOutSamples > 0 && sample >= region.end - fadeOutSamples)
    {
        const float t = static_cast<float>(region.end - sample) /
                        static_cast<float>(fadeOutSamples);
        gain *= curveGain(t, region.fadeOutCurve);
    }
    return gain;
}

/**
 * Gain for [start, start + count) of a whole audio buffer. `count <= 0` or an
 * empty region list returns an empty vector (the caller can skip the stage).
 */
inline std::vector<float> build(const std::vector<Region>& regions, int start,
                                int count, int totalSamples, int hopSize)
{
    if (count <= 0 || totalSamples <= 0 || regions.empty())
        return {};

    const int first = std::max(0, start);
    const int last = std::min(totalSamples, start + count);
    if (last <= first)
        return {};

    std::vector<float> result(static_cast<size_t>(count), 1.0f);
    for (const auto& region : regions)
    {
        const int from = std::max(first, region.start);
        const int to = std::min(last, region.end);
        if (from >= to)
            continue;
        for (int sample = from; sample < to; ++sample)
            result[static_cast<size_t>(sample - start)] *=
                gainAtSample(region, sample, hopSize);
    }
    return result;
}
} // namespace NoteFadeEnvelope
