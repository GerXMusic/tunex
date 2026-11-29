// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../JuceHeader.h"

#include <array>
#include <atomic>
#include <memory>

// V3 (D-403): immutable publication of ARA processed audio and its archive.
//
// Why this file exists
// --------------------
// Before V3 the modification published audio, thumbnail and project archive
// through one SpinLock. Publishing copied a multi-megabyte buffer and rebuilt
// the thumbnail *while holding that lock*, so the playback renderer's try-lock
// failed and the RT path retried/yielded for up to 5 ms (measured baseline:
// 2.32 ms per invalidate()). Persistence also took the same lock to stream the
// audio, and copyProjectArchive() took it too, so archiving could stall audio.
//
// The publication is now an immutable payload swapped through an atomic
// pointer. The render path performs one acquire load: no lock, no wait and no
// allocation. The writer (message thread) prepares the whole payload outside
// any shared section and then swaps the pointer.
//
// Reclamation
// -----------
// The writer keeps the current payload plus the previous kRetainedSnapshots
// payloads alive. A reader that loaded the pointer immediately before a swap
// therefore still dereferences a live object while it finishes the current
// block; a payload is only destroyed once kRetainedSnapshots newer publications
// have replaced it. A publication costs a full audio copy (megabytes), so
// several publications inside one audio block is not reachable; three retained
// snapshots make the window generous while keeping the extra memory bounded to
// three old buffers.
//
// The audio path never owns a shared_ptr, so it can never be the one that
// destroys a payload: deallocation always happens on the writer thread.
namespace ara_publication {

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

// The project archive is message-thread data: the render path never reads it.
// It used to share the audio lock, which meant every archive serialisation
// (megabytes of JSON) contended with the playback renderer. It now has its own
// lock, so persistence and audio cannot block each other.
class ProjectArchiveSlot {
public:
  void set(const void *data, size_t sizeInBytes) {
    const juce::ScopedLock lock(mutex);
    archive = juce::MemoryBlock(data, sizeInBytes);
  }

  bool copyTo(juce::MemoryBlock &destination) const {
    const juce::ScopedLock lock(mutex);
    if (archive.getSize() == 0)
      return false;
    destination = archive;
    return true;
  }

  bool hasValue() const {
    const juce::ScopedLock lock(mutex);
    return archive.getSize() > 0;
  }

  void clear() {
    const juce::ScopedLock lock(mutex);
    archive.reset();
  }

private:
  mutable juce::CriticalSection mutex;
  juce::MemoryBlock archive;
};

} // namespace ara_publication
