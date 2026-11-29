#pragma once

// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): vida asincrona del pase de IncrementalSynthesizer.
//
// Antes: el apply del resultado (blend, formant, splices, notas) corria en un
// `std::thread(...).detach()` que capturaba `this` y `Project*`. El destructor
// solo ponia un flag, asi que el apply podia escribir en el Project -y en el
// objeto- despues de que su dueno hubiera muerto. Medido en V1: un callback
// despues de ~IncrementalSynthesizer con uno y dos trabajos.
//
// Ahora:
//   - `AsyncEngine` es el estado compartido. Guarda el puntero al dueno bajo
//     mutex y lo anula en `stop()`. Los callbacks retienen el estado, nunca
//     `this` sin proteccion.
//   - el worker del apply (`ApplyWorker`) es propietario y se une en la
//     destruccion; el dueno puede esperarlo (`cancelAndDrain`) antes de soltar
//     el Project.
//   - `buildApplyPlan` corre en ese worker y solo LEE (resultado inmutable);
//     `commitApplyPlan` escribe waveform y notas en el HILO DE MENSAJES, que es
//     el que tambien edita el Project.
//   - cancelar sube la generacion (`jobId`) y marca el flag del trabajo; un
//     trabajo viejo entrega `false` o se descarta sin tocar nada.
//
// Este encabezado se incluye DESPUES de IncrementalSynthesizer.h: define los
// tipos anidados que ese encabezado solo declara.

#include "IncrementalSynthesizer.h"
#include "IncrementalApplyTypes.h"
#include "OriginalWaveformRestore.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

struct IncrementalSynthesizer::ApplyJob {
  // Un tramo del original que el reset neutral vuelve a copiar tal cual.
  struct RestoreCopy {
    int copyStart = 0;
    int copyEnd = 0;
  };
  // Un parche de timing ya preparado (muestras movidas + mascara de cruce).
  struct MovedPatch {
    int copyStart = 0;
    int copyCount = 0;
    std::vector<float> samples;
    std::vector<float> mask;
  };
  // Silencio/release/attack de un hueco de timing.
  struct GapFade {
    int clearStart = 0;
    int clearEnd = 0;
    bool releaseBeforeClear = false;
    bool attackAfterClear = false;
  };

  std::shared_ptr<AsyncEngine> engine;
  std::shared_ptr<std::atomic<bool>> cancelFlag;
  CompleteCallback onComplete;
  std::atomic<bool> completionDelivered{false};

  // Entrada del pase (copias; el Project solo se lee en la fase background).
  Project *project = nullptr;
  int startFrame = 0;
  int endFrame = 0;
  int hopSize = 0;
  int startSample = 0;
  int samplesToWrite = 0;
  int totalSamples = 0;
  std::size_t noteCount = 0;
  bool hasGlobalFormant = false;
  bool hasDirtyNoteAnchors = false;
  int f0DirtyStart = -1;
  int f0DirtyEnd = -1;
  std::uint64_t passF0Revision = 0;
  std::vector<std::pair<int, std::uint64_t>> passDirtyNotes;
  std::vector<float> synthesizedAudio;
  std::vector<float> blendMask;
  std::vector<float> originalSegment;
  std::vector<synthesisApply::CommitFrameRange> commitFrameRanges;
  std::vector<synthesisApply::AudioMovePatch> audioMovePatches;
  std::vector<float> formantShifts;
  std::vector<float> formantF0;
  double formantSampleRate = 0.0;

  // Resultado inmutable de la fase background.
  bool planReady = false;
  std::vector<float> targetSegment;
  std::vector<float> commitMask;
  std::vector<RestoreCopy> restoreCopies;
  std::vector<std::pair<int, int>> clearRanges;
  std::vector<MovedPatch> movedPatches;
  std::vector<GapFade> gapFades;
  std::vector<OriginalWaveformRestore::Range> timingProtectedRanges;
};

struct IncrementalSynthesizer::AsyncEngine
    : std::enable_shared_from_this<IncrementalSynthesizer::AsyncEngine> {
  std::mutex mutex; // dueno y publicacion
  IncrementalSynthesizer *owner = nullptr;
  std::atomic<bool> alive{true};
  std::atomic<bool> busy{false};
  synthesisAsync::OwnerToken token = synthesisAsync::makeOwnerToken();
  synthesisAsync::ApplyWorker worker;

  void submit(const std::shared_ptr<ApplyJob> &job);
  void finish(const std::shared_ptr<ApplyJob> &job, bool success);
  void stop();
};

inline void IncrementalSynthesizer::AsyncEngine::submit(
    const std::shared_ptr<ApplyJob> &job) {
  if (!alive.load(std::memory_order_acquire) || job == nullptr)
    return;
  auto self = shared_from_this();
  worker.post([self, job]() {
    bool ok = false;
    {
      std::lock_guard<std::mutex> lock(self->mutex);
      if (!self->alive.load(std::memory_order_acquire) ||
          self->owner == nullptr)
        return; // el dueno murio: no se entrega nada
      if (job->cancelFlag == nullptr || !job->cancelFlag->load())
        ok = self->owner->buildApplyPlan(*job);
    }
    if (!ok) {
      self->finish(job, false);
      return;
    }

    // El commit toca el Project vivo: hilo de mensajes, como las ediciones.
    juce::MessageManager::callAsync([self, job]() {
      bool committed = false;
      {
        std::lock_guard<std::mutex> lock(self->mutex);
        if (!self->alive.load(std::memory_order_acquire) ||
            self->owner == nullptr)
          return;
        if (job->cancelFlag == nullptr || !job->cancelFlag->load()) {
          self->owner->commitApplyPlan(*job);
          committed = true;
        }
      }
      self->finish(job, committed);
    });
  });
}

inline void IncrementalSynthesizer::AsyncEngine::finish(
    const std::shared_ptr<ApplyJob> &job, bool success) {
  if (job == nullptr || job->completionDelivered.exchange(true))
    return;
  busy.store(false, std::memory_order_release);

  auto self = shared_from_this();
  juce::MessageManager::callAsync([self, job, success]() {
    std::lock_guard<std::mutex> lock(self->mutex);
    if (!self->alive.load(std::memory_order_acquire) || self->owner == nullptr)
      return;
    if (job->onComplete)
      job->onComplete(success);
  });
}

inline void IncrementalSynthesizer::AsyncEngine::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex);
    alive.store(false, std::memory_order_release);
    owner = nullptr;
  }
  worker.stop();
}
