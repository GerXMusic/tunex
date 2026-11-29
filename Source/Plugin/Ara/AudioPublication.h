// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../../JuceHeader.h"
#include "../../Utils/Core/ImmutableSnapshot.h"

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

// V4 (D-404): the immutable publication lives in Utils/Core so the non-ARA
// realtime cache can use the same mechanism without Audio including Plugin.
template <typename T>
using SnapshotSlot = snapshot_publication::SnapshotSlot<T>;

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
