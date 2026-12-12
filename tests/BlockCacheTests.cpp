// D-509 (0.5.17): unidad de la cache por bloque.
//
// Pinea los criterios pre-registrados de V1:
// 1. misma entrada -> misma clave; cambiar cualquier input -> clave distinta;
// 2. put/get, LRU por bytes, clear y sin colisiones.
//
// No toca el camino de render: aqui solo se prueba el modulo.

#include "../Source/Audio/Render/BlockRenderCache.h"
#include "../Source/Audio/Render/BlockRenderChain.h"
#include "../Source/Audio/DSP/MelSpectrogram.h"
#include "../Source/Audio/Synthesis/IncrementalSynthesizer.h"
#include "../Source/Audio/Vocoder.h"
#include "../Source/Domain/PitchCurveProcessor.h"
#include "../Source/Models/Note.h"
#include "../Source/Models/Project.h"
#include "../Source/Utils/Core/Constants.h"
#include "../Source/Utils/Core/OnnxRuntime.h"
#include "TestAssert.h"

#include <atomic>
#include <algorithm>
#include <cmath>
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

// ---------------------------------------------------------------------------
// V3: integracion con el render real del vocoder.
//
// Se usa el modelo que viaja con el repo (pc_nsf_hifigan.onnx). Si no esta o
// ONNX Runtime no carga, la parte de render se omite con un aviso: la unidad
// sigue siendo la puerta de la cache y el render real se mide en V6.
// ---------------------------------------------------------------------------

bool renderAndWait(IncrementalSynthesizer &synthesizer, Project &project,
                   const char *label)
{
    std::atomic<bool> finished{false};
    std::atomic<bool> success{false};
    synthesizer.setProject(&project);
    synthesizer.synthesizeRegion(nullptr,
                                 [&](bool ok)
                                 {
                                     success.store(ok);
                                     finished.store(true);
                                 });

    const double deadline =
        juce::Time::getMillisecondCounterHiRes() + 180000.0;
    while (!finished.load() &&
           juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    if (!finished.load())
    {
        std::cout << label << ": el render no termino en 180 s\n";
        return false;
    }
    return success.load();
}

std::vector<float> channelCopy(const juce::AudioBuffer<float> &buffer)
{
    if (buffer.getNumSamples() <= 0)
        return {};
    return std::vector<float>(buffer.getReadPointer(0),
                              buffer.getReadPointer(0) +
                                  buffer.getNumSamples());
}

void addSyntheticNote(Project &project, int startFrame, int endFrame,
                      NoteEngine engine)
{
    Note note(startFrame, endFrame, 57.0f);
    note.setOriginalMidiNote(57.0f);
    note.setOriginalDeltaPitch(std::vector<float>(endFrame - startFrame, 0.0f));
    note.setEngine(engine);
    project.addNote(note);
}

Project makeRenderProject(int sampleRate, int hop, int totalFrames,
                          int firstStart, int firstEnd, int secondStart,
                          int secondEnd, NoteEngine firstEngine,
                          NoteEngine secondEngine)
{
    Project project;
    auto &audio = project.getAudioData();
    audio.sampleRate = sampleRate;

    juce::AudioBuffer<float> phrase(1, totalFrames * hop);
    double phase = 0.0;
    for (int i = 0; i < phrase.getNumSamples(); ++i)
    {
        const int frame = i / hop;
        const bool sounding =
            (frame >= firstStart && frame < firstEnd) ||
            (secondEnd > secondStart && frame >= secondStart &&
             frame < secondEnd);
        float value = 0.0f;
        if (sounding)
        {
            const double frequency = 220.0;
            phase += 2.0 * 3.14159265358979323846 * frequency /
                     static_cast<double>(sampleRate);
            value = 0.25f * static_cast<float>(std::sin(phase)) +
                    0.10f * static_cast<float>(std::sin(2.0 * phase));
        }
        else
        {
            phase = 0.0;
        }
        phrase.setSample(0, i, value);
    }

    audio.originalWaveform.makeCopyOf(phrase);
    audio.waveform.makeCopyOf(phrase);

    MelSpectrogram melComputer(sampleRate, N_FFT, hop, NUM_MELS, FMIN, FMAX);
    auto mel =
        melComputer.compute(phrase.getReadPointer(0), phrase.getNumSamples());
    if (mel.empty())
        mel.push_back(std::vector<float>(NUM_MELS, 0.0f));
    mel.resize(static_cast<std::size_t>(totalFrames), mel.back());
    for (auto &row : mel)
    {
        if (static_cast<int>(row.size()) != NUM_MELS)
            row.resize(NUM_MELS, 0.0f);
    }
    audio.melSpectrogram = std::move(mel);

    audio.denseF0.assign(static_cast<std::size_t>(totalFrames), 0.0f);
    audio.voicedMask.assign(static_cast<std::size_t>(totalFrames), false);
    const auto markVoiced = [&audio](int start, int end)
    {
        for (int frame = start; frame < end; ++frame)
        {
            audio.voicedMask[static_cast<std::size_t>(frame)] = true;
            audio.denseF0[static_cast<std::size_t>(frame)] = 220.0f;
        }
    };
    markVoiced(firstStart, firstEnd);
    if (secondEnd > secondStart)
        markVoiced(secondStart, secondEnd);

    addSyntheticNote(project, firstStart, firstEnd, firstEngine);
    if (secondEnd > secondStart)
        addSyntheticNote(project, secondStart, secondEnd, secondEngine);

    PitchCurveProcessor::rebuildBaseFromNotes(project);
    return project;
}

void editSingleNote(Project &project, float pitchOffset, int blockStart,
                    int blockEnd)
{
    auto &note = project.getNotes()[0];
    note.setPitchOffset(pitchOffset);
    note.markDirty();
    PitchCurveProcessor::rebuildBaseFromNotes(project);
    project.markNoteEditDirtyRange(blockStart, blockEnd);
}

void markAllDirty(Project &project, int totalFrames)
{
    for (auto &note : project.getNotes())
        note.markDirty();
    project.markNoteEditDirtyRange(0, totalFrames);
}

constexpr std::size_t kCacheByteLimit =
    64u * 1024u * 1024u;

// Criterio 2: 5 ediciones +2/-2/+2/-2/+2 => 2 llamadas y 3 hits; los dos +2
// bit-identicos; dirty limpio en los 5 pases.
void testRenderAlternatingPitch(const juce::File &modelFile)
{
    Vocoder vocoder;
    CHECK(vocoder.loadModel(modelFile));
    const int sampleRate = vocoder.getSampleRate();
    const int hop = vocoder.getHopSize();
    const int totalFrames = 400;
    const int noteStart = 80;
    const int noteEnd = 300;

    Project project = makeRenderProject(sampleRate, hop, totalFrames, noteStart,
                                        noteEnd, 0, 0, NoteEngine::Inherit,
                                        NoteEngine::Inherit);
    IncrementalSynthesizer synthesizer;
    synthesizer.setVocoder(&vocoder);
    synthesizer.setSynthesisEngine(SynthesisEngineType::Vocoder);

    renderChain::resetVocoderInferenceCallCount();

    const float offsets[5] = {2.0f, -2.0f, 2.0f, -2.0f, 2.0f};
    std::vector<float> firstPlus;
    std::vector<float> firstRepeatedPlus;
    std::uint64_t firstBlockHash = 0;
    for (int pass = 0; pass < 5; ++pass)
    {
        editSingleNote(project, offsets[pass], noteStart, noteEnd);
        CHECK(renderAndWait(synthesizer, project, "paso de pitch"));
        CHECK(!project.hasDirtyNotes());
        CHECK(!project.hasF0DirtyRange());

        const auto stats = synthesizer.getBlockCacheStats();
        const int expectedMisses = pass < 2 ? pass + 1 : 2;
        const int expectedHits = pass < 2 ? 0 : pass - 1;
        CHECK(static_cast<int>(stats.misses) == expectedMisses);
        CHECK(static_cast<int>(stats.hits) == expectedHits);
        CHECK(stats.bytes <= kCacheByteLimit);

        if (pass == 0)
        {
            firstPlus = channelCopy(project.getAudioData().waveform);
            firstBlockHash = stats.lastStoreValueHash;
            CHECK(firstBlockHash != 0);
        }
        if (pass == 2)
        {
            // El audio del BLOQUE devuelto por el hit es el mismo bit a bit que
            // el que se infirio y guardo en el primer +2.
            CHECK(stats.lastHitValueHash == firstBlockHash);
            firstRepeatedPlus = channelCopy(project.getAudioData().waveform);
        }
        if (pass == 4)
        {
            const auto repeated =
                channelCopy(project.getAudioData().waveform);
            CHECK(stats.lastHitValueHash == firstBlockHash);

            // Dos estados +2 con la misma historia previa (ambos vienen de -2).
            int differing = 0;
            int firstDiff = -1;
            float worst = 0.0f;
            const auto n = std::min(repeated.size(), firstRepeatedPlus.size());
            for (std::size_t i = 0; i < n; ++i)
            {
                const float diff =
                    std::abs(repeated[i] - firstRepeatedPlus[i]);
                if (diff > 0.0f)
                {
                    ++differing;
                    if (firstDiff < 0)
                        firstDiff = static_cast<int>(i);
                }
                worst = std::max(worst, diff);
            }
            std::cout << "repetido 2 vs 4: distintas=" << differing
                      << " primera=" << firstDiff << " peor=" << worst
                      << " de " << n << "\n";
            CHECK(worst <= 1.0e-7f);

            // El primer +2 arranca de la onda original y el repetido de la
            // onda del -2: el splice del commit hace crossfade contra el audio
            // existente (comportamiento previo a la cache). Se mide el residuo
            // y se exige que sea ruido de redondeo, no audio distinto.
            differing = 0;
            worst = 0.0f;
            for (std::size_t i = 0; i < n; ++i)
            {
                const float diff = std::abs(repeated[i] - firstPlus[i]);
                if (diff > 0.0f)
                    ++differing;
                worst = std::max(worst, diff);
            }
            std::cout << "primer +2 vs repetido: muestras distintas="
                      << differing << " peor=" << worst << " de " << n
                      << " (residuo del splice contra el audio previo)\n";
            CHECK(worst <= 1.0e-7f);
        }
    }

    CHECK(renderChain::getVocoderInferenceCallCount() == 2);
    std::cout << "render +2/-2: llamadas=" << renderChain::getVocoderInferenceCallCount()
              << " hits=" << synthesizer.getBlockCacheStats().hits
              << " misses=" << synthesizer.getBlockCacheStats().misses
              << " cache=" << synthesizer.getBlockCacheStats().bytes << " B\n";
}

// Criterio 3 (fuente): cambiar la fuente invalida la cache y provoca miss.
void testRenderInvalidatesOnSourceChange(const juce::File &modelFile)
{
    Vocoder vocoder;
    CHECK(vocoder.loadModel(modelFile));
    const int sampleRate = vocoder.getSampleRate();
    const int hop = vocoder.getHopSize();
    const int totalFrames = 300;
    const int noteStart = 70;
    const int noteEnd = 220;

    Project project = makeRenderProject(sampleRate, hop, totalFrames, noteStart,
                                        noteEnd, 0, 0, NoteEngine::Inherit,
                                        NoteEngine::Inherit);
    IncrementalSynthesizer synthesizer;
    synthesizer.setVocoder(&vocoder);
    synthesizer.setSynthesisEngine(SynthesisEngineType::Vocoder);

    renderChain::resetVocoderInferenceCallCount();
    editSingleNote(project, 1.5f, noteStart, noteEnd);
    CHECK(renderAndWait(synthesizer, project, "fuente original"));
    CHECK(renderChain::getVocoderInferenceCallCount() == 1);

    editSingleNote(project, 1.5f, noteStart, noteEnd);
    CHECK(renderAndWait(synthesizer, project, "fuente repetida"));
    CHECK(renderChain::getVocoderInferenceCallCount() == 1);

    // La fuente cambia: la identidad de la cache se vacia.
    auto &source = project.getAudioData().originalWaveform;
    for (int i = 0; i < source.getNumSamples(); i += 997)
        source.setSample(0, i, source.getSample(0, i) * 0.5f);
    editSingleNote(project, 1.5f, noteStart, noteEnd);
    CHECK(renderAndWait(synthesizer, project, "fuente cambiada"));
    CHECK(renderChain::getVocoderInferenceCallCount() == 2);
}

// Criterio 3 (cadena multi-bloque): un bloque Vocoder + uno Psola; repetir el
// estado hace hit del bloque Vocoder y no toca el contador.
void testRenderMultiBlockChain(const juce::File &modelFile)
{
    Vocoder vocoder;
    CHECK(vocoder.loadModel(modelFile));
    const int sampleRate = vocoder.getSampleRate();
    const int hop = vocoder.getHopSize();
    const int totalFrames = 400;
    const int firstStart = 50;
    const int firstEnd = 170;
    const int secondStart = 230;
    const int secondEnd = 350;

    Project project = makeRenderProject(
        sampleRate, hop, totalFrames, firstStart, firstEnd, secondStart,
        secondEnd, NoteEngine::Vocoder, NoteEngine::Psola);
    IncrementalSynthesizer synthesizer;
    synthesizer.setVocoder(&vocoder);
    synthesizer.setSynthesisEngine(SynthesisEngineType::Vocoder);

    renderChain::resetVocoderInferenceCallCount();
    markAllDirty(project, totalFrames);
    CHECK(renderAndWait(synthesizer, project, "cadena 1"));
    CHECK(!project.hasDirtyNotes());
    CHECK(renderChain::getVocoderInferenceCallCount() == 1);
    const auto firstPass = channelCopy(project.getAudioData().waveform);
    const auto firstStats = synthesizer.getBlockCacheStats();
    CHECK(firstStats.stores == 1);
    const std::uint64_t firstBlockHash = firstStats.lastStoreValueHash;
    CHECK(firstBlockHash != 0);

    markAllDirty(project, totalFrames);
    CHECK(renderAndWait(synthesizer, project, "cadena 2"));
    CHECK(renderChain::getVocoderInferenceCallCount() == 1);
    const auto secondStats = synthesizer.getBlockCacheStats();
    CHECK(secondStats.hits == 1);
    CHECK(secondStats.lastHitValueHash == firstBlockHash);

    float worst = 0.0f;
    const auto secondPass = channelCopy(project.getAudioData().waveform);
    const auto n = std::min(secondPass.size(), firstPass.size());
    for (std::size_t i = 0; i < n; ++i)
        worst = std::max(worst, std::abs(secondPass[i] - firstPass[i]));
    std::cout << "cadena multi-bloque: residuo=" << worst << " de " << n
              << " (splice, no cache)\n";
    CHECK(worst <= 1.0e-7f);

    // Editar la nota del bloque Vocoder invalida solo ese bloque. El cambio
    // tiene que llegar a la curva (como el gesto real), no solo al parametro.
    project.getNotes()[0].setPitchOffset(1.0f);
    PitchCurveProcessor::rebuildBaseFromNotes(project);
    markAllDirty(project, totalFrames);
    CHECK(renderAndWait(synthesizer, project, "cadena 3"));
    CHECK(renderChain::getVocoderInferenceCallCount() == 2);
}

void runRenderIntegration()
{
    const juce::File models(BLOCK_CACHE_MODELS_DIR);
    const auto modelFile = models.getChildFile("pc_nsf_hifigan.onnx");
    if (!models.isDirectory() || !modelFile.existsAsFile())
    {
        std::cout << "BlockCacheTests: SKIP render (sin pc_nsf_hifigan.onnx)\n";
        return;
    }
    if (!OnnxRuntime::useLinkedRuntimeForTesting() ||
        !OnnxRuntime::isAvailable())
    {
        std::cout << "BlockCacheTests: SKIP render (ONNX Runtime no disponible)\n";
        return;
    }

    testRenderAlternatingPitch(modelFile);
    testRenderInvalidatesOnSourceChange(modelFile);
    testRenderMultiBlockChain(modelFile);
}

void testHitThroughputAndMemoryLimit()
{
    // Coste de un hit (copia del audio cacheado) y tope de memoria con bloques
    // del tamano real del caso (37 s mono 44,1 kHz ~ 6,5 MB).
    BlockRenderCache cache;
    const Key key = baseKey();
    cache.put(key, makeValue(4096, 0.0f));

    const int hits = 1000;
    Value out;
    const double startMs = juce::Time::getMillisecondCounterHiRes();
    for (int i = 0; i < hits; ++i)
        CHECK(cache.get(key, out));
    const double elapsedMs = juce::Time::getMillisecondCounterHiRes() - startMs;
    std::cout << "1000 hits (" << (4096 * sizeof(float)) << " B/bloque): "
              << elapsedMs << " ms total, " << (elapsedMs / hits * 1000.0)
              << " us/hit\n";
    CHECK(cache.stats().hits == static_cast<std::uint64_t>(hits));

    BlockRenderCache bounded;
    const std::size_t blockBytes = 6500000;
    for (int i = 0; i < 11; ++i)
    {
        Key block = baseKey();
        block.melHash += static_cast<std::uint64_t>(i + 1);
        bounded.put(block, makeValue(static_cast<int>(blockBytes / 4), 0.0f));
        CHECK(bounded.byteSize() <= bounded.maxBytes());
    }
    CHECK(bounded.maxBytes() == kCacheByteLimit);
    CHECK(bounded.stats().evictions > 0);
    const std::size_t boundedBytes = bounded.byteSize();
    const std::size_t boundedEntries = bounded.stats().entries;
    std::cout << "tope: " << boundedBytes << " B en " << boundedEntries
              << " entradas, desalojos=" << bounded.stats().evictions << "\n";

    // Repetir los mismos bloques no crece.
    for (int i = 0; i < 11; ++i)
    {
        Key block = baseKey();
        block.melHash += static_cast<std::uint64_t>(i + 1);
        bounded.put(block, makeValue(static_cast<int>(blockBytes / 4), 0.0f));
        CHECK(bounded.byteSize() <= bounded.maxBytes());
    }
    CHECK(bounded.stats().entries <= boundedEntries);
}

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    testSameInputSameKeyAndHit();
    testEveryInputChangesKey();
    testLruEvictsLeastRecentlyUsed();
    testOversizedEntryIsNotRetained();
    testClear();
    testHashHelpers();
    testHitThroughputAndMemoryLimit();
    runRenderIntegration();

    std::cout << "BlockCacheTests: PASS\n";
    return 0;
}