#pragma once

// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): infraestructura de los workers asincronos del render.
//
// Dos piezas, las dos sin dependencias de JUCE:
//
//   OwnerToken  identidad del dueno de un trabajo. El callback y la tarea
//               encolada la llevan para que el dueno pueda retirar lo suyo
//               antes de morir y para que el callback compruebe que su dueno
//               sigue vivo antes de tocar nada.
//
//   ApplyWorker cola con UN hilo propietario, arrancado bajo demanda y unido
//               en `stop()`. `waitIdle()` permite al dueno esperar a que el
//               trabajo en curso salga antes de soltar el Project. No es un
//               camino RT: solo lo usan el cierre y el cambio de proyecto.
//
//   RenderWorker cola de los motores DSP globales (PSOLA y pitchcore). El hilo
//               se crea al primer trabajo y sale solo cuando la cola lleva
//               vacia un rato, de modo que el proceso vuelve al numero de
//               hilos inicial cuando el render termina. `withdraw()` retira
//               las tareas encoladas de un dueno que ya no existe; la tarea en
//               curso se corta con su `cancelFlag`.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace synthesisAsync
{

/// Identidad de un dueno. Es solo una direccion compartida: nadie deriva el
/// tipo del puntero, se compara la identidad.
using OwnerToken = std::shared_ptr<const void>;

inline OwnerToken makeOwnerToken()
{
  return std::make_shared<const int>(0);
}

/// Cola de un solo hilo propietario, unido en `stop()`.
class ApplyWorker
{
public:
  ApplyWorker() = default;
  ~ApplyWorker() { stop(); }

  ApplyWorker(const ApplyWorker &) = delete;
  ApplyWorker &operator=(const ApplyWorker &) = delete;

  void post(std::function<void()> job)
  {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (stopping)
        return;
      queue.push_back(std::move(job));
      if (!thread.joinable())
        thread = std::thread([this]() { run(); });
    }
    condition.notify_one();
  }

  /// Bloquea hasta que no quede trabajo encolado ni en curso. Se usa antes de
  /// cambiar o liberar el Project (hilo de mensajes, nunca RT).
  void waitIdle()
  {
    std::unique_lock<std::mutex> lock(mutex);
    idleCondition.wait(lock,
                       [this]() { return queue.empty() && active == 0; });
  }

  /// Descarta lo encolado y espera al trabajo en curso. Idempotente.
  void stop()
  {
    {
      std::lock_guard<std::mutex> lock(mutex);
      stopping = true;
      queue.clear();
    }
    condition.notify_all();
    if (thread.joinable())
      thread.join();
  }

  bool isIdle() const
  {
    std::lock_guard<std::mutex> lock(mutex);
    return queue.empty() && active == 0;
  }

  int jobsRun() const { return jobsRunCount.load(std::memory_order_relaxed); }

private:
  void run()
  {
    for (;;)
    {
      std::function<void()> job;
      {
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait(lock,
                       [this]() { return stopping || !queue.empty(); });
        if (stopping)
          break;
        job = std::move(queue.front());
        queue.pop_front();
        ++active;
      }

      job();
      jobsRunCount.fetch_add(1, std::memory_order_relaxed);

      {
        std::lock_guard<std::mutex> lock(mutex);
        --active;
      }
      idleCondition.notify_all();
    }

    std::lock_guard<std::mutex> lock(mutex);
    active = 0;
    idleCondition.notify_all();
  }

  mutable std::mutex mutex;
  std::condition_variable condition;
  std::condition_variable idleCondition;
  std::deque<std::function<void()>> queue;
  std::thread thread;
  bool stopping = false;
  int active = 0;
  std::atomic<int> jobsRunCount{0};
};

/// Trabajo de un motor DSP global. `run` hace el render y entrega el resultado;
/// el worker no conoce ni el motor ni su dueno.
struct RenderJob
{
  std::function<void()> run;
  OwnerToken owner;
};

/// Cola de los motores DSP globales. Hay una por motor (`forEngine`), para no
/// serializar PSOLA contra pitchcore ni un controlador contra otro.
class RenderWorker
{
public:
  enum class Engine
  {
    Psola,
    Pitchcore
  };

  static RenderWorker &forEngine(Engine engine);

  void post(RenderJob job)
  {
    std::thread finished;
    {
      std::lock_guard<std::mutex> lock(mutex);
      queue.push_back(std::move(job));
      if (!workerActive)
      {
        workerActive = true;
        // El hilo anterior ya marco `workerActive = false` fuera del bucle y
        // no vuelve a tocar el mutex: unirlo aqui no puede bloquear.
        if (thread.joinable())
          finished = std::move(thread);
        thread = std::thread([this]() { run(); });
      }
    }
    if (finished.joinable())
      finished.join();
    condition.notify_one();
  }

  /// Retira las tareas encoladas cuyo dueno es @p owner. La tarea en curso no
  /// se puede retirar: su dueno ya le puso el `cancelFlag` y el resultado se
  /// descarta en el callback.
  int withdraw(const OwnerToken &owner)
  {
    std::lock_guard<std::mutex> lock(mutex);
    int removed = 0;
    for (auto it = queue.begin(); it != queue.end();)
    {
      if (it->owner == owner)
      {
        it = queue.erase(it);
        ++removed;
      }
      else
        ++it;
    }
    return removed;
  }

  int jobsRun() const { return jobsRunCount.load(std::memory_order_relaxed); }

private:
  RenderWorker() = default;
  ~RenderWorker()
  {
    {
      std::lock_guard<std::mutex> lock(mutex);
      shuttingDown = true;
    }
    condition.notify_all();
    if (thread.joinable())
      thread.join();
  }

  void run()
  {
    for (;;)
    {
      RenderJob job;
      {
        std::unique_lock<std::mutex> lock(mutex);
        const bool haveWork = condition.wait_for(
            lock, std::chrono::milliseconds(100),
            [this]() { return shuttingDown || !queue.empty(); });
        if (shuttingDown)
          return;
        if (!haveWork)
        {
          // Sin trabajo: el hilo sale para devolver el proceso a su numero de
          // hilos inicial. El proximo `post()` lo vuelve a crear.
          workerActive = false;
          return;
        }
        job = std::move(queue.front());
        queue.pop_front();
      }

      if (job.run)
        job.run();
      jobsRunCount.fetch_add(1, std::memory_order_relaxed);
    }
  }

  std::mutex mutex;
  std::condition_variable condition;
  std::deque<RenderJob> queue;
  std::thread thread;
  bool workerActive = false;
  bool shuttingDown = false;
  std::atomic<int> jobsRunCount{0};
};

inline RenderWorker &RenderWorker::forEngine(Engine engine)
{
  static RenderWorker psolaWorker;
  static RenderWorker pitchcoreWorker;
  return engine == Engine::Pitchcore ? pitchcoreWorker : psolaWorker;
}

} // namespace synthesisAsync
