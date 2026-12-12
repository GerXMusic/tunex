// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

// D-509 (0.5.17): construccion de la clave de la cache por bloque y su ciclo
// de vida (identidad de modelo/dispositivo/sample rate/fuente).
//
// Vive fuera de IncrementalSynthesizer.cpp para no engordar ese fichero (el
// guard de modularidad no deja crecerlo). La cache en si es BlockRenderCache.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "BlockRenderCache.h"

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "../Vocoder.h"

namespace blockCache {

/// Hash de la onda de fuente en planar (cada canal por separado).
std::uint64_t hashSourceWaveform(const juce::AudioBuffer<float> &buffer,
                                 int sampleRate);

/// Parametros por nota que pueden cambiar la salida de un bloque. Se recorren
/// las notas que tocan el bloque (destino o fuente) y se resumen en un hash.
std::uint64_t computeBlockParamsHash(const Project &project,
                                     int blockStartFrame, int blockEndFrame);

/// Mueve el audio al valor cacheado y devuelve una copia bit-identica.
std::vector<float> storeAudio(BlockRenderCache &cache, const Key &key,
                              std::vector<float> audio);

/// Copia el audio de un hit.
std::vector<float>
copyCachedAudio(const std::shared_ptr<const std::vector<float>> &audio);

/// Una cache compartida por instancia de plugin. Conserva la identidad del
/// vocoder; si el modelo, el dispositivo o el sample rate cambian, se vacia. La
/// fuente no vacia: vive en la clave, porque varios controladores pueden
/// renderizar fuentes distintas y comparten la cache. Thread-safe.
class BlockCacheSession
{
  public:
    /// Refresca la identidad. Si modelo, dispositivo, sample rate o hop
    /// cambiaron, vacia la cache. La fuente no vacia: esta en la clave.
    void beginPass(const Vocoder &vocoder);

    Key makeKey(const Project &project, int blockStartFrame, int blockEndFrame,
                int commitStartFrame, int commitEndFrame, int sampleOffset,
                int numSamples, std::uint64_t sourceHash,
                std::uint64_t melHash, std::uint64_t f0Hash);

    BlockRenderCache &cache() { return cache_; }
    const BlockRenderCache &cache() const { return cache_; }
    Stats stats() const { return cache_.stats(); }

  private:
    BlockRenderCache cache_;
    mutable std::mutex identityMutex_;
    std::uint64_t modelId_ = 0;
    juce::String device_;
    int deviceId_ = 0;
    int sampleRate_ = 0;
    int hopSize_ = 0;
    bool identityValid_ = false;
};

} // namespace blockCache
