// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <mutex>
#include <thread>

namespace spy
{
enum class Transport { unknown, stopped, playing, recording };
enum class Mode { unknown, realtime, prefetch, offline };
enum class Marker { none, processingStart, processingStop, firstBlock, play, stop, change };
constexpr auto unavailable = std::numeric_limits<double>::quiet_NaN();

struct Block
{
    Marker marker = Marker::none;
    Transport transport = Transport::unknown;
    Mode mode = Mode::unknown;
    std::uint64_t sequence = 0;
    int events = 0;
    int noteOn = 0;
    int noteOff = 0;
    int live = 0;
    double blockPpq = unavailable;
    double tempo = unavailable;
    double firstPpq = unavailable;
    double lastPpq = unavailable;
    double firstOffsetPpq = unavailable;
    double lastOffsetPpq = unavailable;
};

class Log
{
public:
    Log() = default;
    ~Log();

    void start();
    void close();
    void push(const Block& block) noexcept;

private:
    void writeLoop();

    static constexpr unsigned capacity = 8192;
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    std::array<Block, capacity> blocks;
    std::atomic<unsigned> readIndex{0};
    std::atomic<unsigned> writeIndex{0};
    std::atomic<unsigned> dropped{0};
    std::mutex mutex;
    std::condition_variable wake;
    bool closing = false;
    std::thread writer;
};
}
