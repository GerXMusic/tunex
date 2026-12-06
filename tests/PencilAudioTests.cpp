// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.4.0 (V6) - the pencil measured in audio, against a control.
//
// Criterion fixed in D-444 before measuring: for a sustained voiced synthetic
// correction the median |target - observed| in cents must be strictly lower
// than the control on the painted span, and the seams must not gain new zero
// runs. Short fall, drawn vibrato and a cross-note pass are recorded with the
// same control.

#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Project.h"
#include "../Source/Utils/Core/Constants.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
using synthetic::kHop;
using synthetic::kSampleRate;

Project makeScore(const synthetic::Score &score)
{
    Project project = synthetic::makeProject(score);
    // Any edited segment goes through synthesis instead of the pristine reset.
    for (auto &note : project.getNotes())
        note.setVolumeDb(-0.1f);
    return project;
}

bool render(Project &project, SynthesisEngineType engine, const char *label)
{
    synthetic::markWholeRangeDirty(project);
    return synthetic::renderAndWait(project, engine, nullptr, label, 120000);
}

// Autocorrelation F0 over a short window inside the note. Good enough for the
// deterministic three-partial signal used by the synthetic harness.
double estimateF0(const juce::AudioBuffer<float> &buffer, int sample, int window)
{
    const int n = buffer.getNumSamples();
    const int first = juce::jlimit(0, std::max(0, n - window - 1), sample);
    const int last = std::min(n, first + window);
    if (last - first < 64)
        return 0.0;
    const int minLag = static_cast<int>(kSampleRate / 1200.0);
    const int maxLag = static_cast<int>(kSampleRate / 60.0);
    const int count = maxLag - minLag + 1;
    std::vector<double> values(static_cast<size_t>(std::max(0, count)), 0.0);
    double best = -1.0;
    for (int lag = minLag; lag <= maxLag && first + lag < last; ++lag)
    {
        double correlation = 0.0;
        double energyA = 0.0;
        double energyB = 0.0;
        for (int i = first; i + lag < last; ++i)
        {
            const double a = buffer.getSample(0, i);
            const double b = buffer.getSample(0, i + lag);
            correlation += a * b;
            energyA += a * a;
            energyB += b * b;
        }
        const double denominator = std::sqrt(energyA * energyB);
        if (denominator <= 0.0)
            continue;
        values[static_cast<size_t>(lag - minLag)] = correlation / denominator;
        best = std::max(best, correlation / denominator);
    }
    if (best <= 0.0)
        return 0.0;

    // Prefer the SHORTEST strong period: exact multiples of the period also
    // score ~1.0, which would report the octave or the twelfth below.
    int chosen = -1;
    for (int lag = minLag + 1; lag < maxLag; ++lag)
    {
        const double value = values[static_cast<size_t>(lag - minLag)];
        const double previous = values[static_cast<size_t>(lag - 1 - minLag)];
        const double next = values[static_cast<size_t>(lag + 1 - minLag)];
        if (value >= 0.9 * best && value >= previous && value >= next)
        {
            chosen = lag;
            break;
        }
    }
    if (chosen < 0)
        return 0.0;
    const double y0 = values[static_cast<size_t>(chosen - 1 - minLag)];
    const double y1 = values[static_cast<size_t>(chosen - minLag)];
    const double y2 = values[static_cast<size_t>(chosen + 1 - minLag)];
    const double denominator = y0 - 2.0 * y1 + y2;
    const double shift = std::abs(denominator) > 1.0e-12
                             ? 0.5 * (y0 - y2) / denominator
                             : 0.0;
    return static_cast<double>(kSampleRate) / (chosen + shift);
}

double centsBetween(double observed, double target)
{
    if (observed <= 0.0 || target <= 0.0)
        return 1.0e9;
    return 1200.0 * std::log2(observed / target);
}

double median(std::vector<double> values)
{
    if (values.empty())
        return 1.0e9;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

void paintSustained(Note &note, float offset)
{
    const int frames = note.getDurationFrames();
    note.setPencil(std::vector<float>(static_cast<size_t>(frames), offset),
                   std::vector<std::uint8_t>(static_cast<size_t>(frames), 1));
}

void paintRamp(Note &note, int first, int last, float from, float to)
{
    const int frames = note.getDurationFrames();
    std::vector<float> pitch(static_cast<size_t>(frames), 0.0f);
    std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 0);
    const int span = std::max(1, last - first);
    for (int i = first; i < last && i < frames; ++i)
    {
        pitch[static_cast<size_t>(i)] =
            from + (to - from) * static_cast<float>(i - first) /
                       static_cast<float>(span);
        mask[static_cast<size_t>(i)] = 1;
    }
    note.setPencil(std::move(pitch), std::move(mask));
}

void paintVibrato(Note &note, float depthCents)
{
    const int frames = note.getDurationFrames();
    std::vector<float> pitch(static_cast<size_t>(frames), 0.0f);
    std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 1);
    for (int i = 0; i < frames; ++i)
        pitch[static_cast<size_t>(i)] =
            depthCents / 100.0f *
            std::sin(juce::MathConstants<float>::twoPi *
                     static_cast<float>(i) / 40.0f);
    note.setPencil(std::move(pitch), std::move(mask));
}

// Sustained correction: the decisive comparison against the control.
void sustainedCorrection(SynthesisEngineType engine, const char *label)
{
    synthetic::Score score;
    score.totalFrames = 280;
    score.notes = {{40, 240, 60.0f}};

    Project control = makeScore(score);
    CHECK(render(control, engine, label));

    Project painted = makeScore(score);
    Note &note = painted.getNotes().front();
    paintSustained(note, 2.0f);
    PitchCurveProcessor::rebuildBaseFromNotes(painted);
    CHECK(render(painted, engine, label));

    const double targetHz = synthetic::midiHz(62.0f);
    std::vector<double> controlError;
    std::vector<double> paintedError;
    for (int frame = 60; frame < 220; frame += 2)
    {
        const int sample = frame * kHop;
        const double c = estimateF0(control.getAudioData().waveform, sample, 2048);
        const double p = estimateF0(painted.getAudioData().waveform, sample, 2048);
        controlError.push_back(std::abs(centsBetween(c, targetHz)));
        paintedError.push_back(std::abs(centsBetween(p, targetHz)));
    }
    const double controlMedian = median(controlError);
    const double paintedMedian = median(paintedError);
    std::printf("%s: control %.1f c, lapiz %.1f c (objetivo %.2f Hz, "
                "f0 entregada %.2f Hz)\n",
                label, controlMedian, paintedMedian, targetHz,
                painted.getAudioData().f0[120]);
    CHECK(paintedMedian < controlMedian);
    CHECK(paintedMedian < 25.0);
    CHECK(std::abs(painted.getAudioData().f0[120] - targetHz) < 0.5);
}

void shortFallAndVibrato()
{
    // Short falling correction on the middle note of the standard score.
    synthetic::Score score = synthetic::Score::threeNotes();
    Project painted = makeScore(score);
    Note &middle = painted.getNotes()[1];
    paintRamp(middle, middle.getDurationFrames() - 30,
              middle.getDurationFrames(), 0.0f, -2.0f);
    PitchCurveProcessor::rebuildBaseFromNotes(painted);
    CHECK(render(painted, SynthesisEngineType::Psola, "fall"));
    const int frame = middle.getStartFrame() + middle.getDurationFrames() - 10;
    const double target = synthetic::midiHz(58.0f + 2.0f * 0.33f);
    const double observed =
        estimateF0(painted.getAudioData().waveform, frame * kHop, 2048);
    std::printf("caida: objetivo ~%.2f Hz, observado %.2f Hz (%.1f c)\n",
                target, observed, centsBetween(observed, target));

    // Drawn vibrato: the control is flat, the pencil must move the audio.
    synthetic::Score flatScore;
    flatScore.totalFrames = 280;
    flatScore.notes = {{40, 240, 60.0f}};
    Project flat = makeScore(flatScore);
    CHECK(render(flat, SynthesisEngineType::Psola, "flat"));

    Project vibrato = makeScore(flatScore);
    paintVibrato(vibrato.getNotes().front(), 60.0f);
    PitchCurveProcessor::rebuildBaseFromNotes(vibrato);
    CHECK(render(vibrato, SynthesisEngineType::Psola, "vibrato"));

    double flatMin = 1.0e9;
    double flatMax = -1.0e9;
    double vibMin = 1.0e9;
    double vibMax = -1.0e9;
    for (int frame = 60; frame < 220; frame += 2)
    {
        const double center = synthetic::midiHz(60.0f);
        const double c = centsBetween(
            estimateF0(flat.getAudioData().waveform, frame * kHop, 2048), center);
        const double v = centsBetween(
            estimateF0(vibrato.getAudioData().waveform, frame * kHop, 2048), center);
        flatMin = std::min(flatMin, c);
        flatMax = std::max(flatMax, c);
        vibMin = std::min(vibMin, v);
        vibMax = std::max(vibMax, v);
    }
    std::printf("vibrato: control %.1f..%.1f c, lapiz %.1f..%.1f c\n",
                flatMin, flatMax, vibMin, vibMax);
    CHECK((vibMax - vibMin) > (flatMax - flatMin) + 40.0);
}

void crossNoteAndSeams()
{
    // Two tied notes of the same region: one pass crosses the join.
    synthetic::Score score;
    score.totalFrames = 260;
    score.notes = {{40, 140, 60.0f}, {140, 240, 60.0f}};

    Project control = makeScore(score);
    CHECK(render(control, SynthesisEngineType::Psola, "seam control"));

    Project painted = makeScore(score);
    // One continuous absolute ramp across the join (59.5 -> 60.5 st): the two
    // notes store different offsets, as a real gesture does.
    {
        auto &notes = painted.getNotes();
        const int totalStart = notes[0].getStartFrame();
        const int totalEnd = notes[1].getEndFrame();
        const int span = std::max(1, totalEnd - totalStart);
        for (auto &note : notes)
        {
            const int frames = note.getDurationFrames();
            std::vector<float> pitch(static_cast<size_t>(frames), 0.0f);
            std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 1);
            for (int local = 0; local < frames; ++local)
            {
                const int global = note.getStartFrame() + local;
                const float target =
                    59.5f + static_cast<float>(global - totalStart) /
                                static_cast<float>(span);
                pitch[static_cast<size_t>(local)] =
                    target - note.getRenderMidiNote();
            }
            note.setPencil(std::move(pitch), std::move(mask));
        }
    }
    PitchCurveProcessor::rebuildBaseFromNotes(painted);
    CHECK(render(painted, SynthesisEngineType::Psola, "seam"));

    auto zeroRuns = [](const juce::AudioBuffer<float> &buffer, int from,
                       int to)
    {
        int runs = 0;
        bool inside = false;
        for (int i = std::max(0, from); i < std::min(to, buffer.getNumSamples());
             ++i)
        {
            const bool zero = std::abs(buffer.getSample(0, i)) < 1.0e-6f;
            if (zero && !inside)
                ++runs;
            inside = zero;
        }
        return runs;
    };
    const int seamFrom = 138 * kHop;
    const int seamTo = 142 * kHop;
    const int controlRuns =
        zeroRuns(control.getAudioData().waveform, seamFrom, seamTo);
    const int paintedRuns =
        zeroRuns(painted.getAudioData().waveform, seamFrom, seamTo);
    std::printf("costura: rachas de ceros control %d, lapiz %d\n", controlRuns,
                paintedRuns);
    CHECK(paintedRuns <= controlRuns);
}
// Two different pitches joined by an active transition: one drawn ramp
// crosses the join and must beat the transition control around it.
void crossNoteTransition()
{
    synthetic::Score score;
    score.totalFrames = 300;
    score.notes = {{40, 140, 60.0f}, {140, 240, 64.0f}};
    auto expected = [](int global)
    {
        const float t = static_cast<float>(global - 100) / 80.0f;
        return 61.0f + 2.0f * juce::jlimit(0.0f, 1.0f, t);
    };

    Project control = makeScore(score);
    control.getNotes()[0].setTransitionOutMs(120);
    PitchCurveProcessor::rebuildBaseFromNotes(control);
    CHECK(render(control, SynthesisEngineType::Psola, "transition control"));

    Project painted = makeScore(score);
    painted.getNotes()[0].setTransitionOutMs(120);
    for (int index = 0; index < 2; ++index)
    {
        Note &note = painted.getNotes()[static_cast<size_t>(index)];
        const int frames = note.getDurationFrames();
        std::vector<float> pitch(static_cast<size_t>(frames), 0.0f);
        std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 0);
        for (int local = 0; local < frames; ++local)
        {
            const int global = note.getStartFrame() + local;
            if (global < 100 || global >= 180)
                continue;
            pitch[static_cast<size_t>(local)] =
                expected(global) - note.getRenderMidiNote();
            mask[static_cast<size_t>(local)] = 1;
        }
        note.setPencil(std::move(pitch), std::move(mask));
    }
    PitchCurveProcessor::rebuildBaseFromNotes(painted);
    CHECK(render(painted, SynthesisEngineType::Psola, "transition pencil"));

    // Outside the stroke the delivered F0 is bit-identical to the control.
    for (int frame = 0; frame < 220; frame += 7)
    {
        if (frame >= 100 && frame < 180)
            continue;
        CHECK(painted.getAudioData().f0[static_cast<size_t>(frame)] ==
              control.getAudioData().f0[static_cast<size_t>(frame)]);
    }

    std::vector<double> controlError;
    std::vector<double> paintedError;
    for (int frame = 104; frame < 176; frame += 2)
    {
        const int sample = frame * kHop;
        const double targetHz = synthetic::midiHz(expected(frame));
        const double c =
            estimateF0(control.getAudioData().waveform, sample, 2048);
        const double p =
            estimateF0(painted.getAudioData().waveform, sample, 2048);
        controlError.push_back(std::abs(centsBetween(c, targetHz)));
        paintedError.push_back(std::abs(centsBetween(p, targetHz)));
    }
    const double controlMedian = median(controlError);
    const double paintedMedian = median(paintedError);
    std::printf("transicion: control %.1f c, lapiz %.1f c en la union\n",
                controlMedian, paintedMedian);
    CHECK(paintedMedian < controlMedian);
    CHECK(paintedMedian < 25.0);

    auto zeroRuns = [](const juce::AudioBuffer<float> &buffer, int from, int to)
    {
        int runs = 0;
        bool inside = false;
        for (int i = std::max(0, from); i < std::min(to, buffer.getNumSamples());
             ++i)
        {
            const bool zero = std::abs(buffer.getSample(0, i)) < 1.0e-6f;
            if (zero && !inside)
                ++runs;
            inside = zero;
        }
        return runs;
    };
    const int seamFrom = 138 * kHop;
    const int seamTo = 142 * kHop;
    CHECK(zeroRuns(painted.getAudioData().waveform, seamFrom, seamTo) <=
          zeroRuns(control.getAudioData().waveform, seamFrom, seamTo));
}
// 0.4.3 (V2): the second note starts one frame before the first ends. Both
// sides of the shared frame carry the stroke, so the seam has no hole.
void overlapSeam()
{
    synthetic::Score score;
    score.totalFrames = 300;
    score.notes = {{40, 141, 60.0f}, {140, 240, 64.0f}};
    auto expected = [](int global)
    {
        const float t = static_cast<float>(global - 40) / 200.0f;
        return 60.0f + 4.0f * juce::jlimit(0.0f, 1.0f, t);
    };

    Project control = makeScore(score);
    CHECK(render(control, SynthesisEngineType::Psola, "overlap control"));

    Project painted = makeScore(score);
    for (auto &note : painted.getNotes())
    {
        const int frames = note.getDurationFrames();
        std::vector<float> pitch(static_cast<size_t>(frames), 0.0f);
        std::vector<std::uint8_t> mask(static_cast<size_t>(frames), 0);
        for (int local = 0; local < frames; ++local)
        {
            const int global = note.getStartFrame() + local;
            pitch[static_cast<size_t>(local)] =
                expected(global) - note.getRenderMidiNote();
            mask[static_cast<size_t>(local)] = 1;
        }
        note.setPencil(std::move(pitch), std::move(mask));
    }
    PitchCurveProcessor::rebuildBaseFromNotes(painted);
    CHECK(render(painted, SynthesisEngineType::Psola, "overlap seam"));

    std::vector<double> controlError;
    std::vector<double> paintedError;
    for (int frame = 132; frame < 148; ++frame)
    {
        const double targetHz = synthetic::midiHz(expected(frame));
        const double c =
            estimateF0(control.getAudioData().waveform, frame * kHop, 2048);
        const double p =
            estimateF0(painted.getAudioData().waveform, frame * kHop, 2048);
        controlError.push_back(std::abs(centsBetween(c, targetHz)));
        paintedError.push_back(std::abs(centsBetween(p, targetHz)));
    }
    std::printf("solape: control %.1f c, lapiz %.1f c en la union\n",
                median(controlError), median(paintedError));
    CHECK(median(paintedError) < median(controlError));
    CHECK(median(paintedError) < 30.0);

    auto zeroRuns = [](const juce::AudioBuffer<float> &buffer, int from, int to)
    {
        int runs = 0;
        bool inside = false;
        for (int i = std::max(0, from); i < std::min(to, buffer.getNumSamples());
             ++i)
        {
            const bool zero = std::abs(buffer.getSample(0, i)) < 1.0e-6f;
            if (zero && !inside)
                ++runs;
            inside = zero;
        }
        return runs;
    };
    const int seamFrom = 138 * kHop;
    const int seamTo = 142 * kHop;
    const int controlRuns =
        zeroRuns(control.getAudioData().waveform, seamFrom, seamTo);
    const int paintedRuns =
        zeroRuns(painted.getAudioData().waveform, seamFrom, seamTo);
    std::printf("solape: rachas de ceros control %d, lapiz %d\n", controlRuns,
                paintedRuns);
    CHECK(paintedRuns <= controlRuns);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    std::cout << "pencil audio\n";
    sustainedCorrection(SynthesisEngineType::Psola, "psola sostenida");
    sustainedCorrection(SynthesisEngineType::Pitchcore, "pitchcore sostenida");
    shortFallAndVibrato();
    crossNoteAndSeams();
    crossNoteTransition();
    overlapSeam();
    std::cout << "PencilAudioTests: ok\n";
    return 0;
}
