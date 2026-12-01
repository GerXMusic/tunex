// TuneX - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#if JUCE_WINDOWS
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
    juce::String trackName(const Owner&) const;
    int trackOrdinal(const Owner&) const;

    juce::String read(const juce::String& key) const;
    void write(const juce::String& key, const juce::String& value) const;
    void erase(const juce::String& key) const;

private:
    template <typename Function> Function api(const char*) const;
    juce::String validatedGuid(ReaProject*, MediaTrack*) const;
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
