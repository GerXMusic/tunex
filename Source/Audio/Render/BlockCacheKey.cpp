// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "BlockCacheKey.h"

namespace blockCache {

std::uint64_t hashSourceWaveform(const juce::AudioBuffer<float> &buffer,
                                 int sampleRate)
{
    if (buffer.getNumSamples() <= 0)
        return 0;
    std::uint64_t hash = fnv1a64(nullptr, 0);
    const std::int32_t meta[2] = {buffer.getNumChannels(), sampleRate};
    hash = fnv1a64(meta, sizeof(meta), hash);
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        hash = hashFloats(buffer.getReadPointer(channel),
                          static_cast<std::size_t>(buffer.getNumSamples()),
                          hash);
    return hash;
}

std::uint64_t computeBlockParamsHash(const Project &project,
                                     int blockStartFrame, int blockEndFrame)
{
    std::vector<float> values;
    values.reserve(64);
    const auto add = [&values](float value) { values.push_back(value); };

    add(project.getGlobalPitchOffset());
    add(project.getFormantShift());

    for (const auto &note : project.getNotes())
    {
        if (note.isRest())
            continue;
        const bool overlapsDestination =
            note.getStartFrame() < blockEndFrame &&
            note.getEndFrame() > blockStartFrame;
        const bool overlapsSource =
            note.getSrcStartFrame() < blockEndFrame &&
            note.getSrcEndFrame() > blockStartFrame;
        if (!overlapsDestination && !overlapsSource)
            continue;

        add(static_cast<float>(note.getStartFrame()));
        add(static_cast<float>(note.getEndFrame()));
        add(static_cast<float>(note.getSrcStartFrame()));
        add(static_cast<float>(note.getSrcEndFrame()));
        add(static_cast<float>(static_cast<int>(note.getEngine())));
        add(static_cast<float>(static_cast<int>(note.getBlockEngineOverride())));
        add(note.getMidiNote());
        add(note.getOriginalMidiNote());
        add(note.getPitchOffset());
        add(note.getVibrato());
        add(note.getPitchDrift());
        add(note.getTilt());
        add(note.getTiltFineLeft());
        add(note.getTiltFineRight());
        add(note.getFormantShift());
        add(note.getVolumeDb());
        add(static_cast<float>(note.getFadeInFrames()));
        add(static_cast<float>(note.getFadeOutFrames()));
        add(note.getFadeInCurve());
        add(note.getFadeOutCurve());
        add(static_cast<float>(note.getTransitionOutMs()));
        add(note.getTransitionMix());
        add(static_cast<float>(note.getSmoothLeftFrames()));
        add(static_cast<float>(note.getSmoothRightFrames()));
        add(note.getDeltaScale());
        add(note.getDeltaOffset());
        add(note.isMuted() ? 1.0f : 0.0f);
        add(note.isDeleted() ? 1.0f : 0.0f);
        add(note.isGap() ? 1.0f : 0.0f);
        for (float value : note.getPencilPitch())
            add(value);
        for (auto covered : note.getPencilMask())
            add(static_cast<float>(covered));
        for (float value : note.getBakedDeltaPitch())
            add(value);
    }

    return hashFloats(values.data(), values.size());
}

std::vector<float> storeAudio(BlockRenderCache &cache, const Key &key,
                              std::vector<float> audio)
{
    if (audio.empty())
        return audio;
    auto shared = std::make_shared<const std::vector<float>>(std::move(audio));
    Value value;
    value.audio = shared;
    value.length = static_cast<int>(shared->size());
    value.valueHash = hashFloats(shared->data(), shared->size());
    cache.put(key, std::move(value));
    return std::vector<float>(shared->begin(), shared->end());
}

std::vector<float>
copyCachedAudio(const std::shared_ptr<const std::vector<float>> &audio)
{
    if (!audio)
        return {};
    return std::vector<float>(audio->begin(), audio->end());
}

void BlockCacheSession::beginPass(const Vocoder &vocoder)
{
    std::uint64_t modelId = 0;
    const auto modelFile = vocoder.getModelFile();
    if (modelFile != juce::File())
    {
        const auto path = modelFile.getFullPathName();
        modelId = fnv1a64(
            path.toRawUTF8(),
            static_cast<std::size_t>(path.getNumBytesAsUTF8()));
        const std::int64_t size = modelFile.getSize();
        const std::int64_t mtime =
            modelFile.getLastModificationTime().toMilliseconds();
        modelId = fnv1a64(&size, sizeof(size), modelId);
        modelId = fnv1a64(&mtime, sizeof(mtime), modelId);
    }

    const auto device = vocoder.getEffectiveExecutionDevice();
    const int deviceId = vocoder.getEffectiveExecutionDeviceId();
    const int sampleRate = vocoder.getSampleRate();
    const int hopSize = vocoder.getHopSize();

    std::lock_guard<std::mutex> lock(identityMutex_);
    const bool changed =
        !identityValid_ || modelId != modelId_ || device != device_ ||
        deviceId != deviceId_ || sampleRate != sampleRate_ ||
        hopSize != hopSize_;
    if (!changed)
        return;

    cache_.clear();
    modelId_ = modelId;
    device_ = device;
    deviceId_ = deviceId;
    sampleRate_ = sampleRate;
    hopSize_ = hopSize;
    identityValid_ = true;
}

Key BlockCacheSession::makeKey(const Project &project, int blockStartFrame,
                               int blockEndFrame, int commitStartFrame,
                               int commitEndFrame, int sampleOffset,
                               int numSamples, std::uint64_t sourceHash,
                               std::uint64_t melHash, std::uint64_t f0Hash)
{
    Key key;
    {
        std::lock_guard<std::mutex> lock(identityMutex_);
        key.formatVersion = kFormatVersion;
        key.modelId = modelId_;
        key.device = device_.toStdString();
        key.deviceId = deviceId_;
        key.sampleRate = sampleRate_;
        key.hopSize = hopSize_;
    }
    key.engine = static_cast<int>(SynthesisEngineType::Vocoder);
    key.blockStartFrame = blockStartFrame;
    key.blockEndFrame = blockEndFrame;
    key.commitStartFrame = commitStartFrame;
    key.commitEndFrame = commitEndFrame;
    key.sampleOffset = sampleOffset;
    key.numSamples = numSamples;
    key.sourceHash = sourceHash;
    key.melHash = melHash;
    key.f0Hash = f0Hash;
    key.paramsHash =
        computeBlockParamsHash(project, blockStartFrame, blockEndFrame);
    return key;
}

} // namespace blockCache
