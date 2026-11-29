#pragma once

// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): registro de los renders por modificacion ARA.
//
// Antes, `PitchNetAudioProcessor::modificationRenders` era un mapa de
// `{controller, pending}` que `forgetAraModification()` NO borraba. Un render
// lanzado para esa modificacion podia cerrar despues de que el host la
// destruyera y el cierre hacia `renderModification->renderPending.store(...)`
// (y `setProcessedAudio`, `getPlaybackRegions`, ...) sobre memoria liberada.
//
// Ahora cada entrada tiene un `Handle`:
//   - `alive` se pone a false al retirar la entrada, y el cierre captura el
//     handle y la generacion con la que se pidio el render; `isUsable()` es la
//     primera comprobacion, antes de cualquier dereferencia.
//   - `pending` es el flag de re-lanzamiento de la cadena. Vive en el handle, no
//     en la entrada del mapa: la cadena lo retiene compartido, de modo que
//     borrar la entrada no deja una referencia colgada.
//   - `retire()` devuelve el recurso (el EditorController) para destruirlo
//     fuera del lock; su destructor une los workers del render.
//
// El registro no conoce ARA ni JUCE: se prueba con un recurso cualquiera.

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace renderMods
{

struct Handle
{
  explicit Handle(std::string keyIn) : key(std::move(keyIn)) {}

  const std::string key;
  std::shared_ptr<std::atomic<bool>> pending =
      std::make_shared<std::atomic<bool>>(false);
  std::atomic<std::uint64_t> generation{1};
  std::atomic<bool> alive{true};
};

/// Un cierre captura (handle, generacion) al pedir el render y comprueba esto
/// antes de tocar la modificacion. Tras `Registry::retire` devuelve false.
inline bool isUsable(const std::shared_ptr<Handle> &handle,
                     std::uint64_t generation)
{
  return handle != nullptr &&
         handle->alive.load(std::memory_order_acquire) &&
         handle->generation.load(std::memory_order_acquire) == generation;
}

template <typename Resource> class Registry
{
public:
  struct Lease
  {
    std::shared_ptr<Handle> handle;
    Resource *resource = nullptr;
    explicit operator bool() const { return handle && resource; }
  };

  /// Devuelve el handle y el recurso de @p key, creando ambos si no existen.
  /// `fallback` solo se usa al crear la entrada.
  Lease acquire(const std::string &key, std::unique_ptr<Resource> fallback)
  {
    std::lock_guard<std::mutex> lock(mutex);
    auto &entry = entries[key];
    if (!entry.handle)
      entry.handle = std::make_shared<Handle>(key);
    if (!entry.resource)
      entry.resource = std::move(fallback);
    return {entry.handle, entry.resource.get()};
  }

  Lease peek(const std::string &key)
  {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find(key);
    if (it == entries.end())
      return {};
    return {it->second.handle, it->second.resource.get()};
  }

  /// Marca el handle muerto (sube la generacion) y borra la entrada. El
  /// recurso sale para que el llamador lo destruya fuera del lock.
  std::unique_ptr<Resource> retire(const std::string &key)
  {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = entries.find(key);
    if (it == entries.end())
      return nullptr;
    if (it->second.handle)
    {
      it->second.handle->alive.store(false, std::memory_order_release);
      it->second.handle->generation.fetch_add(1, std::memory_order_release);
    }
    auto resource = std::move(it->second.resource);
    entries.erase(it);
    return resource;
  }

  std::vector<std::unique_ptr<Resource>> retireAll()
  {
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<std::unique_ptr<Resource>> out;
    out.reserve(entries.size());
    for (auto &entry : entries)
    {
      if (entry.second.handle)
      {
        entry.second.handle->alive.store(false, std::memory_order_release);
        entry.second.handle->generation.fetch_add(1,
                                                  std::memory_order_release);
      }
      if (entry.second.resource)
        out.push_back(std::move(entry.second.resource));
    }
    entries.clear();
    return out;
  }

  std::size_t size() const
  {
    std::lock_guard<std::mutex> lock(mutex);
    return entries.size();
  }

private:
  struct Entry
  {
    std::shared_ptr<Handle> handle;
    std::unique_ptr<Resource> resource;
  };

  mutable std::mutex mutex;
  std::map<std::string, Entry> entries;
};

} // namespace renderMods
