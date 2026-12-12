// D-509 (0.5.17): unidad de la cache por bloque.
//
// Pinea los criterios pre-registrados de V1:
// 1. misma entrada -> misma clave; cambiar cualquier input -> clave distinta;
// 2. put/get, LRU por bytes, clear y sin colisiones.
//
// No toca el camino de render: aqui solo se prueba el modulo.

#include "../Source/Audio/Render/BlockRenderCache.h"
#include "TestAssert.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

namespace {

using blockCache::BlockRenderCache;
using blockCache::Key;
using blockCache::Value;

Key baseKey()
{
    Key key;
    key.formatVersion = blockCache::kFormatVersion;
    key.modelId = 0x1122334455667788ull;
    key.device = "DirectML";
    key.deviceId = 0;
    key.sampleRate = 44100;
    key.hopSize = 256;
    key.engine = 2; // Vocoder
    key.blockStartFrame = 100;
    key.blockEndFrame = 400;
    key.commitStartFrame = 100;
    key.commitEndFrame = 400;
    key.sampleOffset = 0;
    key.numSamples = 300 * 256;
    key.sourceHash = 0xabc0000000000001ull;
    key.melHash = 0xabc0000000000002ull;
    key.f0Hash = 0xabc0000000000003ull;
    key.paramsHash = 0xabc0000000000004ull;
    return key;
}

Value makeValue(int length, float seed)
{
    auto audio = std::make_shared<std::vector<float>>();
    audio->resize(static_cast<std::size_t>(length));
    for (int i = 0; i < length; ++i)
        (*audio)[static_cast<std::size_t>(i)] = seed + static_cast<float>(i);
    Value value;
    value.audio = audio;
    value.sampleOffset = 0;
    value.length = length;
    value.valueHash = blockCache::hashFloats(audio->data(), audio->size());
    return value;
}

void testSameInputSameKeyAndHit()
{
    const Key key = baseKey();
    Key copy = baseKey();
    CHECK(key == copy);

    BlockRenderCache cache;
    Value stored = makeValue(64, 1.0f);

    Value out;
    CHECK(!cache.get(key, out));
    CHECK(cache.stats().misses == 1);

    cache.put(key, stored);
    CHECK(cache.stats().stores == 1);
    CHECK(cache.byteSize() > 0);

    CHECK(cache.get(copy, out));
    CHECK(cache.stats().hits == 1);
    CHECK(out.audio != nullptr);
    CHECK(out.audio->size() == stored.audio->size());
    CHECK(*out.audio == *stored.audio);
    CHECK(out.length == stored.length);
    CHECK(out.valueHash == stored.valueHash);
}

void testEveryInputChangesKey()
{
    const Key base = baseKey();
    std::vector<Key> variants;

    auto add = [&](auto mutate) {
        Key key = base;
        mutate(key);
        variants.push_back(key);
    };

    add([](Key &k) { k.formatVersion += 1; });
    add([](Key &k) { k.modelId += 1; });
    add([](Key &k) { k.device = "CPU"; });
    add([](Key &k) { k.deviceId += 1; });
    add([](Key &k) { k.sampleRate = 48000; });
    add([](Key &k) { k.hopSize = 128; });
    add([](Key &k) { k.engine = 1; });
    add([](Key &k) { k.blockStartFrame += 1; });
    add([](Key &k) { k.blockEndFrame += 1; });
    add([](Key &k) { k.commitStartFrame += 1; });
    add([](Key &k) { k.commitEndFrame += 1; });
    add([](Key &k) { k.sampleOffset += 1; });
    add([](Key &k) { k.numSamples += 1; });
    add([](Key &k) { k.sourceHash += 1; });
    add([](Key &k) { k.melHash += 1; });
    add([](Key &k) { k.f0Hash += 1; });
    add([](Key &k) { k.paramsHash += 1; });

    for (const auto &variant : variants)
        CHECK(variant != base);

    // El hash de clave no es la igualdad: dos claves distintas deben poder
    // coexistir y devolver cada una su propio audio.
    BlockRenderCache cache;
    for (std::size_t i = 0; i < variants.size(); ++i)
        cache.put(variants[i], makeValue(16, static_cast<float>(i)));
    CHECK(cache.stats().entries == variants.size());
    for (std::size_t i = 0; i < variants.size(); ++i)
    {
        Value out;
        CHECK(cache.get(variants[i], out));
        CHECK(out.audio->front() == static_cast<float>(i));
    }
    Value baseOut;
    CHECK(!cache.get(base, baseOut));
}

void testLruEvictsLeastRecentlyUsed()
{
    // Cada entrada: 100 floats (400 B) + ~sizeof(Entry). Con 2 entradas de tope
    // caben las dos y la tercera desaloja la menos usada.
    BlockRenderCache probe;
    probe.put(baseKey(), makeValue(100, 2.0f));
    const std::size_t perEntry = probe.byteSize();

    BlockRenderCache cache(perEntry * 2);
    Key a = baseKey();
    Key b = baseKey();
    Key c = baseKey();
    b.melHash += 1;
    c.melHash += 2;

    cache.put(a, makeValue(100, 10.0f));
    cache.put(b, makeValue(100, 20.0f));
    CHECK(cache.stats().entries == 2);

    Value out;
    CHECK(cache.get(a, out)); // a pasa a ser el mas reciente
    CHECK(out.audio->front() == 10.0f);

    cache.put(c, makeValue(100, 30.0f));
    CHECK(cache.stats().entries == 2);
    CHECK(cache.stats().evictions == 1);
    CHECK(cache.byteSize() <= cache.maxBytes());

    CHECK(!cache.get(b, out)); // b era el menos usado
    CHECK(cache.get(a, out));
    CHECK(cache.get(c, out));
}

void testOversizedEntryIsNotRetained()
{
    BlockRenderCache cache(256);
    cache.put(baseKey(), makeValue(1000, 1.0f));
    CHECK(cache.stats().entries == 0);
    CHECK(cache.byteSize() == 0);
}

void testClear()
{
    BlockRenderCache cache;
    cache.put(baseKey(), makeValue(32, 5.0f));
    CHECK(cache.stats().entries == 1);

    Value out;
    CHECK(cache.get(baseKey(), out));

    cache.clear();
    const auto stats = cache.stats();
    CHECK(stats.entries == 0);
    CHECK(stats.bytes == 0);
    CHECK(stats.hits == 0);
    CHECK(stats.misses == 0);
    CHECK(!cache.get(baseKey(), out));
}

void testHashHelpers()
{
    std::vector<float> f0a = {100.0f, 101.0f, 102.0f};
    std::vector<float> f0b = f0a;
    CHECK(blockCache::hashF0(f0a) == blockCache::hashF0(f0b));
    f0b[1] += 0.01f;
    CHECK(blockCache::hashF0(f0a) != blockCache::hashF0(f0b));

    std::vector<std::vector<float>> melA = {{1.0f, 2.0f}, {3.0f, 4.0f}};
    std::vector<std::vector<float>> melB = melA;
    CHECK(blockCache::hashMel(melA) == blockCache::hashMel(melB));
    melB[1][0] += 0.5f;
    CHECK(blockCache::hashMel(melA) != blockCache::hashMel(melB));

    std::vector<float> source(128, 0.25f);
    const auto sourceHash =
        blockCache::hashSource(source.data(), source.size(), 1, 44100);
    CHECK(sourceHash ==
          blockCache::hashSource(source.data(), source.size(), 1, 44100));
    source[7] = 0.5f;
    CHECK(sourceHash !=
          blockCache::hashSource(source.data(), source.size(), 1, 44100));
    CHECK(sourceHash !=
          blockCache::hashSource(source.data(), source.size(), 2, 44100));
}

} // namespace

int main()
{
    testSameInputSameKeyAndHit();
    testEveryInputChangesKey();
    testLruEvictsLeastRecentlyUsed();
    testOversizedEntryIsNotRetained();
    testClear();
    testHashHelpers();

    std::cout << "BlockCacheTests: PASS\n";
    return 0;
}
