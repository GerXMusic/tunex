// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

// D-509 (0.5.17): cache en memoria por bloque de render.
//
// Guarda SOLO la salida del motor Vocoder para un bloque, con clave de
// contenido. Un hit salta unicamente la inferencia: el commit, la limpieza de
// dirty y la publicacion siguen su camino y reciben el mismo audio. Sin
// persistencia en disco.
//
// El modulo es independiente de JUCE y del proyecto: la clave se construye en
// el llamador (IncrementalSynthesizer) y aqui solo se almacena y desaloja por
// LRU con tope de bytes. Thread-safe porque el callback de inferAsync puede
// llegar en un worker.

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace blockCache {

constexpr std::uint32_t kFormatVersion = 1;
// D-509: medido en haru-teto-c5 (37,9 s): ~92 bloques por estado, 67-101 MB.
// Con 64 MB el LRU expulsaba el conjunto entero en cada pase y no habia ni un
// hit. Para reutilizar un estado tras una edicion intermedia hacen falta dos
// estados a la vez (~168 MB); 192 MiB los retiene con margen y sigue acotado.
constexpr std::size_t kDefaultMaxBytes = 192u * 1024u * 1024u;

/// FNV-1a de 64 bits. `seed` permite encadenar trozos: el resultado de un
/// trozo se pasa como semilla del siguiente.
std::uint64_t fnv1a64(const void *data, std::size_t bytes,
                      std::uint64_t seed = 14695981039346656037ull);

std::uint64_t hashFloats(const float *data, std::size_t count,
                         std::uint64_t seed = 14695981039346656037ull);

/// Hash estable del F0 ajustado del bloque (bytes float + numero de tramas).
std::uint64_t hashF0(const std::vector<float> &f0);

/// Hash estable del mel del bloque (tramas, dimension y bytes float).
std::uint64_t hashMel(const std::vector<std::vector<float>> &mel);

/// Hash de una onda de fuente (muestras intercaladas + canales + sample rate).
/// Se calcula una vez por pase y se reutiliza en todos los bloques.
std::uint64_t hashSource(const float *samples, std::size_t numSamples,
                         int numChannels, int sampleRate);

/// Clave de un bloque: solo los inputs reales del motor. El audio cacheado es
/// funcion de (modelo, dispositivo, sample rate, hop, motor, mel, F0); el
/// rango, el commit y la fuente solo colocan el resultado despues del hit, asi
/// que no participan (dos controladores con copias distintas del proyecto
/// producen la misma clave si el bloque suena igual).
struct Key
{
    std::uint32_t formatVersion = kFormatVersion;
    std::uint64_t modelId = 0;        // ruta + tamano + mtime del .onnx
    std::string device;               // CPU / DirectML / CUDA / CoreML
    int deviceId = 0;
    int sampleRate = 0;
    int hopSize = 0;
    int engine = 0;                   // SynthesisEngineType como entero
    std::uint64_t melHash = 0;
    std::uint64_t f0Hash = 0;

    bool operator==(const Key &other) const;
    bool operator!=(const Key &other) const { return !(*this == other); }
};

struct KeyHash
{
    std::size_t operator()(const Key &key) const;
};

/// Audio cacheado de un bloque. `audio` es inmutable y compartido: un hit
/// copia el puntero, no las muestras.
struct Value
{
    std::shared_ptr<const std::vector<float>> audio;
    int sampleOffset = 0;
    int length = 0;
    std::uint64_t valueHash = 0;
};

struct Stats
{
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t stores = 0;
    std::uint64_t evictions = 0;
    std::size_t bytes = 0;
    std::size_t entries = 0;
    // D-509: hash del ultimo valor guardado/devuelto y del ultimo miss
    // (diagnostico y tests).
    std::uint64_t lastStoreValueHash = 0;
    std::uint64_t lastHitValueHash = 0;
    std::uint64_t lastMissMelHash = 0;
    std::uint64_t lastMissF0Hash = 0;
};

class BlockRenderCache
{
  public:
    explicit BlockRenderCache(std::size_t maxBytes = kDefaultMaxBytes);

    void setMaxBytes(std::size_t maxBytes);
    std::size_t maxBytes() const;
    std::size_t byteSize() const;

    /// Hit: devuelve el valor y lo marca como el mas reciente. Miss: no toca
    /// `out`.
    bool get(const Key &key, Value &out);

    /// Guarda el valor. Solo se guardan audios no vacios; una entrada mayor que
    /// el tope no se retiene. Desaloja LRU hasta caber.
    void put(const Key &key, Value value);

    /// Vacia la cache y sus contadores. Se llama al cambiar modelo, dispositivo,
    /// sample rate o fuente del proyecto.
    void clear();

    Stats stats() const;

  private:
    struct Entry
    {
        Key key;
        Value value;
        std::size_t bytes = 0;
    };

    using EntryList = std::list<Entry>;

    static std::size_t entryBytes(const Key &key, const Value &value);
    void evictToFit(std::size_t incomingBytes);

    mutable std::mutex mutex_;
    EntryList lru_;
    std::unordered_map<Key, EntryList::iterator, KeyHash> index_;
    std::size_t maxBytes_ = kDefaultMaxBytes;
    std::size_t bytes_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t stores_ = 0;
    std::uint64_t evictions_ = 0;
    std::uint64_t lastStoreValueHash_ = 0;
    std::uint64_t lastHitValueHash_ = 0;
    std::uint64_t lastMissMelHash_ = 0;
    std::uint64_t lastMissF0Hash_ = 0;
};

} // namespace blockCache
