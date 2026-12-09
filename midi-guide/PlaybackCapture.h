// TuneX MIDI Guide - Copyright (C) 2026 Germán Aguirre (GerX). AGPL-3.0.
#pragma once

#include "../Source/Models/MidiGuide.h"
#include "../Source/Plugin/ReaperMidiGuideLink.h"

#include <array>
#include <atomic>
#include <vector>

namespace midiGuideCapture
{
// One producer (processBlock) and one consumer (the message thread).
// The transport observer can stop the pass without a final audio block.
class PlaybackCapture
{
public:
    using Range = reaperMidiGuide::Client::CaptureRange;
    void arm(Range);
    void stop();
    bool collect();
    void process(juce::AudioPlayHead*, int samples, double rate,
                 bool offline, const juce::MidiBuffer&) noexcept;
    bool started() const { return sawAudio.load(); }
    bool failed() const { return rejected.load(); }
    bool complete() const;
    double firstTime() const { return first.load(); }
    double endTime() const { return end.load(); }
    juce::String diagnostic() const;
    bool makeNotes(const reaperMidiGuide::Client&, ReaProject*, GuideSource&) const;

private:
    struct Event
    {
        double time;
        unsigned char status, pitch, velocity;
    };

    static constexpr int queueSize = 32768;
    static constexpr std::size_t maxEvents = 500000;
    std::array<Event, queueSize> queue {};
    juce::AbstractFifo fifo{queueSize};
    std::vector<Event> events;
    Range range;
    std::atomic<unsigned> requested{0};
    unsigned nextPass = 0;
    std::atomic<bool> writing{false}, sawAudio{false}, rejected{false};
    std::atomic<double> first{0.0}, end{0.0};

    // Audio-thread-owned.
    unsigned audioPass = 0;
    double previousEnd = 0.0;
    int previousSamples = 0;
};
}
