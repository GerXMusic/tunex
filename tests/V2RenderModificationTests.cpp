// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V2 (D-402): registro de renders por modificacion ARA.
//
// Confirma el defecto que V2 corrige: `forgetAraModification()` no borraba la
// entrada de `modificationRenders`. Un cierre encolado despues de la
// destruccion del objeto seguia con `PitchNetAudioModification*` vivo y hacia
// `renderPending.store`, `setProcessedAudio`, etc.
//
// Aqui se prueba el mecanismo que lo corta, con un recurso cualquiera:
//   - adquirir crea handle + recurso y lo reutiliza;
//   - retirar sube la generacion, marca el handle muerto y borra la entrada;
//   - un cierre que capturo (handle, generacion) deja de ser usable;
//   - el flag `pending` sobrevive a la retirada porque la cadena lo comparte;
//   - el recurso se destruye exactamente una vez, fuera del registro.

#include "../Source/Plugin/Render/ModificationRenderRegistry.h"
#include "TestAssert.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>

namespace {

struct DummyResource {
  explicit DummyResource(int idIn) : id(idIn) { ++alive; }
  ~DummyResource() { --alive; }
  int id = 0;
  static std::atomic<int> alive;
};
std::atomic<int> DummyResource::alive{0};

void acquireReusesHandleAndResource() {
  renderMods::Registry<DummyResource> registry;
  auto first =
      registry.acquire("mod:1", std::make_unique<DummyResource>(7));
  CHECK(first);
  CHECK(first.handle->key == "mod:1");
  CHECK(first.handle->alive.load());
  CHECK(!first.handle->pending->load());
  CHECK(first.resource != nullptr && first.resource->id == 7);
  const auto generation = first.handle->generation.load();

  auto second =
      registry.acquire("mod:1", std::make_unique<DummyResource>(99));
  CHECK(second.handle == first.handle);
  CHECK(second.resource == first.resource);
  CHECK(registry.size() == 1);
  CHECK(DummyResource::alive.load() == 1);
  std::printf("V2 registro: handle reutilizado, generacion=%llu\n",
              static_cast<unsigned long long>(generation));
}

void retireInvalidatesLateCompletion() {
  renderMods::Registry<DummyResource> registry;
  auto lease = registry.acquire("mod:2", std::make_unique<DummyResource>(1));
  auto handle = lease.handle;
  const auto generation = handle->generation.load();
  auto pending = handle->pending;

  CHECK(renderMods::isUsable(handle, generation));

  // Un cierre captura el flag compartido; retirar la entrada no lo invalida.
  pending->store(true);

  auto retired = registry.retire("mod:2");
  CHECK(retired != nullptr);
  CHECK(retired->id == 1);
  CHECK(registry.size() == 0);
  CHECK(!handle->alive.load());
  CHECK(handle->generation.load() != generation);
  CHECK(!renderMods::isUsable(handle, generation));
  // El flag sigue vivo mientras la cadena lo retenga.
  CHECK(pending.use_count() >= 2);
  CHECK(pending->load());

  retired.reset();
  CHECK(DummyResource::alive.load() == 0);
  std::printf("V2 registro: retirada invalida el cierre tardio\n");
}

void retireAllClearsEverything() {
  renderMods::Registry<DummyResource> registry;
  auto a = registry.acquire("mod:a", std::make_unique<DummyResource>(1));
  auto b = registry.acquire("mod:b", std::make_unique<DummyResource>(2));
  CHECK(registry.size() == 2);
  CHECK(DummyResource::alive.load() == 2);

  auto retired = registry.retireAll();
  CHECK(retired.size() == 2);
  CHECK(registry.size() == 0);
  CHECK(!a.handle->alive.load());
  CHECK(!b.handle->alive.load());
  retired.clear();
  CHECK(DummyResource::alive.load() == 0);
  std::printf("V2 registro: retireAll invalida todos los handles\n");
}

void peekDoesNotCreate() {
  renderMods::Registry<DummyResource> registry;
  auto missing = registry.peek("mod:nope");
  CHECK(!missing);
  CHECK(registry.size() == 0);
}

} // namespace

int main() {
  acquireReusesHandleAndResource();
  retireInvalidatesLateCompletion();
  retireAllClearsEverything();
  peekDoesNotCreate();
  std::printf("V2 render modification registry OK\n");
  return 0;
}
