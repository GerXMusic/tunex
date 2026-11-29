// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// V1 (baseline): probes shared by the characterization tests.
//
// These are instruments, not oracles. They measure:
//   - CRT heap block/byte deltas between two points (allocations performed by
//     `operator new` and by `malloc`, which is what juce::AudioBuffer and
//     juce::HeapBlock use);
//   - the number of OS threads owned by this process.
//
// The heap probe is Windows-only because it walks the CRT heap through
// `_get_heap_handle()` + `HeapWalk`; on other platforms it returns zeros and the
// caller must treat the measurement as unavailable instead of "zero
// allocations". Nothing in production depends on this header.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

#if defined(_WIN32)
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <heapapi.h>
#include <malloc.h>
#include <tlhelp32.h>
#endif

namespace v1probe {

struct HeapSnapshot
{
    bool available = false;
    long long blocks = 0;
    long long bytes = 0;
};

inline HeapSnapshot sampleHeap()
{
    HeapSnapshot snapshot;
#if defined(_WIN32)
    HANDLE heap = reinterpret_cast<HANDLE>(_get_heap_handle());
    if (heap == nullptr)
        return snapshot;

    PROCESS_HEAP_ENTRY entry{};
    if (!HeapLock(heap))
        return snapshot;

    snapshot.available = true;
    while (HeapWalk(heap, &entry))
    {
        if (entry.wFlags & PROCESS_HEAP_ENTRY_BUSY)
        {
            ++snapshot.blocks;
            snapshot.bytes += static_cast<long long>(entry.cbData);
        }
    }
    HeapUnlock(heap);
#endif
    return snapshot;
}

// Signed delta between two snapshots. Negative block counts are legitimate: a
// `free` can merge a block and the walking total drops.
struct HeapDelta
{
    bool available = false;
    long long blocks = 0;
    long long bytes = 0;
};

inline HeapDelta between(const HeapSnapshot &before, const HeapSnapshot &after)
{
    HeapDelta delta;
    delta.available = before.available && after.available;
    if (delta.available)
    {
        delta.blocks = after.blocks - before.blocks;
        delta.bytes = after.bytes - before.bytes;
    }
    return delta;
}

// Threads owned by this process. -1 = not measurable on this platform.
inline int countProcessThreads()
{
#if defined(_WIN32)
    const DWORD pid = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return -1;

    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    int count = 0;
    if (Thread32First(snapshot, &entry))
    {
        do
        {
            if (entry.th32OwnerProcessID == pid)
                ++count;
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return count;
#else
    return -1;
#endif
}

inline void printHeapDelta(const char *label, const HeapDelta &delta)
{
    if (!delta.available)
    {
        std::printf("%-34s allocations: NO MEDIBLE en esta plataforma\n", label);
        return;
    }
    std::printf("%-34s bloques=%+lld bytes=%+lld\n", label, delta.blocks,
                delta.bytes);
}

} // namespace v1probe
