// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../JuceHeader.h"

#include <cmath>
#include <cstdint>
#include <memory>

// 0.4.1 (V1): one coherent publication for every buffer audition. The host
// render path used to read the buffer, the loop mode and the source as separate
// atomics, so a block could mix a new buffer with the previous mode or start a
// new request at the previous request's cursor. Publishing them together makes
// the hand-off atomic without adding locks to the callback.
enum class AuditionKind : int {
  None = 0,
  DraggedSegment = 1,
  PianoKey = 2,
  NoteSelection = 3
};

struct AuditionClip {
  juce::AudioBuffer<float> buffer;
  double sampleRate = 44100.0;
  bool seamless = true;
  AuditionKind kind = AuditionKind::None;
  std::uint64_t serial = 0;
};

using AuditionClipPtr = std::shared_ptr<const AuditionClip>;

// Cursor where a newly published clip must start on the render thread.
//   * Only a drag feedback replaced by another drag rendering keeps the
//     repetition going at the same relative point of the segment (that is the
//     drag's own continuity).
//   * Any other hand-off starts at the very first sample: a new key, a new
//     selection or a switch between voice and key never inherits the cursor of
//     the audition it replaces.
inline juce::int64 auditionStartCursor(AuditionKind previousKind,
                                       AuditionKind nextKind,
                                       juce::int64 previousPosition,
                                       int previousLength, int nextLength) {
  if (previousKind != AuditionKind::DraggedSegment ||
      nextKind != AuditionKind::DraggedSegment || previousLength <= 0 ||
      nextLength <= 0)
    return 0;

  const double relative = static_cast<double>(previousPosition) /
                          static_cast<double>(previousLength);
  return juce::jlimit<juce::int64>(
      0, nextLength - 1,
      static_cast<juce::int64>(relative * static_cast<double>(nextLength)));
}

// A dry, phase-continuous tone for the piano keys. The buffer covers a whole
// number of cycles of the requested frequency (the exact frequency is
// `cycles * sampleRate / length`), so looping from the last sample back to the
// first keeps the phase continuous. There is deliberately no per-loop fade:
// a held key must not pulse every buffer. The short attack and release live in
// the render path, not in the tone.
inline int dryToneLengthSamples(double frequencyHz, double sampleRate,
                                double minimumSeconds) {
  if (!(frequencyHz > 0.0) || !(sampleRate > 0.0))
    return 0;
  const double minimumSamples =
      juce::jmax(2.0, sampleRate * juce::jmax(0.001, minimumSeconds));
  // Choose an integer number of cycles near the requested duration and then
  // the exact buffer length for that many cycles. This keeps the wrap phase
  // continuous while the tuning error is at most half a cycle over the whole
  // buffer (a few hundredths of a Hz at 1 s), far below a cent.
  const double cycles =
      juce::jmax(1.0, std::round(minimumSamples * frequencyHz / sampleRate));
  return static_cast<int>(
      juce::jmax(2.0, std::round(cycles * sampleRate / frequencyHz)));
}

inline void writeDryTone(juce::AudioBuffer<float> &buffer, double frequencyHz,
                         double sampleRate, float amplitude) {
  const int length = buffer.getNumSamples();
  if (length <= 0 || buffer.getNumChannels() <= 0 || !(frequencyHz > 0.0) ||
      !(sampleRate > 0.0))
    return;

  const double cycles = juce::jmax(
      1.0, std::round(static_cast<double>(length) * frequencyHz / sampleRate));
  const double phaseStep =
      juce::MathConstants<double>::twoPi * cycles / static_cast<double>(length);
  for (int i = 0; i < length; ++i) {
    const float value = amplitude * static_cast<float>(
                                        std::sin(phaseStep * i));
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
      buffer.setSample(ch, i, value);
  }
}

// The release the render path applies when a held audition is stopped. Short
// enough to read as a natural key/voice release and long enough to avoid a
// click, without any reverb or repeat.
inline int auditionReleaseSamples(double sampleRate) {
  const double rate = sampleRate > 0.0 ? sampleRate : 44100.0;
  return juce::jlimit(1, 4096, static_cast<int>(std::round(0.005 * rate)));
}

// Source channel for an output channel. A mono fragment is copied to L/R
// equally; a stereo fragment keeps its own pair. Wider sources clamp to the
// last channel available (the output is at most stereo in these paths).
inline int auditionSourceChannelForOutput(int sourceChannels,
                                          int outputChannel) {
  if (sourceChannels <= 1)
    return 0;
  return juce::jlimit(0, sourceChannels - 1, outputChannel);
}
