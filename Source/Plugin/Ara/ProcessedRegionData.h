// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

// V6 (D-406): the immutable payload published for one ARA modification, moved
// out of PitchNetAudioModification.h so it has no ARA types and a unit test can
// measure the copies it makes.
//
// Why the move overload matters: publishing used to copy the rendered buffer
// once to build the payload and the caller had already built it with
// `Project::buildPublishAudio()` (another full copy). Moving the buffer the
// caller owns into the payload removes the second copy of a multi-megabyte
// region, and the payload is immutable once published, so nothing else can be
// holding that buffer.
namespace ara_publication {

struct ProcessedRegionData {
    juce::AudioBuffer<float> audio;
    double sampleRate = 0.0;
    juce::int64 startSampleInModification = 0;

    juce::AudioFormatManager thumbnailFormatManager;
    juce::AudioThumbnailCache thumbnailCache{8};
    juce::AudioThumbnail thumbnail;

    ProcessedRegionData() : thumbnail(128, thumbnailFormatManager, thumbnailCache) {
        thumbnailFormatManager.registerBasicFormats();
    }

    // The payload is immutable after publication: no copies, no moves.
    ProcessedRegionData(const ProcessedRegionData &) = delete;
    ProcessedRegionData &operator=(const ProcessedRegionData &) = delete;

    // Copying path (a caller that must keep its buffer: the clone of an
    // existing modification).
    void setAudio(const juce::AudioBuffer<float> &buffer, double sampleRateIn,
                  juce::int64 startSampleInModificationIn) {
        juce::AudioBuffer<float> copy;
        copy.makeCopyOf(buffer);
        adoptAudio(std::move(copy), sampleRateIn, startSampleInModificationIn);
    }

    // V6 (D-406): the owner gives the buffer up; no copy is made.
    void setAudio(juce::AudioBuffer<float> &&buffer, double sampleRateIn,
                  juce::int64 startSampleInModificationIn) {
        adoptAudio(std::move(buffer), sampleRateIn, startSampleInModificationIn);
    }

    void clear() {
        audio.setSize(0, 0);
        sampleRate = 0.0;
        startSampleInModification = 0;
        thumbnail.clear();
    }

    bool hasAudio() const {
        return audio.getNumSamples() > 0 && sampleRate > 0.0;
    }

private:
    void adoptAudio(juce::AudioBuffer<float> &&buffer, double sampleRateIn,
                    juce::int64 startSampleInModificationIn) {
        audio = std::move(buffer);
        sampleRate = sampleRateIn;
        startSampleInModification = startSampleInModificationIn;
        thumbnail.reset(audio.getNumChannels(), sampleRate,
                        audio.getNumSamples());
        thumbnail.addBlock(0, audio, 0, audio.getNumSamples());
    }
};

} // namespace ara_publication
