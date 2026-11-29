// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.


#include "../PluginProcessor.h"
#include <cmath>
#include <limits>

void PitchNetAudioProcessor::startPluginPreview(double startSeconds,
                                                double endSeconds) {
  pluginPreview.startSeconds.store(std::max(0.0, startSeconds));
  pluginPreview.endSeconds.store(std::max(0.0, endSeconds));
  pluginPreview.restart.store(true);
  pluginPreview.active.store(true);
}

void PitchNetAudioProcessor::stopPluginPreview() {
  pluginPreview.active.store(false);
}

void PitchNetAudioProcessor::startPluginAudition(
    const juce::AudioBuffer<float> &buffer, double sampleRate,
    bool wholeSegment) {
  if (buffer.getNumSamples() <= 0)
    return;

  // Drag and piano-key audition buffers are produced at the Project's sample
  // rate, which is not necessarily the current host rate (for example after a
  // session-rate change or when restoring captured state). The audio-thread
  // loop below deliberately uses integer cursors, so publish host-rate audio
  // here rather than letting one source sample incorrectly equal one host
  // sample.
  const double sourceRate =
      std::isfinite(sampleRate) && sampleRate > 0.0 ? sampleRate : 44100.0;
  const double targetRate =
      std::isfinite(hostSampleRate) && hostSampleRate > 0.0
          ? hostSampleRate
          : sourceRate;
  auto preview = std::make_shared<juce::AudioBuffer<float>>();

  if (juce::approximatelyEqual(sourceRate, targetRate)) {
    preview->makeCopyOf(buffer);
  } else {
    const int sourceSamples = buffer.getNumSamples();
    const auto scaledLength = static_cast<juce::int64>(std::llround(
        static_cast<double>(sourceSamples) * targetRate / sourceRate));
    const int outputSamples = static_cast<int>(juce::jlimit<juce::int64>(
        1, std::numeric_limits<int>::max(), scaledLength));
    preview->setSize(buffer.getNumChannels(), outputSamples);

    const double sourceStep = sourceRate / targetRate;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
      const auto *source = buffer.getReadPointer(channel);
      auto *output = preview->getWritePointer(channel);
      for (int sample = 0; sample < outputSamples; ++sample) {
        const double sourcePosition = std::min(
            static_cast<double>(sourceSamples - 1), sample * sourceStep);
        const int left = static_cast<int>(sourcePosition);
        const int right = std::min(sourceSamples - 1, left + 1);
        const float fraction = static_cast<float>(sourcePosition - left);
        output[sample] =
            source[left] + fraction * (source[right] - source[left]);
      }
    }
  }

  pluginAuditionSeamless.store(!wholeSegment);
  std::atomic_store(&pluginAuditionBuffer, std::move(preview));
  pluginPreview.restart.store(true);
  pluginPreview.active.store(true);
}

void PitchNetAudioProcessor::stopPluginAudition() {
  std::atomic_store(&pluginAuditionBuffer,
                    std::shared_ptr<juce::AudioBuffer<float>>{});
  stopPluginPreview();
}

bool PitchNetAudioProcessor::processPluginPreview(
    juce::AudioBuffer<float> &buffer) {
  if (!pluginPreview.active.load()) {
    pluginAuditionSounding = false;
    return false;
  }

  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();

  // A fresh preview request restarts playback from the start of the range.
  if (pluginPreview.restart.exchange(false))
    pluginPreviewCursor = 0;

  if (auto audition = std::atomic_load(&pluginAuditionBuffer)) {
    buffer.clear();
    if (audition != activePluginAuditionBuffer) {
      // Only hand off from a buffer that is still sounding, never from one
      // left over from a stopped audition.
      previousPluginAuditionBuffer =
          pluginAuditionSounding ? activePluginAuditionBuffer : nullptr;
      previousPluginAuditionCursor = pluginAuditionCursor;
      previousPluginAuditionSeamless = activePluginAuditionSeamless;
      activePluginAuditionBuffer = audition;
      activePluginAuditionSeamless = pluginAuditionSeamless.load();
      pluginAuditionCursor = 0;
      if (!activePluginAuditionSeamless && previousPluginAuditionBuffer &&
          previousPluginAuditionBuffer->getNumSamples() > 0 &&
          audition->getNumSamples() > 0) {
        // Drag feedback: a pitch change swaps the rendering but keeps the
        // repetition going at the same point of the segment.
        const double relative =
            static_cast<double>(previousPluginAuditionCursor) /
            static_cast<double>(previousPluginAuditionBuffer->getNumSamples());
        pluginAuditionCursor = juce::jlimit<juce::int64>(
            0, audition->getNumSamples() - 1,
            static_cast<juce::int64>(relative * audition->getNumSamples()));
      }
      pluginAuditionTransitionTotal = 4096;
      pluginAuditionTransitionRemaining =
          previousPluginAuditionBuffer ? pluginAuditionTransitionTotal : 0;
    }

    const int sourceSamples = activePluginAuditionBuffer->getNumSamples();
    const int sourceChannels = activePluginAuditionBuffer->getNumChannels();
    if (sourceSamples <= 0 || sourceChannels <= 0)
      return true;

    // Audition snippets are normally mono.  A host still supplies a stereo
    // (or wider) output buffer, so mirror a mono snippet to every output
    // channel instead of leaving everything after channel 0 silent.
    const int channels = sourceChannels == 1
                             ? numChannels
                             : std::min(numChannels, sourceChannels);

    // A seamless loop crossfades its tail into its head; drag feedback
    // (seamless == false) wraps straight back to the start.
    auto renderLoopSample = [](const juce::AudioBuffer<float> &source,
                               juce::int64 cursor, int channel, bool seamless) {
      const int length = source.getNumSamples();
      const int overlap = seamless ? std::min(8192, std::max(1, length / 2)) : 0;
      const int overlapStart = length - overlap;
      const int position = static_cast<int>(cursor);
      float value = source.getSample(channel, position);
      if (overlap > 0 && position >= overlapStart) {
        const float t = static_cast<float>(position - overlapStart) / overlap;
        value = value * std::cos(t * juce::MathConstants<float>::halfPi) +
                source.getSample(channel, position - overlapStart) *
                    std::sin(t * juce::MathConstants<float>::halfPi);
      }
      return value;
    };
    auto advanceLoopCursor = [](const juce::AudioBuffer<float> &source,
                                juce::int64 &cursor, bool seamless) {
      const int length = source.getNumSamples();
      const int overlap = seamless ? std::min(8192, std::max(1, length / 2)) : 0;
      if (++cursor >= length)
        cursor -= length - overlap;
    };

    for (int sample = 0; sample < numSamples; ++sample) {
      for (int ch = 0; ch < channels; ++ch) {
        const int sourceChannel = sourceChannels == 1 ? 0 : ch;
        float value = renderLoopSample(*activePluginAuditionBuffer,
                                       pluginAuditionCursor, sourceChannel,
                                       activePluginAuditionSeamless);
        if (pluginAuditionTransitionRemaining > 0 &&
            previousPluginAuditionBuffer &&
            (previousPluginAuditionBuffer->getNumChannels() == 1 ||
             ch < previousPluginAuditionBuffer->getNumChannels())) {
          const int previousSourceChannel =
              previousPluginAuditionBuffer->getNumChannels() == 1 ? 0 : ch;
          const float oldValue = renderLoopSample(
              *previousPluginAuditionBuffer, previousPluginAuditionCursor,
              previousSourceChannel, previousPluginAuditionSeamless);
          const float t = 1.0f - static_cast<float>(pluginAuditionTransitionRemaining) /
                                      static_cast<float>(pluginAuditionTransitionTotal);
          value = oldValue * std::cos(t * juce::MathConstants<float>::halfPi) +
                  value * std::sin(t * juce::MathConstants<float>::halfPi);
        }
        buffer.setSample(ch, sample, value);
      }
      advanceLoopCursor(*activePluginAuditionBuffer, pluginAuditionCursor,
                        activePluginAuditionSeamless);
      if (pluginAuditionTransitionRemaining > 0 && previousPluginAuditionBuffer)
        advanceLoopCursor(*previousPluginAuditionBuffer,
                          previousPluginAuditionCursor,
                          previousPluginAuditionSeamless);
      if (pluginAuditionTransitionRemaining > 0)
        --pluginAuditionTransitionRemaining;
    }
    pluginAuditionSounding = true;
    return true;
  }
  pluginAuditionSounding = false;

  if (!realtimeProcessor.isReady())
    return false;

  const double sr = hostSampleRate > 0.0 ? hostSampleRate : 44100.0;
  const auto startSample = static_cast<juce::int64>(
      std::llround(pluginPreview.startSeconds.load() * sr));
  const auto endSample = static_cast<juce::int64>(
      std::llround(pluginPreview.endSeconds.load() * sr));
  const juce::int64 total = endSample - startSample;

  // Active but nothing (more) to play: hold silence until re-triggered or
  // stopped. This mirrors the ARA editor renderer's play-once behaviour.
  buffer.clear();
  if (total <= 0 || pluginPreviewCursor >= total)
    return true;

  // Read the synthesized timeline at the absolute preview position. isPlaying
  // is false so the realtime processor treats this as a one-shot render and
  // does not disturb its streaming cursor.
  const juce::int64 readStart = startSample + pluginPreviewCursor;
  juce::AudioPlayHead::PositionInfo pos;
  pos.setTimeInSamples(readStart);
  pos.setTimeInSeconds(static_cast<double>(readStart) / sr);
  pos.setIsPlaying(false);

  // V4 (D-404): the silent input is prepared in prepareToPlay() and the
  // renderer writes straight into the host buffer. Before this, every preview
  // block allocated two buffers and copied the result.
  if (pluginPreviewSilentInput.getNumChannels() < numChannels ||
      pluginPreviewSilentInput.getNumSamples() < numSamples) {
    pluginPreviewSilentInput.setSize(
        std::max(numChannels, pluginPreviewSilentInput.getNumChannels()),
        std::max(numSamples, pluginPreviewSilentInput.getNumSamples()));
    pluginPreviewSilentInput.clear();
  }
  if (!realtimeProcessor.processBlock(pluginPreviewSilentInput, buffer, &pos))
    return true; // not ready / no data -> silence

  const int toCopy = static_cast<int>(
      std::min<juce::int64>(numSamples, total - pluginPreviewCursor));
  if (toCopy < numSamples) {
    for (int ch = 0; ch < numChannels; ++ch)
      buffer.clear(ch, toCopy, numSamples - toCopy);
  }

  pluginPreviewCursor += toCopy;
  return true;
}
