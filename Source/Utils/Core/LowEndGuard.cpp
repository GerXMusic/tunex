// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "LowEndGuard.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace lowEndGuard
{
namespace
{
constexpr double kCutoffHz = 35.0;
constexpr double kDetectWindowSeconds = 0.040;
constexpr double kExcessThreshold = 2.0;      // +6 dB sobre el subgrave original
constexpr double kMinLowAmplitude = 5.623413e-6; // -105 dBFS RMS
constexpr int kMinTriggerWindows = 2;
constexpr double kEdgeRampSeconds = 0.005;
constexpr double kDifferenceEpsilon = 1.0e-7;
constexpr double kMaxGapSeconds = 0.020;

struct Biquad
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;

    void reset() { z1 = z2 = 0.0; }

    inline double process(double x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// 4.o orden Butterworth pasa-alto: dos secciones biquad con las Q de
// Butterworth. Aplicado hacia delante y hacia atras da fase cero y una
// pendiente efectiva de 48 dB/octava por debajo del corte.
struct HighPassSections
{
    Biquad lower;
    Biquad upper;

    void configure(double sampleRate)
    {
        constexpr double qLower = 0.54119610014619698;
        constexpr double qUpper = 1.3065629648763766;
        configureSection(lower, sampleRate, qLower);
        configureSection(upper, sampleRate, qUpper);
    }

    static void configureSection(Biquad &section, double sampleRate, double q)
    {
        const double w0 = 2.0 * 3.14159265358979323846 * kCutoffHz / sampleRate;
        const double cosW0 = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        section.b0 = (1.0 + cosW0) * 0.5 / a0;
        section.b1 = -(1.0 + cosW0) / a0;
        section.b2 = (1.0 + cosW0) * 0.5 / a0;
        section.a1 = -2.0 * cosW0 / a0;
        section.a2 = (1.0 - alpha) / a0;
        section.reset();
    }

    void reset()
    {
        lower.reset();
        upper.reset();
    }

    inline double process(double x) { return upper.process(lower.process(x)); }
};

// Filtro pasa-alto en fase cero sobre un tramo. Extiende el tramo por
// reflexion impar (50 ms) para que el transitorio del filtro no entre en el
// resultado; luego filtra hacia delante y hacia atras.
void zeroPhaseHighPass(const float *source, int count, double sampleRate,
                       std::vector<float> &output)
{
    output.assign(static_cast<size_t>(std::max(0, count)), 0.0f);
    if (source == nullptr || count <= 0)
        return;

    HighPassSections sections;
    sections.configure(sampleRate);

    const int maxPad = std::max(64, static_cast<int>(std::lround(sampleRate * 0.050)));
    const int pad = std::min(count - 1, maxPad);
    const int total = count + 2 * pad;
    std::vector<double> work(static_cast<size_t>(total), 0.0);

    for (int i = 0; i < count; ++i)
        work[static_cast<size_t>(pad + i)] = static_cast<double>(source[i]);

    const double first = static_cast<double>(source[0]);
    const double last = static_cast<double>(source[count - 1]);
    for (int k = 1; k <= pad; ++k)
    {
        work[static_cast<size_t>(pad - k)] = 2.0 * first - source[k];
        work[static_cast<size_t>(pad + count - 1 + k)] =
            2.0 * last - source[count - 1 - k];
    }

    sections.reset();
    for (int i = 0; i < total; ++i)
        work[static_cast<size_t>(i)] =
            sections.process(work[static_cast<size_t>(i)]);

    sections.reset();
    for (int i = total - 1; i >= 0; --i)
        work[static_cast<size_t>(i)] =
            sections.process(work[static_cast<size_t>(i)]);

    for (int i = 0; i < count; ++i)
        output[static_cast<size_t>(i)] =
            static_cast<float>(work[static_cast<size_t>(pad + i)]);
}

struct Span
{
    int start = 0;
    int end = 0; // exclusivo
};

std::vector<Span> findEditedSpans(const juce::AudioBuffer<float> &processed,
                                  const juce::AudioBuffer<float> &original,
                                  int maxGapSamples)
{
    const int samples = processed.getNumSamples();
    const int channels = processed.getNumChannels();
    const int originalSamples = original.getNumSamples();
    const int originalChannels = original.getNumChannels();

    std::vector<std::uint8_t> active(static_cast<size_t>(samples), 0);
    if (channels > 0 && originalChannels > 0)
    {
        for (int i = 0; i < samples; ++i)
        {
            bool differs = i >= originalSamples;
            for (int ch = 0; ch < channels && !differs; ++ch)
            {
                const int sourceCh = std::min(ch, originalChannels - 1);
                const double delta =
                    static_cast<double>(processed.getSample(ch, i)) -
                    static_cast<double>(original.getSample(sourceCh, i));
                if (std::abs(delta) > kDifferenceEpsilon)
                    differs = true;
            }
            active[static_cast<size_t>(i)] = differs ? 1 : 0;
        }
    }

    std::vector<Span> spans;
    int index = 0;
    while (index < samples)
    {
        if (active[static_cast<size_t>(index)] == 0)
        {
            ++index;
            continue;
        }
        Span span{index, index + 1};
        ++index;
        while (index < samples)
        {
            if (active[static_cast<size_t>(index)] != 0)
            {
                span.end = index + 1;
                ++index;
                continue;
            }
            int gapEnd = index;
            while (gapEnd < samples && active[static_cast<size_t>(gapEnd)] == 0)
                ++gapEnd;
            if (gapEnd < samples && gapEnd - index <= maxGapSamples)
            {
                span.end = gapEnd + 1;
                index = gapEnd + 1;
                continue;
            }
            break;
        }
        spans.push_back(span);
        index = std::max(index, span.end);
    }
    return spans;
}

struct ChannelSubbands
{
    std::vector<float> lowProcessed;
    std::vector<float> lowOriginal;
    std::vector<float> added;
};

void computeSubbands(const juce::AudioBuffer<float> &processed,
                     const juce::AudioBuffer<float> &original,
                     int channel, int start, int count, double sampleRate,
                     ChannelSubbands &out)
{
    const int originalChannels = original.getNumChannels();
    const int originalSamples = original.getNumSamples();
    std::vector<float> proc(static_cast<size_t>(count), 0.0f);
    std::vector<float> orig(static_cast<size_t>(count), 0.0f);
    const int sourceCh = originalChannels > 0
                             ? std::min(channel, originalChannels - 1)
                             : -1;
    for (int i = 0; i < count; ++i)
    {
        proc[static_cast<size_t>(i)] = processed.getSample(channel, start + i);
        if (sourceCh >= 0 && start + i < originalSamples)
            orig[static_cast<size_t>(i)] = original.getSample(sourceCh, start + i);
    }

    std::vector<float> highProcessed;
    std::vector<float> highOriginal;
    zeroPhaseHighPass(proc.data(), count, sampleRate, highProcessed);
    zeroPhaseHighPass(orig.data(), count, sampleRate, highOriginal);

    out.lowProcessed.resize(static_cast<size_t>(count));
    out.lowOriginal.resize(static_cast<size_t>(count));
    out.added.resize(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        const float lowProc = proc[static_cast<size_t>(i)] - highProcessed[static_cast<size_t>(i)];
        const float lowOrig = orig[static_cast<size_t>(i)] - highOriginal[static_cast<size_t>(i)];
        out.lowProcessed[static_cast<size_t>(i)] = lowProc;
        out.lowOriginal[static_cast<size_t>(i)] = lowOrig;
        out.added[static_cast<size_t>(i)] = lowProc - lowOrig;
    }
}

void addSquaredToWindows(const std::vector<float> &values, int window,
                         int hop, std::vector<double> &energies)
{
    const int count = static_cast<int>(values.size());
    std::vector<double> prefix(static_cast<size_t>(count + 1), 0.0);
    for (int i = 0; i < count; ++i)
    {
        const double v = static_cast<double>(values[static_cast<size_t>(i)]);
        prefix[static_cast<size_t>(i + 1)] = prefix[static_cast<size_t>(i)] + v * v;
    }
    const int starts = std::max(1, count <= window ? 1 : (count - window) / hop + 1);
    for (int w = 0; w < starts && w < static_cast<int>(energies.size()); ++w)
    {
        const int first = w * hop;
        const int last = std::min(count, first + window);
        energies[static_cast<size_t>(w)] +=
            prefix[static_cast<size_t>(last)] - prefix[static_cast<size_t>(first)];
    }
}

bool spanHasSubsonicExcess(const juce::AudioBuffer<float> &processed,
                           const juce::AudioBuffer<float> &original,
                           const Span &span, double sampleRate)
{
    const int count = span.end - span.start;
    if (count <= 0 || processed.getNumChannels() <= 0)
        return false;

    const int window = std::clamp(
        static_cast<int>(std::lround(sampleRate * kDetectWindowSeconds)),
        64, count);
    const int hop = std::max(1, window / 2);
    const int windowCount =
        count <= window ? 1 : (count - window) / hop + 1;

    std::vector<double> procEnergy(static_cast<size_t>(windowCount), 0.0);
    std::vector<double> origEnergy(static_cast<size_t>(windowCount), 0.0);
    std::vector<double> addedEnergy(static_cast<size_t>(windowCount), 0.0);

    ChannelSubbands bands;
    for (int ch = 0; ch < processed.getNumChannels(); ++ch)
    {
        computeSubbands(processed, original, ch, span.start, count,
                        sampleRate, bands);
        addSquaredToWindows(bands.lowProcessed, window, hop, procEnergy);
        addSquaredToWindows(bands.lowOriginal, window, hop, origEnergy);
        addSquaredToWindows(bands.added, window, hop, addedEnergy);
    }

    const int channels = processed.getNumChannels();
    const int requiredWindows = count < 2 * window ? 1 : kMinTriggerWindows;
    int qualifying = 0;
    for (int w = 0; w < windowCount; ++w)
    {
        const int first = w * hop;
        const int last = std::min(count, first + window);
        const double samples =
            static_cast<double>(std::max(1, last - first) * channels);
        const double rmsProc = std::sqrt(procEnergy[static_cast<size_t>(w)] / samples);
        const double rmsOrig = std::sqrt(origEnergy[static_cast<size_t>(w)] / samples);
        const double rmsAdded = std::sqrt(addedEnergy[static_cast<size_t>(w)] / samples);
        // Exceso real de energia subsonica, no solo un desfase en graves que
        // ya estaban en la fuente. rmsAdded evita activar por una simple
        // diferencia de fase con el mismo nivel.
        const bool excess = rmsProc > kMinLowAmplitude &&
                            rmsProc > rmsOrig * kExcessThreshold &&
                            rmsAdded > kMinLowAmplitude;
        if (excess)
            ++qualifying;
    }
    return qualifying >= requiredWindows;
}

} // namespace

Result protect(const juce::AudioBuffer<float> &processed,
               const juce::AudioBuffer<float> &original,
               double sampleRate)
{
    Result result;
    result.audio.makeCopyOf(processed);
    if (processed.getNumSamples() <= 0 || processed.getNumChannels() <= 0 ||
        original.getNumSamples() <= 0 || original.getNumChannels() <= 0 ||
        !(sampleRate > 0.0))
        return result;

    const int maxGap = std::max(1, static_cast<int>(std::lround(sampleRate * kMaxGapSeconds)));
    const auto spans = findEditedSpans(processed, original, maxGap);
    if (spans.empty())
        return result;

    ChannelSubbands bands;
    for (const auto &span : spans)
    {
        if (!spanHasSubsonicExcess(processed, original, span, sampleRate))
            continue;

        const int count = span.end - span.start;
        const int ramp = std::min(
            static_cast<int>(std::lround(sampleRate * kEdgeRampSeconds)),
            std::max(1, count / 4));

        for (int ch = 0; ch < processed.getNumChannels(); ++ch)
        {
            computeSubbands(processed, original, ch, span.start, count,
                            sampleRate, bands);
            auto *destination = result.audio.getWritePointer(ch, span.start);
            for (int i = 0; i < count; ++i)
            {
                double weight = 1.0;
                if (ramp > 0)
                {
                    const double fromStart =
                        static_cast<double>(i) / static_cast<double>(ramp);
                    const double fromEnd =
                        static_cast<double>(count - 1 - i) /
                        static_cast<double>(ramp);
                    const double t = std::clamp(std::min(fromStart, fromEnd), 0.0, 1.0);
                    weight = t * t * (3.0 - 2.0 * t);
                }
                destination[i] = static_cast<float>(
                    static_cast<double>(processed.getSample(ch, span.start + i)) -
                    weight * static_cast<double>(bands.added[static_cast<size_t>(i)]));
            }
        }
        result.applied = true;
        ++result.cleanedSpans;
    }

    return result;
}

Result cleanLegacy(const juce::AudioBuffer<float> &processed,
                   double sampleRate)
{
    Result result;
    result.audio.makeCopyOf(processed);
    const int samples = processed.getNumSamples();
    const int channels = processed.getNumChannels();
    if (samples <= 0 || channels <= 0 || !(sampleRate > 0.0))
        return result;

    const int edge = std::min(samples / 4, static_cast<int>(std::lround(sampleRate * 0.100)));
    const int measured = std::max(0, samples - 2 * edge);
    std::vector<float> source(static_cast<size_t>(samples));
    std::vector<float> high(static_cast<size_t>(samples));
    std::vector<std::vector<float>> cleaned(static_cast<size_t>(channels));
    double lowEnergy = 0.0;
    for (int ch = 0; ch < channels; ++ch)
    {
        const auto *input = processed.getReadPointer(ch);
        for (int i = 0; i < samples; ++i)
            source[static_cast<size_t>(i)] = input[i];
        zeroPhaseHighPass(source.data(), samples, sampleRate, high);
        cleaned[static_cast<size_t>(ch)].resize(static_cast<size_t>(samples));
        for (int i = 0; i < samples; ++i)
        {
            const double low =
                static_cast<double>(input[i]) - static_cast<double>(high[static_cast<size_t>(i)]);
            if (i >= edge && i < samples - edge)
                lowEnergy += low * low;
            cleaned[static_cast<size_t>(ch)][static_cast<size_t>(i)] =
                high[static_cast<size_t>(i)];
        }
    }

    const double rms =
        measured > 0
            ? std::sqrt(lowEnergy /
                        (static_cast<double>(measured) * channels))
            : 0.0;
    if (rms <= kMinLowAmplitude)
        return result;

    for (int ch = 0; ch < channels; ++ch)
    {
        auto *destination = result.audio.getWritePointer(ch);
        const auto &values = cleaned[static_cast<size_t>(ch)];
        for (int i = 0; i < samples; ++i)
            destination[i] = values[static_cast<size_t>(i)];
    }
    result.applied = true;
    result.cleanedSpans = 1;
    return result;
}

} // namespace lowEndGuard
