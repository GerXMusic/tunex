// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;
class HostTempoMap;

// Host audio, timeline and transport: the commands (play/pause/stop/seek), the
// host callbacks and the audio/timeline feeding. Moved out of MainComponent.cpp
// without changing any transport decision, coordinate conversion or ARA rule.
class HostTransportController
{
public:
  explicit HostTransportController(MainComponent &owner) : owner(owner) {}

  void play();
  void pause();
  void stop();
  void seek(double time, bool scrollToCursor = true);
  void jumpTransport(bool forward);
  void updatePlaybackPosition(double timeSeconds);
  void updateHostPlaybackState(bool hostIsPlaying);
  void notifyHostStopped();
  void updateHostLoopRange(double startSeconds, double endSeconds,
                           bool enabled, bool hasRange);
  void applyCachedHostLoopRange();

  // Defined in HostAudioTimeline.cpp: the audio and timeline feeding.
  void setHostAudio(const juce::AudioBuffer<float> &buffer, double sampleRate,
                    double timelineOffsetSeconds = 0.0);
  void beginLiveRecording(double sampleRate, double timelineOffsetSeconds);
  void appendLiveRecordingAudio(const juce::AudioBuffer<float> &buffer);
  void setTimelineDisplayOffset(double seconds);
  void updateHostAudioTimelineOffset(double timelineOffsetSeconds);
  void clearHostAudio();
  void focusTimelineRange(double startSeconds, double endSeconds);
  void updateHostTimelineState(double bpm, int numerator, int denominator);
  void updateHostTempoMap(std::shared_ptr<const HostTempoMap> tempoMap);

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(HostTransportController)
};
