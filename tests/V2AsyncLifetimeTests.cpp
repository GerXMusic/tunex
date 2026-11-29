// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): invariantes de vida del pase asincrono de IncrementalSynthesizer.
//
// V1 dejo ROJO `V1_lifetime` con una medida concreta: un callback despues de
// `~IncrementalSynthesizer` con uno y con dos trabajos. V2 sustituye el hilo
// detached por un worker propietario, hace que cancelar suba la generacion y
// entrega `false` en vez de tocar el Project de un dueno muerto.
//
// Este ejecutable cubre lo que V1 no media:
//   - cancelar entrega EXACTAMENTE un cierre, con `false`, y no escribe;
//   - `cancelAndDrain()` deja el Project intacto (ni una muestra cambia);
//   - destruir con el apply en vuelo no entrega cierres ni audio;
//   - el worker del apply no queda vivo tras la destruccion (hilos);
//   - despues de cancelar se puede volver a renderizar (no queda atascado).
//
// Se mide comportamiento (hash de muestras, contadores de callback), no texto.

#include "../Source/Audio/EditorController.h"
#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace {

using synthetic::kHop;
using synthetic::Score;

Score longScore() {
  Score score;
  score.totalFrames = 1600; // ~8,5 s a 48 kHz: el render no termina solo
  score.notes = {{0, 1600, 60.0f}};
  return score;
}

void pumpUntil(const std::atomic<int> &done, int timeoutMs) {
  const double start = juce::Time::getMillisecondCounterHiRes();
  const double deadline = start + static_cast<double>(timeoutMs);
  double nextReport = start + 1000.0;
  while (done.load() == 0 &&
         juce::Time::getMillisecondCounterHiRes() < deadline) {
    juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    if (juce::Time::getMillisecondCounterHiRes() > nextReport) {
      std::printf("  pump t=%4.0f ms done=%d hilos=%d\n",
                  juce::Time::getMillisecondCounterHiRes() - start,
                  done.load(), v1probe::countProcessThreads());
      nextReport += 1000.0;
    }
  }
}

void pumpUntilBool(const std::atomic<bool> &done, int timeoutMs) {
  const double deadline =
      juce::Time::getMillisecondCounterHiRes() + static_cast<double>(timeoutMs);
  while (!done.load() && juce::Time::getMillisecondCounterHiRes() < deadline)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
}

void pumpFor(int ms) {
  const double deadline =
      juce::Time::getMillisecondCounterHiRes() + static_cast<double>(ms);
  while (juce::Time::getMillisecondCounterHiRes() < deadline)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
}

std::uint64_t hashWaveform(const Project &project) {
  return synthetic::hashSamples(project.getAudioData().waveform, 0,
                                project.getAudioData().waveform.getNumSamples());
}

// Cancelar entrega UN cierre con `false`, no escribe audio y el flag de
// re-lanzamiento del llamador no se toca desde aqui.
void cancelDeliversSingleFailure() {
  auto project = synthetic::makeProject(longScore());
  synthetic::markWholeRangeDirty(project);
  const auto before = hashWaveform(project);

  IncrementalSynthesizer synthesizer;
  synthesizer.setProject(&project);
  synthesizer.setSynthesisEngine(SynthesisEngineType::Psola);

  std::atomic<int> completions{0};
  std::atomic<int> successes{0};
  synthesizer.synthesizeRegion(nullptr, [&](bool ok) {
    completions.fetch_add(1);
    if (ok)
      successes.fetch_add(1);
  });
  CHECK(synthesizer.isSynthesizing());

  synthesizer.cancel();
  pumpUntil(completions, 8000);

  std::printf("V2 cancelar: cierres=%d exitos=%d\n", completions.load(),
              successes.load());
  CHECK(completions.load() == 1);
  CHECK(successes.load() == 0);
  CHECK(!synthesizer.isSynthesizing());
  CHECK(hashWaveform(project) == before);
  CHECK(project.hasF0DirtyRange());
}

// `cancelAndDrain()` suelta el Project sin escribir: el hash de todo el
// waveform es identico y ninguna nota queda commiteada.
void drainLeavesProjectUntouched() {
  auto project = synthetic::makeProject(longScore());
  synthetic::markWholeRangeDirty(project);
  project.getNotes()[0].markDirty();
  const auto before = hashWaveform(project);

  std::atomic<int> completions{0};
  std::atomic<bool> ownerDestroyed{false};
  {
    IncrementalSynthesizer synthesizer;
    synthesizer.setProject(&project);
    synthesizer.setSynthesisEngine(SynthesisEngineType::Psola);
    synthesizer.synthesizeRegion(nullptr, [&](bool) {
      if (ownerDestroyed.load(std::memory_order_acquire))
        completions.fetch_add(1);
    });
    synthesizer.cancelAndDrain();
    CHECK(!synthesizer.isSynthesizing());
    ownerDestroyed.store(true, std::memory_order_release);
  }
  pumpFor(1500);
  std::printf("V2 drenar: muestras intactas=%d notas sucias=%d\n",
              hashWaveform(project) == before ? 1 : 0,
              project.getNotes()[0].isDirty() ? 1 : 0);
  CHECK(hashWaveform(project) == before);
  CHECK(project.getNotes()[0].isDirty());
  CHECK(completions.load() == 0);
}

// Destruir con el apply en vuelo: ningun cierre y ni una muestra cambia.
void destroyDropsResult() {
  auto project = synthetic::makeProject(longScore());
  synthetic::markWholeRangeDirty(project);
  const auto before = hashWaveform(project);

  std::atomic<int> completions{0};
  std::atomic<bool> ownerDestroyed{false};
  {
    alignas(IncrementalSynthesizer)
        unsigned char storage[sizeof(IncrementalSynthesizer)];
    auto *synthesizer = new (storage) IncrementalSynthesizer();
    synthesizer->setProject(&project);
    synthesizer->setSynthesisEngine(SynthesisEngineType::Psola);
    synthesizer->synthesizeRegion(nullptr, [&](bool) {
      if (ownerDestroyed.load(std::memory_order_acquire))
        completions.fetch_add(1);
    });
    synthesizer->~IncrementalSynthesizer();
    ownerDestroyed.store(true, std::memory_order_release);
  }
  pumpFor(2500);
  std::printf("V2 destruir: cierres tras el dueno=%d muestras intactas=%d\n",
              completions.load(), hashWaveform(project) == before ? 1 : 0);
  CHECK(completions.load() == 0);
  CHECK(hashWaveform(project) == before);
  CHECK(project.hasF0DirtyRange());
}

// Los hilos del proceso vuelven al nivel inicial: el worker del apply se une
// en la destruccion y el worker global del motor sale en reposo.
void threadsReturnToBaseline() {
  auto project = synthetic::makeProject(Score::threeNotes());
  synthetic::markWholeRangeDirty(project);

  // Deja morir los workers en reposo de las pruebas anteriores antes de tomar
  // la linea base (el margen de reposo del motor es 100 ms).
  juce::Thread::sleep(400);
  const int before = v1probe::countProcessThreads();
  {
    IncrementalSynthesizer synthesizer;
    synthesizer.setProject(&project);
    synthesizer.setSynthesisEngine(SynthesisEngineType::Psola);
    std::atomic<bool> done{false};
    synthesizer.synthesizeRegion(nullptr, [&](bool) { done.store(true); });
    pumpUntilBool(done, 30000);
    CHECK(done.load());
  }

  const double deadline =
      juce::Time::getMillisecondCounterHiRes() + 3000.0;
  int after = v1probe::countProcessThreads();
  while (after != before &&
         juce::Time::getMillisecondCounterHiRes() < deadline) {
    juce::Thread::sleep(20);
    after = v1probe::countProcessThreads();
  }
  std::printf("V2 hilos: antes=%d despues=%d\n", before, after);
  if (before >= 0 && after >= 0)
    CHECK(after == before);
}

// Cambiar el Project del dueno (`EditorController::setProject`) drena el pase
// en vuelo: el sintetizador deja de apuntar al Project viejo y no escribe ni
// una muestra suya aunque el motor termine su render.
void editorProjectChangeDrainsSynthesizer() {
  EditorController controller(false);
  auto project = synthetic::makeProject(longScore());
  synthetic::markWholeRangeDirty(project);
  const auto before = hashWaveform(project);

  auto *synth = controller.getIncrementalSynth();
  CHECK(synth != nullptr);
  synth->setProject(&project);
  synth->setSynthesisEngine(SynthesisEngineType::Psola);

  std::atomic<int> completions{0};
  std::atomic<int> successes{0};
  synth->synthesizeRegion(nullptr, [&](bool ok) {
    completions.fetch_add(1);
    if (ok)
      successes.fetch_add(1);
  });
  CHECK(synth->isSynthesizing());

  // Cambio de proyecto: sube la epoca y espera al apply antes de soltar.
  controller.setProject(
      std::make_unique<Project>(synthetic::makeProject(Score::threeNotes())));
  CHECK(!synth->isSynthesizing());

  pumpFor(2000);
  std::printf("V2 cambio de proyecto: cierres=%d exitos=%d muestras=%d\n",
              completions.load(), successes.load(),
              hashWaveform(project) == before ? 1 : 0);
  CHECK(successes.load() == 0);
  CHECK(completions.load() <= 1);
  CHECK(hashWaveform(project) == before);
}

// Cancelar no deja el objeto atascado: un pase posterior commitea con exito.
void renderAfterCancelStillCommits() {
  auto project = synthetic::makeProject(Score::threeNotes());
  synthetic::markWholeRangeDirty(project);

  IncrementalSynthesizer synthesizer;
  synthesizer.setProject(&project);
  synthesizer.setSynthesisEngine(SynthesisEngineType::Psola);

  std::atomic<int> firstCompletions{0};
  synthesizer.synthesizeRegion(nullptr, [&](bool) { firstCompletions.fetch_add(1); });
  synthesizer.cancel();
  pumpUntil(firstCompletions, 8000);
  CHECK(firstCompletions.load() == 1);

  std::atomic<bool> secondOk{false};
  std::atomic<bool> secondDone{false};
  synthesizer.synthesizeRegion(nullptr, [&](bool ok) {
    secondOk.store(ok);
    secondDone.store(true);
  });
  pumpUntilBool(secondDone, 30000);
  CHECK(secondDone.load());
  CHECK(secondOk.load());
  int dirty = 0;
  for (const auto &note : project.getNotes())
    if (note.isDirty())
      ++dirty;
  std::printf("V2 render tras cancelar: ok=%d notas sucias=%d\n",
              secondOk.load() ? 1 : 0, dirty);
  CHECK(dirty == 0);
}

} // namespace

int main() {
  // El message loop se inicializa en este hilo ANTES de cualquier render: los
  // cierres del worker llegan por `callAsync` y el buzon tiene que existir ya.
  juce::MessageManager::getInstance();
  cancelDeliversSingleFailure();
  drainLeavesProjectUntouched();
  destroyDropsResult();
  threadsReturnToBaseline();
  editorProjectChangeDrainsSynthesizer();
  renderAfterCancelStillCommits();
  std::printf("V2 async lifetime OK\n");
  return 0;
}
