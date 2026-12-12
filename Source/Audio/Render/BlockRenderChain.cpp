// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "BlockRenderChain.h"

#include "BlockCacheKey.h"
#include "../Synthesis/PitchcoreSynthesizer.h"

#include <algorithm>

namespace renderChain {
namespace {

#if PITCHNET_BUILD_TESTS
std::atomic<int> vocoderInferenceCallCount{0};
#endif

} // namespace

void BlockRenderChain::step()
{
    if (isCancelled && isCancelled())
    {
        finish({});
        return;
    }
    if (next >= blocks.size())
    {
        finish(std::move(combined));
        return;
    }

    auto &block = blocks[next++];
    const int offset = block.sampleOffset;
    const int count = block.numSamples;
    auto self = shared_from_this();
    auto done = [self, offset, count](std::vector<float> audio)
    {
        const int rendered = std::min(static_cast<int>(audio.size()), count);
        if (rendered > 0 && offset >= 0 &&
            offset + rendered <= static_cast<int>(self->combined.size()))
            std::copy(audio.begin(), audio.begin() + rendered,
                      self->combined.begin() + offset);
        self->step();
    };

    if (block.engine == SynthesisEngineType::Pitchcore)
    {
        pitchcore->renderAsync(std::move(block.request), std::move(done),
                               cancelFlag);
    }
    else if (block.engine == SynthesisEngineType::Psola)
    {
        psola->renderAsync(std::move(block.request), std::move(done),
                           cancelFlag);
    }
    else
    {
        // D-509: un hit salta solo la inferencia. El callback es el mismo, con
        // el audio cacheado, y la cadena sigue igual (commit, dirty y
        // publicacion no se tocan). Se entrega en el hilo del mensaje, como
        // inferAsync.
        blockCache::Value cached;
        if (block.cacheable && block.cache != nullptr &&
            block.cache->get(block.cacheKey, cached))
        {
            auto cachedAudio = cached.audio;
            juce::MessageManager::callAsync(
                [done = std::move(done), cachedAudio]() mutable
                { done(blockCache::copyCachedAudio(cachedAudio)); });
            return;
        }

        if (block.cacheable && block.cache != nullptr)
        {
            auto *cache = block.cache;
            const auto key = block.cacheKey;
            auto wrapped = [cache, key, done = std::move(done)](
                               std::vector<float> audio) mutable
            {
                done(blockCache::storeAudio(*cache, key, std::move(audio)));
            };
            inferAsyncCounted(*vocoder, std::move(block.mel),
                              std::move(block.f0), std::move(wrapped));
        }
        else
        {
            inferAsyncCounted(*vocoder, std::move(block.mel),
                              std::move(block.f0), std::move(done));
        }
    }
}

void BlockRenderChain::finish(std::vector<float> audio)
{
    auto callback = std::move(finalize);
    finalize = nullptr;
    if (callback)
        callback(std::move(audio));
}

void inferAsyncCounted(Vocoder &vocoder, std::vector<std::vector<float>> mel,
                       std::vector<float> f0,
                       std::function<void(std::vector<float>)> callback,
                       std::shared_ptr<std::atomic<bool>> cancelFlag)
{
#if PITCHNET_BUILD_TESTS
    vocoderInferenceCallCount.fetch_add(1);
#endif
    vocoder.inferAsync(std::move(mel), std::move(f0), std::move(callback),
                       std::move(cancelFlag));
}

#if PITCHNET_BUILD_TESTS
int getVocoderInferenceCallCount()
{
    return vocoderInferenceCallCount.load();
}

void resetVocoderInferenceCallCount()
{
    vocoderInferenceCallCount.store(0);
}
#endif

} // namespace renderChain
