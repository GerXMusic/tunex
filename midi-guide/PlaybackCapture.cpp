// TuneX MIDI Guide - Copyright (C) 2026 Germán Aguirre (GerX). AGPL-3.0.
#include "PlaybackCapture.h"

#include <deque>
#include <map>

namespace midiGuideCapture
{
void PlaybackCapture::arm(Range requestedRange)
{
    jassert(requested.load() == 0 && !writing.load());
    range = requestedRange;
    events.clear();
    fifo.reset();
    rejected.store(false);
    sawAudio.store(false);
    if (++nextPass == 0)
        ++nextPass;
    requested.store(nextPass);
}

void PlaybackCapture::stop()
{
    requested.store(0);
}

bool PlaybackCapture::collect()
{
    const auto read = fifo.read(fifo.getNumReady());
    const auto append = [this](int start, int count)
    {
        if (events.size() + static_cast<std::size_t>(count) > maxEvents)
            rejected.store(true);
        if (!rejected.load())
            events.insert(events.end(), queue.begin() + start, queue.begin() + start + count);
    };
    append(read.startIndex1, read.blockSize1);
    append(read.startIndex2, read.blockSize2);
    // After stop(), a writer that already obtained the pass ID is the only
    // writer that can enqueue. Both atomics use sequential consistency.
    return !writing.load() && fifo.getNumReady() == read.blockSize1 + read.blockSize2;
}

void PlaybackCapture::process(juce::AudioPlayHead* playhead, int samples, double rate,
                              bool offline, const juce::MidiBuffer& midi) noexcept
{
    if (requested.load() == 0 || offline || samples <= 0)
        return;
    writing.store(true);
    const auto pass = requested.load();
    if (pass != 0 && !rejected.load())
    {
        const auto position = playhead == nullptr ? juce::Optional<juce::AudioPlayHead::PositionInfo>()
                                                  : playhead->getPosition();
        if (position && position->getIsPlaying())
        {
            const auto seconds = position->getTimeInSeconds();
            if (!seconds || !std::isfinite(*seconds) || !(rate > 0.0) ||
                position->getIsRecording() || position->getIsLooping())
            {
                rejected.store(true);
            }
            else
            {
                const double blockEnd = *seconds + samples / rate;
                if (audioPass != pass)
                {
                    audioPass = pass;
                    first.store(*seconds);
                }
                else if (std::abs(*seconds - previousEnd) >
                         std::max(samples, previousSamples) * 2.0 / rate)
                {
                    rejected.store(true);
                }
                previousEnd = blockEnd;
                previousSamples = samples;
                end.store(blockEnd);
                sawAudio.store(true);

                int examined = 0;
                for (const auto event : midi)
                {
                    if (++examined > queueSize)
                    {
                        rejected.store(true);
                        break;
                    }
                    if (event.numBytes != 3 || event.samplePosition < 0 ||
                        event.samplePosition >= samples)
                        continue;
                    const auto kind = event.data[0] & 0xf0;
                    if (kind != 0x80 && kind != 0x90)
                        continue;
                    const auto write = fifo.write(1);
                    if (write.blockSize1 == 0)
                    {
                        rejected.store(true);
                        break;
                    }
                    queue[static_cast<std::size_t>(write.startIndex1)] = {
                        *seconds + event.samplePosition / rate,
                        event.data[0], event.data[1], event.data[2]};
                }
            }
        }
    }
    writing.store(false);
}

bool PlaybackCapture::complete() const
{
    constexpr double sampleGridTolerance = 0.001;
    // D-417: con notas legibles, la pasada se exige de la primera al fin de la
    // última; si no se pudo inferir, rige el rango de ítems de C3.
    const double expectedBegin = range.noteBounded ? range.noteBegin : range.begin;
    const double expectedEnd = range.noteBounded ? range.noteEnd : range.end;
    return sawAudio.load() && !rejected.load() &&
        first.load() <= expectedBegin + sampleGridTolerance &&
        end.load() >= expectedEnd - sampleGridTolerance;
}

juce::String PlaybackCapture::diagnostic() const
{
    const double expectedBegin = range.noteBounded ? range.noteBegin : range.begin;
    const double expectedEnd = range.noteBounded ? range.noteEnd : range.end;
    return " audio=" + juce::String(started() ? 1 : 0) +
        " rejected=" + juce::String(failed() ? 1 : 0) +
        " block=" + juce::String(first.load(), 6) + ".." + juce::String(end.load(), 6) +
        " expected=" + juce::String(expectedBegin, 6) + ".." + juce::String(expectedEnd, 6) +
        (range.noteBounded ? " notes" : " items") +
        " events=" + juce::String(events.size());
}

bool PlaybackCapture::makeNotes(const reaperMidiGuide::Client& host, ReaProject* project,
                                GuideSource& guide) const
{
    std::map<int, std::deque<Event>> starts;
    for (const auto& event : events)
    {
        const int note = (event.status & 0x0f) * 128 + event.pitch;
        if ((event.status & 0xf0) == 0x90 && event.velocity != 0)
        {
            starts[note].push_back(event);
            continue;
        }
        const auto pending = starts.find(note);
        if (pending == starts.end() || pending->second.empty())
            continue;
        const auto start = pending->second.front();
        pending->second.pop_front();
        if (event.time <= start.time)
            continue;
        const double begin = host.quarterAt(project, start.time);
        const double finish = host.quarterAt(project, event.time);
        if (!std::isfinite(begin) || !std::isfinite(finish) || finish <= begin)
            return false;
        guide.notes.push_back({begin, finish, static_cast<float>(event.pitch),
                               start.velocity / 127.0f});
    }
    guide.normalise();
    return true;
}
}
