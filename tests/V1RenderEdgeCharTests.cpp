// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (baseline): caracterizacion del borde del render.
//
// Hallazgos a confirmar midiendo:
//   1. `BlockStaging::capture()` NO guarda copia si el tramo supera
//      `kMaxCopySamples` (4 M muestras). Con un bloque grande, un fallo de
//      publicacion no puede volver atras: el audio no finito queda publicado.
//      V5 tiene que introducir rollback real o producir fuera del buffer.
//   2. `checkCommittedAudio()` recorre TODOS los canales: un NaN en el segundo
//      canal se detecta y, con tramo pequeno, la vuelta atras es bit a bit en
//      los dos canales.
//   3. `gateBlock()` revalida revision/geometria de nota y fuente, pero NO la
//      revision del rango F0 (`plan.f0Revision`). Un cambio solo de F0 posterior
//      al plan sigue pasando la puerta.
//   4. `LastGoodRegistry` conserva una copia por bloque sin consumidor conocido;
//      se mide la memoria retenida.
//   5. Tras un render valido el Project queda finito, las notas limpias y el
//      silencio exterior intacto.
//
// Las expectativas de (1) y (3) describen el comportamiento ACTUAL; V5 las
// invierte al corregirlas. Se etiquetan como caracterizacion.
#include "../Source/Audio/Render/RenderEdge.h"
#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/RenderPlan.h"
#include "../Source/Utils/Core/Constants.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

using synthetic::Score;

Project makeLongProject(int frames) {
  Project project;
  auto &audio = project.getAudioData();
  audio.sampleRate = 48000;
  const int samples = frames * HOP_SIZE;
  audio.waveform.setSize(1, samples);
  audio.waveform.clear();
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

// ------------------------------------------------------- rollback del staging

void largeBlockHasNoRollback() {
  // 20.000 tramas = 5.120.000 muestras; el tramo con alcance de costura supera
  // kMaxCopySamples (4.000.000) y el staging renuncia a la copia.
  constexpr int kFrames = 20000;
  auto project = makeLongProject(kFrames);

  renderSafety::BlockStaging staging;
  const auto &waveform = project.getAudioData().waveform;
  staging.capture(waveform, 0, waveform.getNumSamples());
  CHECK(staging.valid());
  CHECK(!staging.hasCopy()); // hoy: sin copia para volver atras
  std::printf("staging grande: muestras=%d copia=%d (kMaxCopySamples=%d)\n",
              staging.numSamples(), (int)staging.hasCopy(),
              renderSafety::BlockStaging::kMaxCopySamples);

  renderSafety::RenderEdge edge;
  edge.beginChain(project, 1);

  renderPlan::Plan plan;
  plan.globalEngine = SynthesisEngineType::Psola;
  renderPlan::NoteRef ref;
  ref.index = 0;
  ref.dirtyRevision = project.getNotes()[0].getDirtyRevision();
  ref.startFrame = 0;
  ref.endFrame = kFrames;
  plan.blocks.push_back({0, kFrames, {ref}});

  const auto decision = edge.beginBlock(plan, 0, project);
  CHECK(decision.run);

  // El pase "publica" audio con un NaN (DSP roto): la postcondicion lo detecta.
  auto &waveformOut = project.getAudioData().waveform;
  constexpr int kBadSample = 1000000;
  waveformOut.setSample(0, kBadSample, std::nanf(""));

  const bool published = edge.publishBlock(project, plan, 0);
  CHECK(!published);
  CHECK(edge.scheduler().lastError() == renderSafety::RenderError::DspFailure);
  // Caracterizacion: sin copia, el NaN sigue en el buffer publicado y no hay
  // ultimo bueno al que volver.
  CHECK(std::isnan(waveformOut.getSample(0, kBadSample)));
  CHECK(edge.lastGood().size() == 0);
  std::printf("bloque grande: publicacion rechazada y audio NO restaurado "
              "(DspFailure en %d)\n",
              edge.scheduler().lastError() == renderSafety::RenderError::DspFailure
                  ? kBadSample
                  : -1);

  waveformOut.setSample(0, kBadSample, 0.0f);
}

void secondChannelFailureRollsBackBothChannels() {
  juce::AudioBuffer<float> buffer(2, 1000);
  for (int ch = 0; ch < 2; ++ch)
    for (int i = 0; i < 1000; ++i)
      buffer.setSample(ch, i, 0.1f + 0.001f * static_cast<float>(i));

  renderSafety::BlockStaging staging;
  staging.capture(buffer, 100, 900);
  CHECK(staging.hasCopy());

  buffer.setSample(1, 500, std::nanf(""));
  // Una trama de 512 muestras cabe en el tramo [100,900): la longitud es valida
  // y lo unico que falla es el NaN del segundo canal.
  const auto check =
      renderSafety::checkCommittedAudio(buffer, 100, 900, HOP_SIZE, 0, 1);
  CHECK(check.error == renderSafety::RenderError::DspFailure);
  CHECK(check.firstBadSample == 500);
  std::printf("segundo canal: NaN detectado en %d, muestras=%d\n",
              check.firstBadSample, check.samples);

  staging.restore(buffer);
  float worst = 0.0f;
  for (int ch = 0; ch < 2; ++ch)
    for (int i = 100; i < 900; ++i)
      worst = std::max(worst, std::abs(buffer.getSample(ch, i) -
                                       (0.1f + 0.001f * static_cast<float>(i))));
  CHECK(worst == 0.0f); // vuelta atras bit a bit, los dos canales
}

// ------------------------------------------------------------ last-good

void lastGoodRetentionAndSourceReplacement() {
  juce::AudioBuffer<float> buffer(2, 2000);
  for (int ch = 0; ch < 2; ++ch)
    for (int i = 0; i < 2000; ++i)
      buffer.setSample(ch, i, 0.25f);

  renderSafety::LastGoodRegistry registry;
  renderSafety::LastGoodRegistry::Stamp stamp;
  stamp.revision = 7;
  stamp.sourceEpoch = 111;
  stamp.startFrame = 0;
  stamp.endFrame = 100;
  registry.publish(stamp, buffer, 0, 2000);
  CHECK(registry.size() == 1);
  CHECK(registry.isValid(stamp));

  const auto *retained = registry.samples(0, 100);
  CHECK(retained != nullptr);
  const long long bytes = static_cast<long long>(
      retained->getNumSamples()) * retained->getNumChannels() * sizeof(float);
  std::printf("last-good retenido: %lld bytes para un bloque\n", bytes);

  // Sustitucion de fuente: el epoch cambia y la entrada se descarta.
  auto live = stamp;
  live.sourceEpoch = 112;
  CHECK(registry.invalidateIfChanged(live));
  CHECK(registry.size() == 0);
  std::printf("last-good: fuente sustituida -> invalidado\n");
}

// ------------------------------------------------------- puerta y F0 sola

void gateIgnoresF0Revision() {
  Project project = synthetic::makeProject(Score::threeNotes());
  project.getAudioData().f0.assign(
      project.getAudioData().melSpectrogram.size(), 220.0f);
  project.getNotes()[0].markDirty();

  const auto plan = renderPlan::build(project, SynthesisEngineType::Psola, 11);
  CHECK(!plan.blocks.empty());
  const auto source = renderSafety::inspectSource(project);
  CHECK(source.ready);
  CHECK(renderSafety::gateBlock(plan, 0, project, source).ok());

  // Edicion SOLO de F0 despues de construir el plan.
  project.setF0DirtyRange(0, 100);
  CHECK(plan.f0Revision != project.getF0DirtyRevision());

  const auto after = renderSafety::gateBlock(plan, 0, project, source);
  std::printf("puerta tras cambio solo-F0: ok=%d plan.f0Rev=%llu vivo=%llu\n",
              (int)after.ok(),
              (unsigned long long)plan.f0Revision,
              (unsigned long long)project.getF0DirtyRevision());
  // Caracterizacion: la puerta no compara la revision F0; V5 la revalida.
  CHECK(after.ok());
}

// ------------------------------------------------------ contenido del Project

void successfulChainLeavesProjectConsistent() {
  Project project = synthetic::makeProject(Score::threeNotes());
  synthetic::markWholeRangeDirty(project);
  for (auto &note : project.getNotes())
    note.markDirty();

  const int passes = synthetic::renderPlanChain(project, SynthesisEngineType::Psola,
                                                "edge/content");
  CHECK(passes > 0);

  const auto &audio = project.getAudioData();
  const auto &waveform = audio.waveform;
  bool finite = true;
  for (int i = 0; i < waveform.getNumSamples(); ++i)
    finite = finite && std::isfinite(waveform.getSample(0, i));
  CHECK(finite);

  int dirty = 0;
  for (const auto &note : project.getNotes())
    if (note.isDirty())
      ++dirty;
  CHECK(dirty == 0);

  // El silencio anterior a la primera nota (tramas 0..39) no se toca.
  float worstSilence = 0.0f;
  for (int i = 0; i < 40 * HOP_SIZE; ++i)
    worstSilence = std::max(worstSilence, std::abs(waveform.getSample(0, i)));
  CHECK(worstSilence == 0.0f);

  const auto features = synthetic::measure(waveform, 40, 356);
  synthetic::printFeatures("project tras cadena", features);
  CHECK(features.peak > 0.01f);
  CHECK(features.maxStep < 1.0f);
}

} // namespace

int main() {
  largeBlockHasNoRollback();
  secondChannelFailureRollsBackBothChannels();
  lastGoodRetentionAndSourceReplacement();
  gateIgnoresF0Revision();
  successfulChainLeavesProjectConsistent();
  std::printf("V1 render edge characterization passed\n");
  return 0;
}
