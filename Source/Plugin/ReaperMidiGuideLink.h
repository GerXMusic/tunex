// TuneX - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <vector>

#if JUCE_WINDOWS || JUCE_MAC
struct ReaProject;
struct MediaTrack;
struct MediaItem_Take;

namespace reaperMidiGuide
{
constexpr juce::uint32 heartbeatLifetimeMs = 2000;
// Main-thread-only view of the official Cockos API from this FX's host
// application. No fallback to the active tab.
class Client final : public juce::VST3ClientExtensions
{
public:
    struct Owner
    {
        ReaProject* project = nullptr;
        juce::String trackGuid;
        MediaTrack* track = nullptr;
    };

    struct CaptureRange
    {
        double begin = 0.0;
        double end = 0.0;
        bool valid = false;
        juce::String signature;
        // Rangos D-417: primera nota al fin de la última, en segundos de
        // proyecto. Si no se puede inferir, `noteBounded` queda falso y la
        // regla C3 usa begin/end de los ítems.
        double noteBegin = 0.0;
        double noteEnd = 0.0;
        bool noteBounded = false;
    };

    struct ProjectNote
    {
        double startQuarter = 0.0;
        double endQuarter = 0.0;
        int pitch = 60;
        double velocity = 0.0;
    };

    struct ProjectNotes
    {
        std::vector<ProjectNote> notes;
        int midiItems = 0;
        int mutedItems = 0;
        int mutedNotes = 0;
        bool valid = false;
        juce::String error;
    };

    ~Client() override;
    void setIHostApplication(Steinberg::FUnknown*) override;
    Owner owner() const;
    juce::StringArray uniqueTrackGuids(ReaProject*) const;
    void markProjectDirty(ReaProject*) const;
    int playState(ReaProject*) const;
    int projectRevision(ReaProject*) const;
    double quarterAt(ReaProject*, double seconds) const;
    CaptureRange captureRange(const Owner&) const;
    ProjectNotes readTrackNotes(const Owner&) const;
    juce::String trackName(const Owner&) const;
    int trackOrdinal(const Owner&) const;

    juce::String read(const juce::String& key) const;
    void write(const juce::String& key, const juce::String& value) const;
    void erase(const juce::String& key) const;

private:
    template <typename Function> Function api(const char*) const;
    juce::String validatedGuid(ReaProject*, MediaTrack*) const;
    bool readTakeNotes(MediaItem_Take*, std::vector<ProjectNote>&, int& mutedNotes) const;
    Steinberg::FUnknown* application = nullptr;
};

juce::String routeKey(ReaProject*);
juce::String activeSession(const Client&, ReaProject*, juce::uint32 now);
juce::String presenceKey(const juce::String& session, const juce::String& guid);
juce::String commitKey(const juce::String& session, const juce::String& guid,
                       const juce::String& origin);
juce::String formatPresence(const juce::String& session, const juce::String& guid,
                            const juce::String& instance, const juce::String& label,
                            juce::uint32 stamp);
juce::String readPresence(const Client&, const juce::String& session,
                          const juce::String& guid, juce::uint32 now);
} // namespace reaperMidiGuide
#endif
