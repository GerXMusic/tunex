// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#include "SpyLog.h"

#include <windows.h>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>

namespace spy
{
namespace
{
const char* name(Transport transport)
{
    switch (transport)
    {
        case Transport::unknown: return "unknown";
        case Transport::stopped: return "stopped";
        case Transport::playing: return "playing";
        case Transport::recording: return "recording";
    }
    return "unknown";
}

const char* name(Mode mode)
{
    switch (mode)
    {
        case Mode::unknown: return "unknown";
        case Mode::realtime: return "realtime";
        case Mode::prefetch: return "prefetch";
        case Mode::offline: return "offline";
    }
    return "unknown";
}

const char* name(Marker marker)
{
    switch (marker)
    {
        case Marker::none: return "midi";
        case Marker::processingStart: return "processing_start";
        case Marker::processingStop: return "processing_stop";
        case Marker::firstBlock: return "first_block";
        case Marker::play: return "play";
        case Marker::stop: return "stop";
        case Marker::change: return "change";
    }
    return "unknown";
}

void value(std::ostream& out, double number)
{
    if (std::isfinite(number))
        out << number;
    else
        out << "NA";
}

void range(std::ostream& out, double first, double last)
{
    value(out, first);
    out << "..";
    value(out, last);
}

void append(HANDLE file, std::string line)
{
    line += "\r\n";
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}
}

Log::~Log()
{
    close();
}

void Log::start()
{
    if (writer.joinable())
        return;
    closing = false;
    writer = std::thread(&Log::writeLoop, this);
}

void Log::close()
{
    if (!writer.joinable())
        return;

    {
        std::lock_guard<std::mutex> lock(mutex);
        closing = true;
    }
    wake.notify_one();
    writer.join();
}

void Log::push(const Block& block) noexcept
{
    const auto index = writeIndex.load(std::memory_order_relaxed);
    const auto next = (index + 1) % capacity;
    if (next == readIndex.load(std::memory_order_acquire))
    {
        dropped.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    blocks[index] = block;
    writeIndex.store(next, std::memory_order_release);
}

void Log::writeLoop()
{
    std::error_code error;
    const auto* temp = _wgetenv(L"TEMP");
    const auto directory = temp && *temp ? std::filesystem::path(temp)
                                         : std::filesystem::temp_directory_path(error);
    if (error)
        return;

    const auto path = directory / L"tunex-spy.log";
    // FILE_APPEND_DATA sin FILE_WRITE_DATA: un WriteFile por línea, incluso entre procesos.
    const auto file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;

    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto instance = std::chrono::duration_cast<std::chrono::microseconds>(now).count();
    const auto prefix = "format=VST3 pid=" + std::to_string(GetCurrentProcessId())
                      + " instance=" + std::to_string(instance);
    append(file, prefix + " mark=load track_name=\"no disponible\" track_color=\"no disponible\"");

    for (;;)
    {
        bool stop;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait_for(lock, std::chrono::milliseconds(25), [this] { return closing; });
            stop = closing;
        }

        auto index = readIndex.load(std::memory_order_relaxed);
        const auto end = writeIndex.load(std::memory_order_acquire);
        while (index != end)
        {
            const auto block = blocks[index];
            index = (index + 1) % capacity;
            readIndex.store(index, std::memory_order_release);

            std::ostringstream line;
            line.imbue(std::locale::classic());
            line << std::setprecision(12) << prefix << " mark=" << name(block.marker)
                 << " block=" << block.sequence << " mode=" << name(block.mode)
                 << " transport=" << name(block.transport) << " events=" << block.events
                 << " note_on=" << block.noteOn << " note_off=" << block.noteOff
                 << " live=" << block.live << " ppq=";
            range(line, block.firstPpq, block.lastPpq);
            line << " ppq_from_offset=";
            range(line, block.firstOffsetPpq, block.lastOffsetPpq);
            line << " block_ppq=";
            value(line, block.blockPpq);
            line << " tempo=";
            value(line, block.tempo);
            append(file, line.str());
        }

        if (const auto lost = dropped.exchange(0, std::memory_order_relaxed))
            append(file, prefix + " mark=overflow dropped_blocks=" + std::to_string(lost));
        if (stop)
            break;
    }

    append(file, prefix + " mark=unload");
    CloseHandle(file);
}
}
