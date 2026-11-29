// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (baseline): vida de `IncrementalSynthesizer` frente a sus workers.
//
// El hallazgo a confirmar: `synthesizeRegion()` lanza el apply en un
// `std::thread(...).detach()` que captura `this` y `Project*`, y el destructor
// solo hace `cancel()` (pone un flag). El render de PSOLA se ejecuta en un
// worker global (`PsolaSynthesizer::RenderWorker`) que tambien sobrevive al
// dueno. Por tanto, tras `~IncrementalSynthesizer()` el callback de cierre puede
// seguir corriendo y tocar el objeto destruido.
//
// Este test es la INVARIANTE que V2 tiene que dejar verde:
//   "Ningun callback del sintetizador corre despues de su destructor."
// En baseline V1 quedaba ROJO; desde V2 (D-402) esta verde y se conserva como
// la prueba de no regresion de la vida asincrona. El objeto se construye con
// placement new en
// almacenamiento que sigue vivo (no se libera la memoria) para que la
// reproduccion sea determinista y no dependa de que el asignador reutilice el
// bloque: lo que se mide es el acceso despues de la destruccion, no un fallo de
// pagina.
#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"
#include "V1Probes.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <new>

namespace {

synthetic::Score longSingleNote() {
  synthetic::Score score;
  score.totalFrames = 1600; // ~8,5 s a 48 kHz: el render tarda, no compite
  score.notes = {{0, 1600, 60.0f}};
  return score;
}

// Bombea el message loop (donde aterrizan los callAsync de cierre) hasta que
// `done` sea true o venza el plazo.
void pumpUntil(const std::atomic<int> &done, int timeoutMs) {
  const double deadline =
      juce::Time::getMillisecondCounterHiRes() + static_cast<double>(timeoutMs);
  while (done.load() == 0 &&
         juce::Time::getMillisecondCounterHiRes() < deadline)
    juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
}

struct DestroyResult {
  int afterDestroy = 0;
  int beforeDestroy = 0;
  bool projectStillDirty = true;
};

// Destruye el sintetizador mientras el apply esta en vuelo. Devuelve cuantos
// callbacks de cierre llegaron DESPUES de la destruccion (no comprueba aqui,
// para que el baseline mida los dos casos en la misma ejecucion).
DestroyResult destroyDuringApply() {
  auto project = synthetic::makeProject(longSingleNote());
  synthetic::markWholeRangeDirty(project);
  project.getNotes()[0].markDirty();

  DestroyResult result;
  std::atomic<int> afterDestroy{0};
  std::atomic<int> beforeDestroy{0};
  std::atomic<bool> ownerDestroyed{false};

  alignas(IncrementalSynthesizer)
      unsigned char storage[sizeof(IncrementalSynthesizer)];
  auto *synthesizer = new (storage) IncrementalSynthesizer();
  synthesizer->setProject(&project);
  synthesizer->setSynthesisEngine(SynthesisEngineType::Psola);
  synthesizer->synthesizeRegion(nullptr, [&](bool) {
    if (ownerDestroyed.load(std::memory_order_acquire))
      afterDestroy.fetch_add(1);
    else
      beforeDestroy.fetch_add(1);
  });

  // Destruir de inmediato: el worker de PSOLA no puede haber terminado un
  // render de 8,5 s en el tiempo que tarda en volver la llamada.
  synthesizer->~IncrementalSynthesizer();
  ownerDestroyed.store(true, std::memory_order_release);

  pumpUntil(afterDestroy, 4000);

  result.afterDestroy = afterDestroy.load();
  result.beforeDestroy = beforeDestroy.load();
  result.projectStillDirty = project.getNotes()[0].isDirty();
  return result;
}

// Dos trabajos encolados, el dueno muere antes de drenarlos: ninguno de los dos
// callbacks puede llegar despues.
int destroyWithQueuedJobs() {
  auto project = synthetic::makeProject(longSingleNote());
  synthetic::markWholeRangeDirty(project);

  std::atomic<int> afterDestroy{0};
  std::atomic<bool> ownerDestroyed{false};

  alignas(IncrementalSynthesizer)
      unsigned char storage[sizeof(IncrementalSynthesizer)];
  auto *synthesizer = new (storage) IncrementalSynthesizer();
  synthesizer->setProject(&project);
  synthesizer->setSynthesisEngine(SynthesisEngineType::Psola);
  auto completion = [&](bool) {
    if (ownerDestroyed.load(std::memory_order_acquire))
      afterDestroy.fetch_add(1);
  };
  synthesizer->synthesizeRegion(nullptr, completion);
  synthesizer->synthesizeRegion(nullptr, completion);

  synthesizer->~IncrementalSynthesizer();
  ownerDestroyed.store(true, std::memory_order_release);

  pumpUntil(afterDestroy, 4000);
  return afterDestroy.load();
}

// El worker global de PSOLA y el del apply son hilos del proceso. En V1 el
// primero no se iba nunca; V2 exige que el proceso vuelva al numero de hilos
// inicial cuando el dueno muere y el motor queda en reposo.
void workerThreadsReturnToBaseline() {
  auto project = synthetic::makeProject(synthetic::Score::threeNotes());
  synthetic::markWholeRangeDirty(project);

  const int before = v1probe::countProcessThreads();
  CHECK(synthetic::renderAndWait(project, SynthesisEngineType::Psola, nullptr,
                                 "lifetime-thread-probe"));

  // El worker global sale solo tras un margen de reposo (100 ms). Se espera
  // hasta 3 s y se exige igualdad: ni el apply ni el motor sobreviven.
  const double deadline =
      juce::Time::getMillisecondCounterHiRes() + 3000.0;
  int after = v1probe::countProcessThreads();
  while (after != before &&
         juce::Time::getMillisecondCounterHiRes() < deadline) {
    juce::Thread::sleep(20);
    after = v1probe::countProcessThreads();
  }
  std::printf("hilos del proceso: antes=%d despues=%d delta=%+d\n", before,
              after, after - before);

  if (before >= 0 && after >= 0)
    CHECK(after == before);
}

// Un render normal (sin destruccion) debe seguir commiteando el Project: el
// caso anterior no puede haber roto el camino valido.
void successfulRenderCommitsProject() {
  auto project = synthetic::makeProject(synthetic::Score::threeNotes());
  synthetic::markWholeRangeDirty(project);
  for (auto &note : project.getNotes())
    note.markDirty();

  CHECK(synthetic::renderAndWait(project, SynthesisEngineType::Psola, nullptr,
                                 "lifetime-commit-control"));
  int dirtyNotes = 0;
  for (const auto &note : project.getNotes())
    if (note.isDirty())
      ++dirtyNotes;
  std::printf("render de control: notas sucias tras el pase=%d\n", dirtyNotes);
  CHECK(dirtyNotes == 0);
}

} // namespace

int main() {
  // Primero, antes de que ningun render haya creado el worker global: el delta
  // de hilos es "los que aparecen con el primer render y no se van".
  workerThreadsReturnToBaseline();
  successfulRenderCommitsProject();

  const auto single = destroyDuringApply();
  const int queued = destroyWithQueuedJobs();
  std::printf("destroy during apply: callbacks antes=%d despues=%d proyecto_sucio=%d\n",
              single.beforeDestroy, single.afterDestroy,
              (int)single.projectStillDirty);
  std::printf("destroy with two queued jobs: callbacks despues=%d\n", queued);

  // INVARIANTE de V2: ningun callback corre despues del destructor y el
  // proyecto no queda commiteado por un dueno muerto.
  CHECK(single.afterDestroy == 0);
  CHECK(single.projectStillDirty);
  CHECK(queued == 0);

  std::printf("V1 lifetime characterization done\n");
  return 0;
}
