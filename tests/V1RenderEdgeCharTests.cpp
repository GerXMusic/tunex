// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (baseline): caracterizacion del borde del render.
//
// Hallazgos a confirmar midiendo:
//   1. `BlockStaging::capture()` NO guardaba copia si el tramo superaba
//      `kMaxCopySamples` (4 M muestras): con un bloque grande, un fallo de
//      publicacion no podia volver atras y el audio no finito quedaba publicado.
//   2. `checkCommittedAudio()` recorre TODOS los canales: un NaN en el segundo
//      canal se detecta y, con tramo pequeno, la vuelta atras es bit a bit en
//      los dos canales.
//   3. `gateBlock()` revalida revision/geometria de nota y fuente, pero NO la
//      revision del rango F0 (`plan.f0Revision`). Un cambio solo de F0 posterior
//      al plan seguia pasando la puerta.
//   4. `LastGoodRegistry` conserva una copia por bloque sin consumidor conocido;
//      se mide la memoria retenida.
//   5. Tras un render valido el Project queda finito, las notas limpias y el
//      silencio exterior intacto.
//
// Las expectativas de (1) y (3) describian el comportamiento del baseline; V5
// las INVIRTIO al corregirlas (D-405): aqui quedan ya con el criterio nuevo y
// V5RenderEdgeTests mide el detalle (bits, RAM, tiempos y fuente).
#include "../Source/Audio/Render/RenderEdge.h"
#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Models/Project.h"
#include "../Source/Models/RenderPlan.h"
#include "../Source/Utils/Core/Constants.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"
#include "V1Probes.h"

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

void largeBlockHasRollback() {
  // 20.000 tramas = 5.120.000 muestras; el tramo con alcance de costura supera
  // kMaxCopySamples (4.000.000) y la copia se vierte a un fichero temporal.
  constexpr int kFrames = 20000;
  auto project = makeLongProject(kFrames);

  renderSafety::BlockStaging staging;
  const auto &waveform = project.getAudioData().waveform;
  staging.capture(waveform, 0, waveform.getNumSamples());
  CHECK(staging.valid());
  CHECK(staging.hasCopy()); // V5: hay copia, en disco
  CHECK(staging.spilled());
  std::printf("staging grande: muestras=%d copia=%d vertida=%d (%llu B) "
              "(kMaxCopySamples=%d)\n",
              staging.numSamples(), (int)staging.hasCopy(),
              (int)staging.spilled(), staging.spilledBytes(),
              renderSafety::BlockStaging::kMaxCopySamples);

  renderSafety::RenderEdge edge;
  edge.beginChain(project, 1);

  renderPlan::Plan plan;
  plan.globalEngine = SynthesisEngineType::Psola;
  plan.f0Revision = project.getF0DirtyRevision();
  renderPlan::NoteRef ref;
  ref.index = 0;
  ref.dirtyRevision = project.getNotes()[0].getDirtyRevision();
  ref.startFrame = 0;
  ref.endFrame = kFrames;
  plan.blocks.push_back({0, kFrames, {ref}});

  const auto decision = edge.beginBlock(plan, 0, project);
  CHECK(decision.run);

  // El pase "publica" audio con un NaN (DSP roto): la postcondicion lo detecta
  // y el tramo vuelve a ser el anterior (V5: antes se quedaba publicado).
  auto &waveformOut = project.getAudioData().waveform;
  constexpr int kBadSample = 1000000;
  waveformOut.setSample(0, kBadSample, std::nanf(""));

  const bool published = edge.publishBlock(project, plan, 0);
  CHECK(!published);
  CHECK(edge.scheduler().lastError() == renderSafety::RenderError::DspFailure);
  CHECK(std::isfinite(waveformOut.getSample(0, kBadSample)));
  CHECK(edge.lastGood().size() == 0);
  std::printf("bloque grande: publicacion rechazada y NaN retirado del audio "
              "publicado (DspFailure en %d)\n",
              kBadSample);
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
  // V6 (D-406): publicar guarda el sello y NO retiene audio. La medida es el
  // delta de heap, no la presencia de un buffer: antes esta publicacion
  // retenia 16.000 B (2000 muestras estereo) por bloque.
  const auto before = v1probe::sampleHeap();
  registry.publish(stamp);
  const auto after = v1probe::sampleHeap();
  const auto delta = v1probe::between(before, after);
  std::printf("last-good retenido: %+lld B para un bloque (control: %lld B de "
              "audio)\n",
              delta.available ? delta.bytes : -1LL,
              static_cast<long long>(buffer.getNumSamples()) *
                  buffer.getNumChannels() * sizeof(float));
  CHECK(registry.size() == 1);
  CHECK(registry.isValid(stamp));
  if (delta.available)
    CHECK(delta.bytes < 4096); // sin copia del tramo

  // Sustitucion de fuente: el epoch cambia y la entrada se descarta.
  auto live = stamp;
  live.sourceEpoch = 112;
  CHECK(registry.invalidateIfChanged(live));
  CHECK(registry.size() == 0);
  std::printf("last-good: fuente sustituida -> invalidado\n");
}

// ------------------------------------------------------- puerta y F0 sola

void gateRejectsF0Revision() {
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
  std::printf("puerta tras cambio solo-F0: %s plan.f0Rev=%llu vivo=%llu\n",
              renderSafety::describe(after.error()),
              (unsigned long long)plan.f0Revision,
              (unsigned long long)project.getF0DirtyRevision());
  // V5 (D-405): la revision F0 del plan se revalida; antes pasaba.
  CHECK(after.error() == renderSafety::RenderError::StalePlan);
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
  largeBlockHasRollback();
  secondChannelFailureRollsBackBothChannels();
  lastGoodRetentionAndSourceReplacement();
  gateRejectsF0Revision();
  successfulChainLeavesProjectConsistent();
  std::printf("V1 render edge characterization passed\n");
  return 0;
}
