// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "BlockRenderCache.h"

#include <algorithm>
#include <cstring>

namespace blockCache {
namespace {

constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

void mixU64(std::uint64_t &hash, std::uint64_t value)
{
    for (int i = 0; i < 8; ++i)
    {
        hash ^= static_cast<std::uint8_t>(value & 0xffu);
        hash *= kFnvPrime;
        value >>= 8;
    }
}

} // namespace

std::uint64_t fnv1a64(const void *data, std::size_t bytes, std::uint64_t seed)
{
    std::uint64_t hash = seed;
    const auto *p = static_cast<const std::uint8_t *>(data);
    for (std::size_t i = 0; i < bytes; ++i)
    {
        hash ^= p[i];
        hash *= kFnvPrime;
    }
    return hash;
}

std::uint64_t hashFloats(const float *data, std::size_t count,
                         std::uint64_t seed)
{
    if (data == nullptr || count == 0)
        return fnv1a64(nullptr, 0, seed);
    return fnv1a64(data, count * sizeof(float), seed);
}

std::uint64_t hashF0(const std::vector<float> &f0)
{
    std::uint64_t hash = fnv1a64(nullptr, 0, kFnvOffset);
    mixU64(hash, static_cast<std::uint64_t>(f0.size()));
    return fnv1a64(f0.data(), f0.size() * sizeof(float), hash);
}

std::uint64_t hashMel(const std::vector<std::vector<float>> &mel)
{
    std::uint64_t hash = fnv1a64(nullptr, 0, kFnvOffset);
    mixU64(hash, static_cast<std::uint64_t>(mel.size()));
    const std::size_t bins = mel.empty() ? 0 : mel.front().size();
    mixU64(hash, static_cast<std::uint64_t>(bins));
    for (const auto &row : mel)
    {
        mixU64(hash, static_cast<std::uint64_t>(row.size()));
        hash = fnv1a64(row.data(), row.size() * sizeof(float), hash);
    }
    return hash;
}

std::uint64_t hashSource(const float *samples, std::size_t numSamples,
                         int numChannels, int sampleRate)
{
    std::uint64_t hash = fnv1a64(nullptr, 0, kFnvOffset);
    mixU64(hash, static_cast<std::uint64_t>(numSamples));
    mixU64(hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(numChannels)));
    mixU64(hash, static_cast<std::uint64_t>(static_cast<std::uint32_t>(sampleRate)));
    return fnv1a64(samples, numSamples * sizeof(float), hash);
}

bool Key::operator==(const Key &other) const
{
    return formatVersion == other.formatVersion && modelId == other.modelId &&
           device == other.device && deviceId == other.deviceId &&
           sampleRate == other.sampleRate && hopSize == other.hopSize &&
           engine == other.engine &&
           blockStartFrame == other.blockStartFrame &&
           blockEndFrame == other.blockEndFrame &&
           commitStartFrame == other.commitStartFrame &&
           commitEndFrame == other.commitEndFrame &&
           sampleOffset == other.sampleOffset &&
           numSamples == other.numSamples &&
           sourceHash == other.sourceHash && melHash == other.melHash &&
           f0Hash == other.f0Hash && paramsHash == other.paramsHash;
}

std::size_t KeyHash::operator()(const Key &key) const
{
    std::uint64_t hash = fnv1a64(nullptr, 0, kFnvOffset);
    mixU64(hash, key.formatVersion);
    mixU64(hash, key.modelId);
    hash = fnv1a64(key.device.data(), key.device.size(), hash);
    mixU64(hash, static_cast<std::uint64_t>(key.deviceId));
    mixU64(hash, static_cast<std::uint64_t>(key.sampleRate));
    mixU64(hash, static_cast<std::uint64_t>(key.hopSize));
    mixU64(hash, static_cast<std::uint64_t>(key.engine));
    mixU64(hash, static_cast<std::uint64_t>(key.blockStartFrame));
    mixU64(hash, static_cast<std::uint64_t>(key.blockEndFrame));
    mixU64(hash, static_cast<std::uint64_t>(key.commitStartFrame));
    mixU64(hash, static_cast<std::uint64_t>(key.commitEndFrame));
    mixU64(hash, static_cast<std::uint64_t>(key.sampleOffset));
    mixU64(hash, static_cast<std::uint64_t>(key.numSamples));
    mixU64(hash, key.sourceHash);
    mixU64(hash, key.melHash);
    mixU64(hash, key.f0Hash);
    mixU64(hash, key.paramsHash);
    return static_cast<std::size_t>(hash);
}

BlockRenderCache::BlockRenderCache(std::size_t maxBytes)
    : maxBytes_(maxBytes)
{
}

void BlockRenderCache::setMaxBytes(std::size_t maxBytes)
{
    std::lock_guard<std::mutex> lock(mutex_);
    maxBytes_ = maxBytes;
    evictToFit(0);
}

std::size_t BlockRenderCache::maxBytes() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return maxBytes_;
}

std::size_t BlockRenderCache::byteSize() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return bytes_;
}

bool BlockRenderCache::get(const Key &key, Value &out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = index_.find(key);
    if (it == index_.end())
    {
        ++misses_;
        return false;
    }

    ++hits_;
    lru_.splice(lru_.begin(), lru_, it->second);
    out = it->second->value;
    lastHitValueHash_ = out.valueHash;
    return true;
}

void BlockRenderCache::put(const Key &key, Value value)
{
    if (!value.audio || value.audio->empty())
        return;

    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t incoming = entryBytes(key, value);
    if (incoming > maxBytes_)
    {
        // No cabe ni vacia: nunca se retiene una entrada mayor que el tope.
        auto it = index_.find(key);
        if (it != index_.end())
        {
            bytes_ -= it->second->bytes;
            lru_.erase(it->second);
            index_.erase(it);
        }
        return;
    }

    auto it = index_.find(key);
    if (it != index_.end())
    {
        bytes_ -= it->second->bytes;
        it->second->value = std::move(value);
        it->second->bytes = incoming;
        lru_.splice(lru_.begin(), lru_, it->second);
    }
    else
    {
        Entry entry;
        entry.key = key;
        entry.value = std::move(value);
        entry.bytes = incoming;
        lru_.push_front(std::move(entry));
        index_[key] = lru_.begin();
    }

    bytes_ += incoming;
    ++stores_;
    lastStoreValueHash_ = index_[key]->value.valueHash;
    evictToFit(0);
}

void BlockRenderCache::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    lru_.clear();
    index_.clear();
    bytes_ = 0;
    hits_ = 0;
    misses_ = 0;
    stores_ = 0;
    evictions_ = 0;
    lastStoreValueHash_ = 0;
    lastHitValueHash_ = 0;
}

Stats BlockRenderCache::stats() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    Stats out;
    out.hits = hits_;
    out.misses = misses_;
    out.stores = stores_;
    out.evictions = evictions_;
    out.bytes = bytes_;
    out.entries = lru_.size();
    out.lastStoreValueHash = lastStoreValueHash_;
    out.lastHitValueHash = lastHitValueHash_;
    return out;
}

std::size_t BlockRenderCache::entryBytes(const Key &key, const Value &value)
{
    const std::size_t audioBytes =
        value.audio ? value.audio->size() * sizeof(float) : 0;
    return audioBytes + sizeof(Entry) + key.device.size();
}

void BlockRenderCache::evictToFit(std::size_t incomingBytes)
{
    while (!lru_.empty() && bytes_ + incomingBytes > maxBytes_)
    {
        auto last = std::prev(lru_.end());
        bytes_ -= last->bytes;
        index_.erase(last->key);
        lru_.erase(last);
        ++evictions_;
    }
}

} // namespace blockCache
