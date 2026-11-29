// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../JuceHeader.h"

#include <algorithm>

// V4 (D-404): block-sized scratch for the non-ARA render path.
//
// The non-ARA path used to build `juce::AudioBuffer<float> dryBuffer` and
// `outputBuffer` on every processBlock(): two heap allocations and one extra
// full-block copy. The scratch is sized in prepareToPlay(); captureDry() only
// copies, so the steady state neither allocates nor frees. Growing can only
// happen if the host sends a block bigger than the one it prepared, which the
// host contract does not allow.
class NonAraBlockScratch {
public:
  void prepare(int channels, int samples) {
    channels = std::max(1, channels);
    samples = std::max(1, samples);
    if (buffer.getNumChannels() < channels ||
        buffer.getNumSamples() < samples) {
      buffer.setSize(std::max(channels, buffer.getNumChannels()),
                     std::max(samples, buffer.getNumSamples()));
      buffer.clear();
    }
  }

  // Copies the host block and returns the scratch holding the dry signal.
  juce::AudioBuffer<float> &captureDry(const juce::AudioBuffer<float> &host) {
    const int channels = host.getNumChannels();
    const int samples = host.getNumSamples();
    if (buffer.getNumChannels() < channels || buffer.getNumSamples() < samples)
      prepare(channels, samples);
    for (int ch = 0; ch < channels; ++ch)
      buffer.copyFrom(ch, 0, host, ch, 0, samples);
    return buffer;
  }

  const juce::AudioBuffer<float> &get() const { return buffer; }

private:
  juce::AudioBuffer<float> buffer;
};
