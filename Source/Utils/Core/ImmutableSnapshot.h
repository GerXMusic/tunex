// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../JuceHeader.h"

#include <array>
#include <atomic>
#include <memory>

// Immutable publication shared by the audio paths (V3/D-403, V4/D-404).
//
// Writers prepare a complete payload away from any shared section and then swap
// one atomic pointer. The render path performs a single acquire load: no lock,
// no wait and no allocation. The writer keeps the current payload plus the
// previous kRetainedSnapshots payloads alive, so a reader that loaded the
// pointer immediately before a swap still dereferences a live object while it
// finishes its block; a payload is only destroyed once kRetainedSnapshots newer
// publications have replaced it.
//
// The audio path never owns a shared_ptr, so it can never be the one that
// destroys a payload: deallocation always happens on the writer thread.
//
// This header lives in Utils/Core because both Audio (the non-ARA realtime
// cache) and Plugin (the ARA processed audio) publish through it, and Audio may
// not include Plugin.
namespace snapshot_publication {

template <typename T>
class SnapshotSlot {
public:
  static constexpr size_t kRetainedSnapshots = 3;

  SnapshotSlot() = default;
  SnapshotSlot(const SnapshotSlot &) = delete;
  SnapshotSlot &operator=(const SnapshotSlot &) = delete;

  // RT: the only call the render path makes. Lock-free, allocation-free.
  // Returns nullptr until the first publication.
  const T *loadForAudio() const noexcept {
    return published.load(std::memory_order_acquire);
  }

  // Message thread (render completion, persistence): a strong reference to the
  // current publication. Taking this never blocks audio.
  std::shared_ptr<const T> acquire() const {
    const juce::SpinLock::ScopedLockType lock(ownedLock);
    return owned;
  }

  // Message thread: swap in a fully prepared payload. The critical section is
  // one shared_ptr move plus one atomic store; the old payload is retired
  // outside it.
  void publish(std::shared_ptr<const T> next) {
    const T *rawNext = next.get();
    {
      const juce::SpinLock::ScopedLockType lock(ownedLock);
      retired[retireIndex] = std::move(owned);
      retireIndex = (retireIndex + 1) % retired.size();
      owned = std::move(next);
      published.store(rawNext, std::memory_order_release);
    }
  }

  // Message thread: drop the publication and every retained payload. Only safe
  // once no render thread can load it any more (host stopped, resources being
  // released).
  void clear() {
    const juce::SpinLock::ScopedLockType lock(ownedLock);
    published.store(nullptr, std::memory_order_release);
    owned.reset();
    for (auto &payload : retired)
      payload.reset();
  }

  bool hasValue() const noexcept { return loadForAudio() != nullptr; }

private:
  // Writer-only guard: serialises publish() against acquire() and keeps the
  // owned pointers consistent. The audio path never takes it.
  mutable juce::SpinLock ownedLock;
  std::shared_ptr<const T> owned;
  std::array<std::shared_ptr<const T>, kRetainedSnapshots> retired;
  size_t retireIndex = 0;
  std::atomic<const T *> published{nullptr};
};

} // namespace snapshot_publication
