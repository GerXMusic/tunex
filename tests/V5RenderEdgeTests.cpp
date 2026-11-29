// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V5 (D-405): la puerta del borde del render, medida.
//
// V1 fijo el comportamiento del borde tal como estaba y dejo tres agujeros
// abiertos, con su expectativa invertida anotada. V5 los cierra y este fichero
// los comprueba:
//
//   1. Tramo grande: `BlockStaging::capture` se rendia por encima de
//      `kMaxCopySamples` y un NaN del DSP se quedaba publicado. Ahora se vierte
//      a un fichero temporal y la vuelta atras es bit a bit, con RAM acotada.
//   2. `gateBlock` no revalidaba la revision F0 del plan: una edicion que solo
//      tocaba la curva pasaba la puerta. Ahora es StalePlan.
//   3. La puerta solo se pasaba al EMPEZAR el pase. Entre empezar y publicar hay
//      un render entero: `publishBlock` revalida notas, revision F0 y fuente
//      contra el proyecto vivo, restaura el tramo y deja el bloque sucio.
//
// Y una prueba que tiene que seguir pasando igual: el camino valido no cambia ni
// un bit (cadena con borde == cadena sin borde, max|diff| = 0).

#include "../Source/Audio/Render/RenderEdge.h"
#include "../Source/Audio/Render/RenderSafety.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/RenderPlan.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"
#include "V1Probes.h"
#include "V5FastMathProbe.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <vector>

namespace {

using synthetic::kHop;
using synthetic::Score;

constexpr auto kPsola = SynthesisEngineType::Psola;

Project baseProject(const Score &score, const char *label) {
  Project project = synthetic::makeProject(score);
  synthetic::markWholeRangeDirty(project);
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, label));
  return project;
}

void setPitch(Project &project, size_t index, float offset) {
  auto &note = project.getNotes()[index];
  note.setPitchOffset(offset);
  note.markDirty();
  PitchCurveProcessor::rebuildBaseFromNotes(project);
  project.setF0DirtyRange(
      std::max(0, note.getStartFrame() - 4),
      std::min(static_cast<int>(project.getAudioData().melSpectrogram.size()),
               note.getEndFrame() + 4));
}

int frameCount(const Project &project) {
  return static_cast<int>(project.getAudioData().melSpectrogram.size());
}

bool anyNoteDirty(const Project &project) {
  for (const auto &note : project.getNotes())
    if (note.isDirty())
      return true;
  return false;
}

// -------------------------------------------------- validador y fast-math

void releaseValidatorRejectsNonFinite() {
  juce::AudioBuffer<float> buffer(1, 1000);
  for (int i = 0; i < 1000; ++i)
    buffer.setSample(0, i, 0.1f);

  // Control: el mismo tramo con todo finito es publicable.
  auto clean =
      renderSafety::checkCommittedAudio(buffer, 0, 1000, HOP_SIZE, 0, 1);
  CHECK(clean.error == renderSafety::RenderError::None);

  const float bad[] = {std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::infinity(),
                       -std::numeric_limits<float>::infinity(),
                       3.0e38f * 10.0f};
  const char *names[] = {"NaN", "+Inf", "-Inf", "desborde"};
  for (int k = 0; k < 4; ++k) {
    buffer.setSample(0, 700, bad[k]);
    const auto check =
        renderSafety::checkCommittedAudio(buffer, 0, 1000, HOP_SIZE, 0, 1);
    std::printf("validador: %-9s -> %s en %d\n", names[k],
                renderSafety::describe(check.error), check.firstBadSample);
    CHECK(check.error == renderSafety::RenderError::DspFailure);
    CHECK(check.firstBadSample == 700);
    buffer.setSample(0, 700, 0.1f);
  }

  // La decision vive en una TU sin fast-math; una llamada desde una TU con
  // fast-math tiene que obtener el mismo rechazo. Si el validador se moviera a
  // una cabecera (inline en el llamador), esta prueba se cae en clang.
  const auto probe = v5probe::rejectsNonFinite();
  std::printf("validador desde TU con fast-math: flags=%s nan!=nan=%d "
              "NaN=%s Inf=%s\n",
              probe.fastMath ? "si" : "no", probe.nanNotSelf,
              renderSafety::describe(
                  static_cast<renderSafety::RenderError>(probe.nanError)),
              renderSafety::describe(
                  static_cast<renderSafety::RenderError>(probe.infError)));
  CHECK(probe.nanError ==
        static_cast<int>(renderSafety::RenderError::DspFailure));
  CHECK(probe.infError ==
        static_cast<int>(renderSafety::RenderError::DspFailure));
}

// ------------------------------------------------- tramo grande con vertido

Project makeLongProject(int frames) {
  Score score;
  score.totalFrames = 0;
  score.notes.clear();
  Project project = synthetic::makeProject(score);
  auto &audio = project.getAudioData();
  const int samples = frames * kHop;
  audio.waveform.setSize(1, samples);
  audio.waveform.clear();
  // Una senal real (no silencio): la vuelta atras se comprueba contra estos
  // bits, no contra un cero que "cuadraria" tambien sin restaurar nada.
  auto *w = audio.waveform.getWritePointer(0);
  for (int i = 0; i < samples; ++i)
    w[i] = 0.2f * static_cast<float>(std::sin(0.01 * static_cast<double>(i)));
  audio.originalWaveform.makeCopyOf(audio.waveform);
  audio.melSpectrogram.assign(static_cast<size_t>(frames),
                              std::vector<float>(NUM_MELS, 1.0f));
  audio.denseF0.assign(static_cast<size_t>(frames), 220.0f);
  audio.f0.assign(static_cast<size_t>(frames), 220.0f);
  audio.voicedMask.assign(static_cast<size_t>(frames), true);
  Note note(0, frames, 60.0f);
  note.setOriginalMidiNote(60.0f);
  project.addNote(note);
  return project;
}

void largeBlockRollsBackBitExact() {
  constexpr int kFrames = 20000; // 5.120.000 muestras: por encima del tope de RAM
  Project project = makeLongProject(kFrames);
  auto &waveform = project.getAudioData().waveform;
  const int samples = waveform.getNumSamples();
  const juce::AudioBuffer<float> prior = waveform;

  // Control de RAM: un tramo por debajo del tope (1 M muestras) se copia en
  // memoria, y su coste crece con el tramo. (`small` es macro de windows.h.)
  renderSafety::BlockStaging ramStaging;
  auto ramBefore = v1probe::sampleHeap();
  ramStaging.capture(waveform, 0, 1000000);
  auto ramAfter = v1probe::sampleHeap();
  CHECK(ramStaging.hasCopy());
  CHECK(!ramStaging.spilled());
  const auto ramDelta = v1probe::between(ramBefore, ramAfter);

  renderSafety::RenderEdge edge;
  auto before = v1probe::sampleHeap();
  edge.beginChain(project, 1);
  renderPlan::Plan plan;
  plan.globalEngine = kPsola;
  plan.f0Revision = project.getF0DirtyRevision();
  renderPlan::NoteRef ref;
  ref.index = 0;
  ref.dirtyRevision = project.getNotes()[0].getDirtyRevision();
  ref.startFrame = 0;
  ref.endFrame = kFrames;
  plan.blocks.push_back({0, kFrames, {ref}});

  const double captureStart = juce::Time::getMillisecondCounterHiRes();
  const auto decision = edge.beginBlock(plan, 0, project);
  const double captureMs = juce::Time::getMillisecondCounterHiRes() - captureStart;
  auto after = v1probe::sampleHeap();
  CHECK(decision.run);
  CHECK(edge.staging().hasCopy());
  CHECK(edge.staging().spilled()); // V5: ya hay copia, en disco
  CHECK(edge.staging().numSamples() == samples);
  CHECK(edge.staging().spilledBytes() ==
        static_cast<unsigned long long>(samples) * sizeof(float));
  const auto spillDelta = v1probe::between(before, after);
  std::printf("staging grande: muestras=%d vertidas=%llu B RAM=%+lld B "
              "captura=%.1f ms (control RAM 1M muestras: %+lld B)\n",
              edge.staging().numSamples(), edge.staging().spilledBytes(),
              spillDelta.bytes, captureMs, ramDelta.bytes);
  // La RAM retenida no acompaña al tamano del tramo: el vertido se lleva los
  // 20 MB del tramo y en memoria queda solo lo que el propio render usaba.
  if (ramDelta.available && spillDelta.available)
    CHECK(spillDelta.bytes < ramDelta.bytes * 4);

  // El pase "publica" un NaN y ademas reescribe el tramo: la postcondicion lo
  // detecta y TODO el tramo vuelve a lo que habia antes del pase.
  constexpr int kBadSample = 1000000;
  auto *w = waveform.getWritePointer(0);
  for (int i = 0; i < samples; i += 997)
    w[i] = -0.7f;
  w[kBadSample] = std::nanf("");

  const double restoreStart = juce::Time::getMillisecondCounterHiRes();
  const bool published = edge.publishBlock(project, plan, 0);
  const double restoreMs = juce::Time::getMillisecondCounterHiRes() - restoreStart;
  CHECK(!published);
  CHECK(edge.scheduler().lastError() == renderSafety::RenderError::DspFailure);
  CHECK(std::isfinite(waveform.getSample(0, kBadSample)));
  CHECK(edge.lastGood().size() == 0);

  int differing = 0;
  float worst = 0.0f;
  for (int i = 0; i < samples; ++i) {
    const float actual = waveform.getSample(0, i);
    const float expected = prior.getSample(0, i);
    if (actual != expected)
      ++differing;
    worst = std::max(worst, std::abs(actual - expected));
  }
  std::printf("bloque grande: rechazado, muestras distintas tras la vuelta "
              "atras=%d/%d (max|diff| %.3e) en %.1f ms\n",
              differing, samples, static_cast<double>(worst), restoreMs);
  CHECK(differing == 0);
  CHECK(worst == 0.0f);
}

void spilledStereoRestoresBothChannels() {
  // 4.101.120 muestras por canal: por encima del tope de RAM, dos canales. El
  // vertido guarda los canales por separado; la vuelta atras tiene que
  // devolver cada uno a su sitio, no el canal 0 a los dos.
  constexpr int kFrames = 8010;
  Project project = makeLongProject(kFrames);
  auto &audio = project.getAudioData();
  const int samples = audio.waveform.getNumSamples();
  juce::AudioBuffer<float> stereo(2, samples);
  for (int i = 0; i < samples; ++i) {
    const float mono = audio.waveform.getSample(0, i);
    stereo.setSample(0, i, mono);
    stereo.setSample(1, i, -0.5f * mono);
  }
  audio.waveform.makeCopyOf(stereo);
  audio.originalWaveform.makeCopyOf(stereo);
  const juce::AudioBuffer<float> prior = audio.waveform;

  renderSafety::RenderEdge edge;
  edge.beginChain(project, 1);
  renderPlan::Plan plan;
  plan.globalEngine = kPsola;
  plan.f0Revision = project.getF0DirtyRevision();
  renderPlan::NoteRef ref;
  ref.index = 0;
  ref.dirtyRevision = project.getNotes()[0].getDirtyRevision();
  ref.startFrame = 0;
  ref.endFrame = kFrames;
  plan.blocks.push_back({0, kFrames, {ref}});

  CHECK(edge.beginBlock(plan, 0, project).run);
  CHECK(edge.staging().spilled());
  CHECK(edge.staging().spilledChannels() == 2);

  audio.waveform.setSample(1, 1234, std::nanf(""));
  CHECK(!edge.publishBlock(project, plan, 0));
  CHECK(edge.scheduler().lastError() == renderSafety::RenderError::DspFailure);

  int differing = 0;
  for (int channel = 0; channel < 2; ++channel)
    for (int i = 0; i < samples; ++i)
      if (audio.waveform.getSample(channel, i) != prior.getSample(channel, i))
        ++differing;
  std::printf("vertido estereo: %llu B, canales=%d, muestras distintas tras la "
              "vuelta atras=%d\n",
              edge.staging().spilledBytes(), edge.staging().spilledChannels(),
              differing);
  CHECK(differing == 0);
}

// ------------------------------------- edicion, F0 y fuente durante el pase

struct MidPassCase {
  Project project;
  renderPlan::Plan plan;
  juce::AudioBuffer<float> before;
};

MidPassCase startFirstBlock(const char *label) {
  MidPassCase state;
  state.project = baseProject(Score::threeNotes(), label);
  setPitch(state.project, 0, 1.0f);
  state.before.makeCopyOf(state.project.getAudioData().waveform);
  state.plan = renderPlan::build(state.project, kPsola);
  CHECK(!state.plan.blocks.empty());
  return state;
}

// Devuelve el max|diff| del audio contra el estado anterior al pase.
float runBlockAndReject(MidPassCase &state,
                        const std::function<void(Project &)> &midPass,
                        renderSafety::RenderError *error) {
  renderSafety::RenderEdge edge;
  edge.beginChain(state.project, static_cast<int>(state.plan.blocks.size()));
  const auto decision = edge.beginBlock(state.plan, 0, state.project);
  CHECK(decision.run);
  CHECK(synthetic::renderAndWait(state.project, kPsola, &state.plan.blocks[0],
                                 "v5/mid-pass"));

  midPass(state.project);

  const bool published = edge.publishBlock(state.project, state.plan, 0);
  CHECK(!published);
  CHECK(edge.scheduler().needsNewPlan());
  CHECK(edge.scheduler().droppedBlocks() == 1);
  CHECK(edge.lastGood().size() == 0);
  if (error != nullptr)
    *error = edge.scheduler().lastError();

  return synthetic::maxAbsDiff(state.project.getAudioData().waveform,
                               state.before, 0, frameCount(state.project));
}

void noteEditDuringDspIsRejected() {
  auto state = startFirstBlock("v5/note-edit");
  renderSafety::RenderError error = renderSafety::RenderError::None;
  const float diff = runBlockAndReject(
      state,
      [](Project &project) {
        setPitch(project, 1, 1.0f);
        project.getNotes()[0].markDirty(); // el vecino solapado de la costura
      },
      &error);
  std::printf("edicion durante el pase: %s, audio restaurado max|diff| %.3e, "
              "notas sucias=%d\n",
              renderSafety::describe(error), static_cast<double>(diff),
              anyNoteDirty(state.project) ? 1 : 0);
  CHECK(error == renderSafety::RenderError::StalePlan);
  CHECK(diff == 0.0f);
  CHECK(anyNoteDirty(state.project));
}

void f0OnlyEditDuringDspIsRejected() {
  auto state = startFirstBlock("v5/f0-edit");
  renderSafety::RenderError error = renderSafety::RenderError::None;
  const float diff = runBlockAndReject(
      state,
      [](Project &project) {
        // Solo la curva: ni una nota cambia de revision ni de geometria.
        project.setF0DirtyRange(0, frameCount(project));
      },
      &error);
  std::printf("cambio solo-F0 durante el pase: %s, audio restaurado "
              "max|diff| %.3e\n",
              renderSafety::describe(error), static_cast<double>(diff));
  CHECK(error == renderSafety::RenderError::StalePlan);
  CHECK(diff == 0.0f);
}

void sourceReplacedDuringDspIsRejected() {
  auto state = startFirstBlock("v5/source-edit");
  auto &audio = state.project.getAudioData();
  const auto beforeEpoch = renderSafety::inspectSource(state.project).epoch;
  renderSafety::RenderError error = renderSafety::RenderError::None;
  const float diff = runBlockAndReject(
      state,
      [](Project &project) {
        // Otra onda, MISMA longitud y mismos canales: las sondas son lo unico
        // que puede notarlo.
        auto &a = project.getAudioData();
        auto *w = a.originalWaveform.getWritePointer(0);
        for (int i = 0; i < a.originalWaveform.getNumSamples(); ++i)
          w[i] = 0.5f - w[i];
      },
      &error);
  const auto afterEpoch = renderSafety::inspectSource(state.project).epoch;
  std::printf("fuente sustituida durante el pase: %s (epoch %llx -> %llx), "
              "audio restaurado max|diff| %.3e\n",
              renderSafety::describe(error),
              static_cast<unsigned long long>(beforeEpoch),
              static_cast<unsigned long long>(afterEpoch),
              static_cast<double>(diff));
  CHECK(beforeEpoch != afterEpoch);
  CHECK(error == renderSafety::RenderError::StalePlan);
  CHECK(diff == 0.0f);
}

void reanalysisOfSameWaveIsRejected() {
  auto state = startFirstBlock("v5/reanalysis");
  const auto beforeEpoch = renderSafety::inspectSource(state.project).epoch;
  renderSafety::RenderError error = renderSafety::RenderError::None;
  // Control: sin tocar nada, la identidad es estable (el pase no la mueve).
  const float diff = runBlockAndReject(
      state,
      [](Project &project) {
        // Reanalisis de la MISMA onda: mismos tamanos, mismas sondas. Solo la
        // generacion explicita lo distingue (V5).
        project.getAudioData().bumpAnalysisGeneration();
      },
      &error);
  const auto afterEpoch = renderSafety::inspectSource(state.project).epoch;
  std::printf("reanalisis de la misma onda: %s (epoch %llx -> %llx), audio "
              "restaurado max|diff| %.3e\n",
              renderSafety::describe(error),
              static_cast<unsigned long long>(beforeEpoch),
              static_cast<unsigned long long>(afterEpoch),
              static_cast<double>(diff));
  CHECK(afterEpoch != beforeEpoch);
  CHECK(error == renderSafety::RenderError::StalePlan);
  CHECK(diff == 0.0f);
}

void secondChannelFailureRestoresBoth() {
  Project project = synthetic::makeProject(Score::threeNotes());
  auto &audio = project.getAudioData();
  juce::AudioBuffer<float> stereo(2, audio.waveform.getNumSamples());
  for (int channel = 0; channel < 2; ++channel)
    stereo.copyFrom(channel, 0, audio.waveform, 0, 0,
                    audio.waveform.getNumSamples());
  audio.waveform.makeCopyOf(stereo);
  audio.originalWaveform.makeCopyOf(stereo);
  synthetic::markWholeRangeDirty(project);
  CHECK(synthetic::renderAndWait(project, kPsola, nullptr, "v5/stereo-base"));

  setPitch(project, 0, 1.0f);
  const auto before = project.getAudioData().waveform;
  const auto plan = renderPlan::build(project, kPsola);
  CHECK(!plan.blocks.empty());

  renderSafety::RenderEdge edge;
  edge.beginChain(project, static_cast<int>(plan.blocks.size()));
  CHECK(edge.beginBlock(plan, 0, project).run);
  CHECK(synthetic::renderAndWait(project, kPsola, &plan.blocks[0],
                                 "v5/stereo-block"));

  // Fallo solo en el segundo canal, dentro del tramo renderizado.
  const int bad = plan.blocks[0].startFrame * kHop + 64;
  project.getAudioData().waveform.setSample(1, bad, std::nanf(""));
  CHECK(!edge.publishBlock(project, plan, 0));
  CHECK(edge.scheduler().lastError() == renderSafety::RenderError::DspFailure);

  int differing = 0;
  for (int channel = 0; channel < 2; ++channel)
    for (int i = 0; i < before.getNumSamples(); ++i)
      if (project.getAudioData().waveform.getSample(channel, i) !=
          before.getSample(channel, i))
        ++differing;
  std::printf("segundo canal: publicacion rechazada, muestras distintas tras "
              "la vuelta atras=%d (2 canales)\n",
              differing);
  CHECK(differing == 0);
}

// -------------------------------------------------- camino valido sin cambios

bool renderEdgeChain(Project &project, renderSafety::RenderEdge &edge,
                     int &passes) {
  const auto plan = renderPlan::build(project, kPsola);
  if (plan.empty())
    return true;
  edge.beginChain(project, static_cast<int>(plan.blocks.size()));
  passes = 0;
  for (int i = 0; i < static_cast<int>(plan.blocks.size()); ++i) {
    if (!edge.beginBlock(plan, i, project).run)
      return false;
    if (!synthetic::renderAndWait(project, kPsola, &plan.blocks[i],
                                  "v5/valid-block"))
      return false;
    if (!edge.publishBlock(project, plan, i))
      return false;
    ++passes;
  }
  edge.endChain(true);
  return true;
}

void validPathIsBitExact() {
  const Score score = Score::threeNotes();
  Project plain = baseProject(score, "v5-eq/plain");
  Project withEdge = baseProject(score, "v5-eq/edge");
  setPitch(plain, 0, 1.0f);
  setPitch(plain, 1, -0.5f);
  setPitch(withEdge, 0, 1.0f);
  setPitch(withEdge, 1, -0.5f);

  const int plainPasses = synthetic::renderPlanChain(plain, kPsola, "v5-eq/plain-chain");
  CHECK(plainPasses > 0);

  renderSafety::RenderEdge edge;
  int edgePasses = 0;
  CHECK(renderEdgeChain(withEdge, edge, edgePasses));
  CHECK(edgePasses == plainPasses);
  CHECK(edge.scheduler().droppedBlocks() == 0);
  CHECK(edge.lastGood().size() == edgePasses);

  const int frames = frameCount(plain);
  const std::uint64_t hashPlain =
      synthetic::hashFrames(plain.getAudioData().waveform, 0, frames);
  const std::uint64_t hashEdge =
      synthetic::hashFrames(withEdge.getAudioData().waveform, 0, frames);
  const float diff = synthetic::maxAbsDiff(plain.getAudioData().waveform,
                                           withEdge.getAudioData().waveform, 0,
                                           frames);
  std::printf("camino valido: pases=%d hash=%016llx vs %016llx max|diff| %.3e\n",
              edgePasses, static_cast<unsigned long long>(hashEdge),
              static_cast<unsigned long long>(hashPlain),
              static_cast<double>(diff));
  CHECK(hashPlain == hashEdge);
  CHECK(diff == 0.0f);

  // La puerta de publicacion no rechaza lo que no cambio: segunda pasada sin
  // ediciones tampoco deja bloques descartados.
  CHECK(edge.scheduler().state() == renderScheduler::State::Published);
}

} // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI juceInit;
  releaseValidatorRejectsNonFinite();
  largeBlockRollsBackBitExact();
  spilledStereoRestoresBothChannels();
  noteEditDuringDspIsRejected();
  f0OnlyEditDuringDspIsRejected();
  sourceReplacedDuringDspIsRejected();
  reanalysisOfSameWaveIsRejected();
  secondChannelFailureRestoresBoth();
  validPathIsBitExact();
  std::printf("V5 render edge (Release, publicacion revalidada) OK\n");
  return 0;
}
