// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

// D-509 (0.5.17): cadena de render multi-bloque, extraida de
// IncrementalSynthesizer.cpp (el guard de modularidad no deja crecer ese
// fichero). Anade la cache por bloque solo para el motor Vocoder.

#include "BlockRenderCache.h"

#include "../../JuceHeader.h"
#include "../../Models/SynthesisEngineType.h"
#include "../Synthesis/PsolaSynthesizer.h"

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class Vocoder;
class PitchcoreSynthesizer;

namespace renderChain {

struct Block
{
    SynthesisEngineType engine = SynthesisEngineType::Psola;
    DspSynthesisRequest request;
    std::vector<std::vector<float>> mel;
    std::vector<float> f0;
    int sampleOffset = 0;
    int numSamples = 0;
    // D-509: cache del bloque. Solo los bloques Vocoder la usan.
    blockCache::BlockRenderCache *cache = nullptr;
    blockCache::Key cacheKey;
    bool cacheable = false;
};

struct BlockRenderChain
    : std::enable_shared_from_this<BlockRenderChain>
{
    std::vector<Block> blocks;
    std::vector<float> combined; // prefilled with the original segment
    std::function<void(std::vector<float>)> finalize;
    std::function<bool()> isCancelled;
    PsolaSynthesizer *psola = nullptr;
    PitchcoreSynthesizer *pitchcore = nullptr;
    Vocoder *vocoder = nullptr;
    std::shared_ptr<std::atomic<bool>> cancelFlag;
    size_t next = 0;

    void start() { step(); }
    void step();
    void finish(std::vector<float> audio);
};

/// Llamada al vocoder con contador de tests. En produccion el contador no
/// existe y solo queda la llamada.
void inferAsyncCounted(Vocoder &vocoder, std::vector<std::vector<float>> mel,
                       std::vector<float> f0,
                       std::function<void(std::vector<float>)> callback,
                       std::shared_ptr<std::atomic<bool>> cancelFlag = nullptr);

#if PITCHNET_BUILD_TESTS
int getVocoderInferenceCallCount();
void resetVocoderInferenceCallCount();
#endif

} // namespace renderChain
