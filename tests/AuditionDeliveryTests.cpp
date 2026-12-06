// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.1 (V1) - audition delivery.
//
// Criterion fixed before measuring:
//   1. A newly published audition starts at its first sample; only a drag
//      rendering replaced by another drag rendering keeps the repetition cursor.
//   2. The piano key is a dry, phase-continuous tone: tuning follows the active
//      reference, the amplitude does not pulse once per loop, and a 2.5 s hold
//      has no discontinuity at the wrap.
//   3. The release is short (about 5 ms).

#include "../Source/Audio/AuditionPublication.h"
#include "TestAssert.h"
#include <cmath>
#include <iostream>
#include <vector>

namespace
{
double measuredFrequency(const std::vector<float> &samples, double sampleRate,
                         int start, int end)
{
    std::vector<double> crossings;
    for (int i = start + 1; i < end; ++i)
    {
        const float previous = samples[static_cast<size_t>(i - 1)];
        const float current = samples[static_cast<size_t>(i)];
        if (previous <= 0.0f && current > 0.0f)
            crossings.push_back((static_cast<double>(i - 1) +
                                 static_cast<double>(-previous) /
                                     static_cast<double>(current - previous)) /
                                sampleRate);
    }
    if (crossings.size() < 2)
        return 0.0;
    return static_cast<double>(crossings.size() - 1) /
           (crossings.back() - crossings.front());
}

// 0.4.1: the piano key repeats the whole integer-cycle buffer from its start
// (no crossfade), so the phase at the wrap is the natural continuation.
std::vector<float> hardWrapLoop(const juce::AudioBuffer<float> &tone,
                                int totalSamples)
{
    const int length = tone.getNumSamples();
    std::vector<float> output;
    output.reserve(static_cast<size_t>(totalSamples));
    for (int i = 0; i < totalSamples; ++i)
        output.push_back(tone.getSample(0, i % length));
    return output;
}

// The 0.4.0 key: 1 s of sine with 256-sample raised edges at BOTH ends, looped
// seamlessly. Its amplitude dips once per loop, which is the defect V1 fixes.
juce::AudioBuffer<float> legacyKeyTone(double frequency, double sampleRate)
{
    const int samples = juce::roundToInt(sampleRate);
    constexpr int fadeSamples = 256;
    juce::AudioBuffer<float> tone(1, samples);
    for (int sample = 0; sample < samples; ++sample)
    {
        const float fadeIn = juce::jmin(1.0f, static_cast<float>(sample) / fadeSamples);
        const float fadeOut =
            juce::jmin(1.0f, static_cast<float>(samples - 1 - sample) / fadeSamples);
        tone.setSample(0, sample,
                       0.18f * fadeIn * fadeOut *
                           static_cast<float>(std::sin(
                               juce::MathConstants<double>::twoPi * frequency *
                               static_cast<double>(sample) / sampleRate)));
    }
    return tone;
}

double windowRms(const std::vector<float> &samples, int start, int length)
{
    double sum = 0.0;
    for (int i = 0; i < length; ++i)
    {
        const double value = samples[static_cast<size_t>(start + i)];
        sum += value * value;
    }
    return std::sqrt(sum / static_cast<double>(length));
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    std::cout << "audition delivery\n";

    // ---- Hand-off cursor ----
    {
        using K = AuditionKind;
        CHECK(auditionStartCursor(K::DraggedSegment, K::DraggedSegment, 5000, 10000, 20000) ==
              10000);
        CHECK(auditionStartCursor(K::DraggedSegment, K::PianoKey, 5000, 10000, 20000) == 0);
        CHECK(auditionStartCursor(K::PianoKey, K::DraggedSegment, 5000, 10000, 20000) == 0);
        CHECK(auditionStartCursor(K::DraggedSegment, K::NoteSelection, 5000, 10000, 20000) == 0);
        CHECK(auditionStartCursor(K::NoteSelection, K::NoteSelection, 5000, 10000, 20000) == 0);
        CHECK(auditionStartCursor(K::None, K::DraggedSegment, 5000, 10000, 20000) == 0);
        CHECK(auditionStartCursor(K::DraggedSegment, K::DraggedSegment, 5000, 0, 20000) == 0);
    }

    // ---- Dry, phase-continuous tone at both rates ----
    for (double sampleRate : {44100.0, 48000.0})
    {
        for (int referenceHz : {440, 442, 427})
        {
            const double frequency =
                static_cast<double>(referenceHz) *
                std::pow(2.0, (69 - 69) / 12.0); // A4
            const int samples =
                dryToneLengthSamples(frequency, sampleRate, 1.0);
            juce::AudioBuffer<float> tone(1, samples);
            writeDryTone(tone, frequency, sampleRate, 0.18f);

            const auto looped = hardWrapLoop(tone, static_cast<int>(2.5 * sampleRate));
            const double measured = measuredFrequency(
                looped, sampleRate, static_cast<int>(0.2 * sampleRate),
                static_cast<int>(2.4 * sampleRate));
            CHECK(std::abs(measured - frequency) < 0.2);

            // Steady amplitude: every 50 ms window has the same RMS once the
            // first block has attacked.
            const int window = static_cast<int>(0.05 * sampleRate);
            double minimum = 1.0e9, maximum = 0.0;
            for (int start = static_cast<int>(0.1 * sampleRate);
                 start + window < looped.size(); start += window)
            {
                const double rms = windowRms(looped, start, window);
                minimum = std::min(minimum, rms);
                maximum = std::max(maximum, rms);
            }
            CHECK(maximum > 0.0 && minimum / maximum > 0.99);

            // No step larger than a normal sample-to-sample slope at the wrap:
            // an integer number of cycles keeps the phase continuous.
            double maximumStep = 0.0;
            for (size_t i = 1; i < looped.size(); ++i)
                maximumStep = std::max(
                    maximumStep,
                    std::abs(static_cast<double>(looped[i] - looped[i - 1])));
            const double expectedStep =
                0.18 * juce::MathConstants<double>::twoPi * frequency / sampleRate;
            CHECK(maximumStep < expectedStep * 2.0);
        }
    }

    // ---- Control: the 0.4.0 tone really pulsed per loop ----
    {
        const double sampleRate = 44100.0;
        const auto legacy = legacyKeyTone(440.0, sampleRate);
        const auto looped = hardWrapLoop(legacy, static_cast<int>(2.5 * sampleRate));
        const int window = static_cast<int>(0.005 * sampleRate);
        double minimum = 1.0e9, maximum = 0.0;
        for (int start = static_cast<int>(0.5 * sampleRate);
             start + window < looped.size(); start += window)
        {
            const double rms = windowRms(looped, start, window);
            minimum = std::min(minimum, rms);
            maximum = std::max(maximum, rms);
        }
        // The rim of every repetition is much quieter: this is the defect the
        // new tone removes. If this ever stops being true the new steady
        // criterion above is not measuring what it claims.
        CHECK(maximum > 0.0 && minimum / maximum < 0.9);
    }

    // ---- L/R mapping of the fragment ----
    {
        CHECK(auditionSourceChannelForOutput(1, 0) == 0);
        CHECK(auditionSourceChannelForOutput(1, 1) == 0);
        CHECK(auditionSourceChannelForOutput(2, 0) == 0);
        CHECK(auditionSourceChannelForOutput(2, 1) == 1);
        CHECK(auditionSourceChannelForOutput(3, 2) == 2);
        juce::AudioBuffer<float> mono(1, 4);
        mono.setSample(0, 0, 0.25f);
        for (int ch : {0, 1})
            CHECK(mono.getSample(auditionSourceChannelForOutput(1, ch), 0) ==
                  0.25f);
        juce::AudioBuffer<float> stereo(2, 4);
        stereo.setSample(0, 0, 0.3f);
        stereo.setSample(1, 0, 0.1f);
        CHECK(stereo.getSample(auditionSourceChannelForOutput(2, 0), 0) ==
              0.3f);
        CHECK(stereo.getSample(auditionSourceChannelForOutput(2, 1), 0) ==
              0.1f);
    }

    // ---- Short release ----
    {
        CHECK(auditionReleaseSamples(44100.0) ==
              static_cast<int>(std::round(0.005 * 44100.0)));
        CHECK(auditionReleaseSamples(48000.0) ==
              static_cast<int>(std::round(0.005 * 48000.0)));
        CHECK(auditionReleaseSamples(0.0) > 0);
    }

    std::cout << "AuditionDeliveryTests: ok\n";
    return 0;
}
