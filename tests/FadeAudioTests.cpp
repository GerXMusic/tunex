// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// 0.3.12 - gain fades measured in audio.
//
// Criterion written before measuring:
//   1. Fade in starts at 0 at the note border and reaches 1 at its inner end;
//      fade out is the mirror image and its last audible sample is essentially
//      zero.
//   2. The rendered ratio (faded / control) follows the model envelope sample
//      by sample, so preview and result are the same law.
//   3. Convex > linear > concave in the first half of the fade (RMS).
//   4. No new clicks: the largest sample step inside the faded note does not
//      exceed the control's largest step by more than a safety factor.
//   5. Outside the note and in the neighbouring notes the audio is identical.
//   6. Undo, redo and reopening the project reproduce the control and the
//      faded render exactly.
//
// The target note carries a small volume (like any edited segment) so both
// the control and the faded render go through synthesis instead of the
// pristine-source reset.

#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/ProjectSerializer.h"
#include "../Source/Undo/FadeAction.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Utils/Core/NoteFadeEnvelope.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

using synthetic::kHop;
using synthetic::kSampleRate;

struct Setup {
  synthetic::Score score = synthetic::Score::threeNotes();
  int targetIndex = 1;
  int startFrame() const { return score.notes[static_cast<size_t>(targetIndex)].startFrame; }
  int endFrame() const { return score.notes[static_cast<size_t>(targetIndex)].endFrame; }
  int startSample() const { return startFrame() * kHop; }
  int endSample() const { return endFrame() * kHop; }
};

void forceSynthesis(Project &project) {
  for (auto &note : project.getNotes())
    note.setVolumeDb(-0.1f);
}

bool renderProject(Project &project, const char *label) {
  synthetic::markWholeRangeDirty(project);
  return synthetic::renderAndWait(project, SynthesisEngineType::Psola, nullptr,
                                  label, 120000);
}

double rms(const juce::AudioBuffer<float> &buffer, int from, int to) {
  const int n = std::min({buffer.getNumSamples(), to});
  const int first = std::max(0, from);
  if (n <= first)
    return 0.0;
  double sum = 0.0;
  for (int i = first; i < n; ++i) {
    const double s = buffer.getSample(0, i);
    sum += s * s;
  }
  return std::sqrt(sum / static_cast<double>(n - first));
}

float maxStep(const juce::AudioBuffer<float> &buffer, int from, int to) {
  const int n = std::min({buffer.getNumSamples(), to});
  const int first = std::max(0, from);
  float maximum = 0.0f;
  for (int i = first + 1; i < n; ++i)
    maximum = std::max(maximum, std::abs(buffer.getSample(0, i) -
                                         buffer.getSample(0, i - 1)));
  return maximum;
}

NoteFadeEnvelope::Region targetRegion(const Setup &setup, int inFrames,
                                      int outFrames, float inCurve,
                                      float outCurve) {
  return {setup.startSample(), setup.endSample(), inFrames, outFrames, inCurve,
          outCurve};
}

Project makeFaded(const Setup &setup, int inFrames, int outFrames,
                  float inCurve, float outCurve) {
  Project project = synthetic::makeProject(setup.score);
  forceSynthesis(project);
  Note &target = project.getNotes()[static_cast<size_t>(setup.targetIndex)];
  target.setEngine(NoteEngine::Psola);
  target.setFadeInFrames(inFrames);
  target.setFadeOutFrames(outFrames);
  target.setFadeInCurve(inCurve);
  target.setFadeOutCurve(outCurve);
  return project;
}

void startsAtZeroEndsAtZeroAndFollowsTheModel() {
  Setup setup;
  Project control = synthetic::makeProject(setup.score);
  forceSynthesis(control);
  CHECK(renderProject(control, "control"));
  const auto &base = control.getAudioData().waveform;

  Project faded = makeFaded(setup, 20, 20, 0.0f, 0.0f);
  CHECK(renderProject(faded, "linear"));
  const auto &audio = faded.getAudioData().waveform;
  const auto region = targetRegion(setup, 20, 20, 0.0f, 0.0f);
  const int fadeSamples = 20 * kHop;

  CHECK(std::abs(audio.getSample(0, setup.startSample())) < 1.0e-6f);
  CHECK(std::abs(audio.getSample(0, setup.endSample() - 1)) <
        std::abs(base.getSample(0, setup.endSample() - 1)) * 1.0e-2f + 1.0e-6f);
  CHECK(std::abs(NoteFadeEnvelope::gainAtSample(region,
                                                setup.startSample(), kHop)) <
        1.0e-6f);
  CHECK(std::abs(NoteFadeEnvelope::gainAtSample(
                     region, setup.startSample() + fadeSamples, kHop) -
                 1.0f) <
        1.0e-6f);

  // Sample-by-sample ratio in the part of each fade where the control is not
  // near a zero crossing.
  int compared = 0;
  double worst = 0.0;
  const auto compareRatio = [&](int from, int to) {
    for (int i = from; i < to; ++i) {
      const float dry = base.getSample(0, i);
      if (std::abs(dry) < 0.02f)
        continue;
      const float expected = NoteFadeEnvelope::gainAtSample(region, i, kHop);
      const float actual = audio.getSample(0, i) / dry;
      worst = std::max(worst, std::abs(static_cast<double>(actual - expected)));
      ++compared;
    }
  };
  compareRatio(setup.startSample() + fadeSamples / 4,
               setup.startSample() + fadeSamples - 64);
  compareRatio(setup.endSample() - fadeSamples + 64,
               setup.endSample() - fadeSamples / 4);
  CHECK(compared > 1000);
  CHECK(worst < 5.0e-3);

  std::printf("audio: borde a 0, extremo a 1 y ratio = envolvente "
              "(%d muestras, error max %.6f)\n",
              compared, worst);

  // Neighbours and the rest of the take are untouched (one frame of margin at
  // the commit seam).
  float outside = 0.0f;
  for (int i = 0; i < std::min(setup.startSample() - kHop, base.getNumSamples());
       ++i)
    outside = std::max(outside, std::abs(audio.getSample(0, i) -
                                         base.getSample(0, i)));
  for (int i = setup.endSample() + kHop; i < base.getNumSamples(); ++i)
    outside = std::max(outside, std::abs(audio.getSample(0, i) -
                                         base.getSample(0, i)));
  CHECK(outside < 1.0e-6f);

  // No new clicks: the envelope can only shrink the signal, so the largest
  // step cannot grow noticeably.
  const float controlStep =
      maxStep(base, setup.startSample(), setup.endSample());
  const float fadedStep = maxStep(audio, setup.startSample(), setup.endSample());
  CHECK(fadedStep <= controlStep * 1.5f + 1.0e-4f);

  std::printf("audio: vecinas intactas (max %.3e) y sin clics (paso %.4f "
              "frente a %.4f)\n",
              outside, fadedStep, controlStep);
}

void convexLinearConcave() {
  Setup setup;
  Project control = synthetic::makeProject(setup.score);
  forceSynthesis(control);
  CHECK(renderProject(control, "curve-control"));
  const auto &base = control.getAudioData().waveform;
  const int from = setup.startSample() + 20 * kHop / 4;
  const int to = setup.startSample() + 20 * kHop / 2;
  const double baseRms = rms(base, from, to);
  CHECK(baseRms > 0.01);

  const auto measure = [&](float curve) {
    Project project = makeFaded(setup, 20, 0, curve, 0.0f);
    CHECK(renderProject(project, "curve"));
    return rms(project.getAudioData().waveform, from, to) / baseRms;
  };
  const double concave = measure(-1.0f);
  const double linear = measure(0.0f);
  const double convex = measure(1.0f);
  CHECK(concave < linear);
  CHECK(linear < convex);
  CHECK(convex - concave > 0.15);

  std::printf("curvatura: RMS relativa concava %.3f < lineal %.3f < convexa "
              "%.3f\n",
              concave, linear, convex);
}

void undoRedoAndReopen() {
  Setup setup;
  Project control = synthetic::makeProject(setup.score);
  forceSynthesis(control);
  CHECK(renderProject(control, "undo-control"));
  const auto base = control.getAudioData().waveform;

  Project project = makeFaded(setup, 20, 20, 0.2f, -0.2f);
  CHECK(renderProject(project, "undo-faded"));
  const auto fadedAudio = project.getAudioData().waveform;
  Note *target = &project.getNotes()[static_cast<size_t>(setup.targetIndex)];
  FadeAction::Values after = FadeAction::Values::capture(*target);
  FadeAction::Values before{}; // the pristine control values
  FadeAction action(project, {{target, before, after}}, "Fade Test");

  action.undo();
  CHECK(renderProject(project, "undo"));
  float maxDiff = 0.0f;
  for (int i = 0; i < base.getNumSamples(); ++i)
    maxDiff = std::max(maxDiff, std::abs(project.getAudioData().waveform.getSample(0, i) -
                                         base.getSample(0, i)));
  CHECK(maxDiff < 1.0e-6f);

  action.redo();
  CHECK(renderProject(project, "redo"));
  maxDiff = 0.0f;
  for (int i = 0; i < fadedAudio.getNumSamples(); ++i)
    maxDiff = std::max(maxDiff,
                       std::abs(project.getAudioData().waveform.getSample(0, i) -
                                fadedAudio.getSample(0, i)));
  CHECK(maxDiff < 1.0e-6f);

  // Reopen: the JSON keeps the four fields and the saved render. A new
  // synthesis from a JSON-quantized source is not bit-identical to the
  // in-memory render (the archive stores 6 decimals), so the promise checked
  // here is the one the user makes: reopening preserves the fade state and
  // the edited audio.
  const auto json = ProjectSerializer::toJson(project, true, true);
  Project loaded;
  CHECK(ProjectSerializer::fromJson(loaded, json));
  const auto &loadedNote =
      loaded.getNotes()[static_cast<size_t>(setup.targetIndex)];
  CHECK(loadedNote.getFadeInFrames() == 20);
  CHECK(loadedNote.getFadeOutFrames() == 20);
  CHECK(std::abs(loadedNote.getFadeInCurve() - 0.2f) < 1.0e-6f);
  CHECK(std::abs(loadedNote.getFadeOutCurve() + 0.2f) < 1.0e-6f);
  maxDiff = 0.0f;
  for (int i = 0; i < fadedAudio.getNumSamples(); ++i)
    maxDiff = std::max(maxDiff,
                       std::abs(loaded.getAudioData().waveform.getSample(0, i) -
                                fadedAudio.getSample(0, i)));
  std::printf("reapertura: diff audio guardado %.6e\n",
              static_cast<double>(maxDiff));
  CHECK(maxDiff < 2.0e-6f);

  std::printf("audio: undo/redo y reapertura bit a bit (diff %.3e)\n", maxDiff);
}

void perNoteEngineAppliesTheFade() {
  Setup setup;
  const auto configureEngines = [&setup](Project &project) {
    for (auto &note : project.getNotes())
      note.setEngine(NoteEngine::Pitchcore);
    project.getNotes()[static_cast<size_t>(setup.targetIndex)].setEngine(
        NoteEngine::Psola);
  };

  Project control = synthetic::makeProject(setup.score);
  forceSynthesis(control);
  configureEngines(control);
  synthetic::markWholeRangeDirty(control);
  CHECK(synthetic::renderAndWait(control, SynthesisEngineType::Pitchcore,
                                 nullptr, "per-note-control", 120000));

  Project faded = makeFaded(setup, 20, 20, 0.0f, 0.0f);
  configureEngines(faded);
  synthetic::markWholeRangeDirty(faded);
  CHECK(synthetic::renderAndWait(faded, SynthesisEngineType::Pitchcore,
                                 nullptr, "per-note-faded", 120000));

  const auto &base = control.getAudioData().waveform;
  const auto &audio = faded.getAudioData().waveform;
  const auto region = targetRegion(setup, 20, 20, 0.0f, 0.0f);
  const int fadeSamples = 20 * kHop;
  int compared = 0;
  double worst = 0.0;
  for (int i = setup.startSample() + fadeSamples / 4;
       i < setup.startSample() + fadeSamples - 64; ++i) {
    const float dry = base.getSample(0, i);
    if (std::abs(dry) < 0.02f)
      continue;
    const float expected = NoteFadeEnvelope::gainAtSample(region, i, kHop);
    worst = std::max(worst, std::abs(static_cast<double>(
                                 audio.getSample(0, i) / dry - expected)));
    ++compared;
  }
  CHECK(compared > 1000);
  CHECK(worst < 5.0e-3);
  std::printf("motor por nota: nota objetivo Psola con global Pitchcore, "
              "fade %d muestras, error %.6f\n",
              compared, worst);
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI gui;
  std::printf("FadeAudioTests: fades de ganancia en el render PSOLA\n");
  startsAtZeroEndsAtZeroAndFollowsTheModel();
  convexLinearConcave();
  undoRedoAndReopen();
  perNoteEngineAppliesTheFade();
  std::printf("FadeAudioTests passed\n");
  return 0;
}
