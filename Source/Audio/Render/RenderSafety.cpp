// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "RenderSafety.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// V5 (D-405): este fichero DECIDE si un audio se puede publicar, y lo decide
// con `std::isfinite`. Compilado con -ffast-math (clang/gcc) el compilador
// asume que no hay NaN ni Inf y `std::isfinite` puede plegarse a `true`: la
// validacion dejaria pasar justo lo que existe para rechazar. CMake le quita
// fast-math a esta TU (`set_source_files_properties` en CMakeLists.txt); esta
// guarda convierte cualquier regresion en un error de compilacion en vez de en
// un falso "publicable".
#if defined(__FAST_MATH__)
#error "RenderSafety.cpp decide con std::isfinite y no puede compilarse con -ffast-math (ver D-405)."
#endif

namespace renderSafety {

const char *describe(RenderError error)
{
    switch (error)
    {
    case RenderError::StalePlan:      return "StalePlan";
    case RenderError::InvalidRange:   return "InvalidRange";
    case RenderError::SourceNotReady: return "SourceNotReady";
    case RenderError::Cancelled:      return "Cancelled";
    case RenderError::DspFailure:     return "DspFailure";
    case RenderError::None:
    default:                          return "None";
    }
}

bool isRetryable(RenderError error)
{
    return error == RenderError::DspFailure;
}

namespace {

std::uint64_t mix(std::uint64_t hash, std::uint64_t value)
{
    hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
    return hash;
}

std::uint64_t mixFloat(std::uint64_t hash, float sample)
{
    std::uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(sample), "float de 32 bits");
    std::memcpy(&bits, &sample, sizeof(bits));
    return mix(hash, bits);
}

} // namespace

SourceIdentity inspectSource(const Project &project)
{
    const auto &audio = project.getAudioData();
    SourceIdentity identity;
    identity.frameCount = static_cast<int>(audio.melSpectrogram.size());
    identity.sampleRate = audio.sampleRate;
    identity.sampleCount = audio.waveform.getNumSamples();
    identity.channels = audio.waveform.getNumChannels();

    // La fuente pristina manda: es la que el DSP lee para el blend. Ocho sondas
    // bastan para que sustituir el audio por otro de la misma longitud cambie
    // la firma, sin recorrer la onda entera en cada cadena.
    const bool fromOriginal = audio.originalWaveform.getNumSamples() > 0;
    const auto &source = fromOriginal ? audio.originalWaveform : audio.waveform;
    identity.analysisGeneration = audio.analysisGeneration;
    identity.probesFromOriginal = fromOriginal;

    std::uint64_t epoch = 1469598103934665603ull;
    epoch = mix(epoch, static_cast<std::uint64_t>(identity.sampleCount));
    epoch = mix(epoch, static_cast<std::uint64_t>(identity.channels));
    epoch = mix(epoch, static_cast<std::uint64_t>(identity.sampleRate));
    epoch = mix(epoch, static_cast<std::uint64_t>(identity.frameCount));
    epoch = mix(epoch, static_cast<std::uint64_t>(audio.f0.size()));
    // V5 (D-405): un reanalisis de la misma onda deja iguales el tamano del
    // mel, el de F0 y las ocho sondas. La generacion explicita es lo unico que
    // lo distingue, y es lo que impide publicar un bloque renderizado con el
    // analisis anterior.
    epoch = mix(epoch, identity.analysisGeneration);
    const int probes = 8;
    for (int i = 0; i < probes && source.getNumSamples() > 0 &&
                    source.getNumChannels() > 0;
         ++i)
    {
        const auto sampleIndex = static_cast<int>(
            (static_cast<juce::int64>(i) * source.getNumSamples()) /
            probes);
        epoch = mixFloat(epoch, source.getSample(0, sampleIndex));
    }
    identity.epoch = epoch;

    identity.ready = identity.frameCount > 0 && !audio.f0.empty() &&
                     identity.sampleCount > 0;
    return identity;
}

bool sourceMatchesForPublish(const SourceIdentity &expected,
                             const SourceIdentity &live)
{
    if (!expected.ready || !live.ready)
        return false;
    if (expected.frameCount != live.frameCount ||
        expected.sampleCount != live.sampleCount ||
        expected.sampleRate != live.sampleRate ||
        expected.channels != live.channels ||
        expected.analysisGeneration != live.analysisGeneration)
        return false;
    // El epoch solo es comparable si sus sondas salieron de la onda pristina:
    // con la onda de trabajo, el propio pase la reescribe y el hash cambia por
    // el render legitimo, no porque la fuente sea otra.
    if (expected.probesFromOriginal && live.probesFromOriginal)
        return expected.epoch == live.epoch;
    return true;
}

std::uint64_t structuralRevision(const Project &project)
{
    std::uint64_t revision = project.getF0DirtyRevision();
    for (const auto &note : project.getNotes())
        revision = std::max(revision, note.getDirtyRevision());
    return revision;
}

namespace {

// Solapa con el padding D-248: dos bloques del plan pueden compartir un tramo
// en la frontera (los silencios de 60 tramas). El solape se mide sobre la
// geometria del plan, no sobre las notas.
bool blocksOverlap(const renderPlan::Block &a, const renderPlan::Block &b)
{
    return a.startFrame < b.endFrame && b.startFrame < a.endFrame;
}

} // namespace

Result<GatedBlock> gateBlock(const renderPlan::Plan &plan, int blockIndex,
                             const Project &project,
                             const SourceIdentity &source)
{
    if (blockIndex < 0 || blockIndex >= static_cast<int>(plan.blocks.size()))
        return Result<GatedBlock>::failure(RenderError::InvalidRange);

    if (!source.ready)
        return Result<GatedBlock>::failure(RenderError::SourceNotReady);

    const auto &block = plan.blocks[static_cast<size_t>(blockIndex)];
    if (block.endFrame <= block.startFrame || block.startFrame < 0)
        return Result<GatedBlock>::failure(RenderError::InvalidRange);

    GatedBlock gated;
    gated.block = block;
    gated.source = source;
    gated.revision = structuralRevision(project);

    // V5 (D-405): la revision del rango F0 forma parte del plan y se revalida
    // aqui. Antes solo se comparaban las notas; una edicion que solo tocaba F0
    // (curva, no geometria) dejaba pasar el bloque y se publicaba audio
    // renderizado con la curva anterior.
    if (plan.f0Revision != project.getF0DirtyRevision())
        return Result<GatedBlock>::failure(RenderError::StalePlan);

    const auto &notes = project.getNotes();
    if (static_cast<int>(notes.size()) != 0 && !block.notes.empty())
    {
        // D-292: la lista cambio de forma (split/merge) antes del pase. Los
        // indices del plan ya no identifican las mismas notas.
        for (const auto &ref : block.notes)
        {
            if (ref.index < 0 || ref.index >= static_cast<int>(notes.size()))
                return Result<GatedBlock>::failure(RenderError::StalePlan);
        }
    }

    // Frescura por nota: misma revision y misma geometria. Comparar solo la
    // revision dejaria pasar un cambio de tiempo que no re-marco la nota.
    for (const auto &ref : block.notes)
    {
        const auto &note = notes[static_cast<size_t>(ref.index)];
        if (note.getDirtyRevision() != ref.dirtyRevision)
            return Result<GatedBlock>::failure(RenderError::StalePlan);
        if (note.getStartFrame() != ref.startFrame ||
            note.getEndFrame() != ref.endFrame)
            return Result<GatedBlock>::failure(RenderError::StalePlan);
    }

    for (int i = 0; i < static_cast<int>(plan.blocks.size()); ++i)
    {
        if (i == blockIndex)
            continue;
        const auto &other = plan.blocks[static_cast<size_t>(i)];
        if (!blocksOverlap(block, other))
            continue;
        if (i < blockIndex)
            gated.previousBlock = i;
        else if (gated.nextBlock < 0)
            gated.nextBlock = i;
    }

    return Result<GatedBlock>::success(std::move(gated));
}

void BlockStaging::capture(const juce::AudioBuffer<float> &buffer,
                           int firstSample, int lastSample)
{
    clear();
    const int total = buffer.getNumSamples();
    const int first = std::clamp(firstSample, 0, total);
    const int last = std::clamp(lastSample, first, total);
    if (last <= first || buffer.getNumChannels() <= 0)
        return;

    firstSample_ = first;
    lastSample_ = last;
    const int samples = last - first;
    const int channels = buffer.getNumChannels();
    if (samples <= kMaxCopySamples)
    {
        hasCopy_ = true;
        prior_.setSize(channels, samples, false, true, true);
        for (int channel = 0; channel < channels; ++channel)
            prior_.copyFrom(channel, 0, buffer, channel, first, samples);
        return;
    }

    // V5 (D-405): tramo grande. Antes no habia copia y una publicacion
    // rechazada dejaba el audio no finito en el buffer. Se vierte a un fichero
    // temporal (hilo de mensajes, no RT) para poder volver bit a bit.
    const unsigned long long bytes =
        static_cast<unsigned long long>(samples) *
        static_cast<unsigned long long>(channels) * sizeof(float);
    if (bytes > kMaxSpillBytes)
        return; // ni RAM ni disco: se valida, sin vuelta atras (como antes)

    auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                   .getChildFile("tunex-render-staging");
    if (!dir.createDirectory())
        return;
    auto target = dir.getNonexistentChildFile("block", ".pcm", false);
    auto spill = std::make_unique<juce::TemporaryFile>(target);
    juce::FileOutputStream out(spill->getFile());
    if (!out.openedOk())
        return;
    out.setPosition(0);
    for (int channel = 0; channel < channels; ++channel)
        out.write(buffer.getReadPointer(channel, first),
                  static_cast<size_t>(samples) * sizeof(float));
    out.flush();
    if (out.getStatus().failed())
        return;

    spill_ = std::move(spill);
    spilled_ = true;
    spilledBytes_ = bytes;
    spilledChannels_ = channels;
    hasCopy_ = true;
}

void BlockStaging::restore(juce::AudioBuffer<float> &buffer) const
{
    if (!hasCopy_ || !valid())
        return;
    const int available =
        std::min(lastSample_, buffer.getNumSamples()) - firstSample_;
    if (available <= 0)
        return;

    if (spilled_)
    {
        if (spill_ == nullptr)
            return;
        juce::FileInputStream in(spill_->getFile());
        if (!in.openedOk())
            return;
        const int channels = buffer.getNumChannels();
        const int storedChannels = std::max(1, spilledChannels_);
        constexpr int kChunkSamples = 1 << 16;
        std::vector<float> chunk(static_cast<size_t>(
            std::min(kChunkSamples, std::max(1, available))));
        for (int channel = 0; channel < channels; ++channel)
        {
            if (channel >= storedChannels)
                break;
            in.setPosition(static_cast<juce::int64>(channel) *
                           static_cast<juce::int64>(lastSample_ - firstSample_) *
                           static_cast<juce::int64>(sizeof(float)));
            int written = 0;
            while (written < available)
            {
                const int count =
                    std::min(static_cast<int>(chunk.size()), available - written);
                const int bytesRead = in.read(chunk.data(),
                                             count * static_cast<int>(sizeof(float)));
                if (bytesRead <= 0)
                    return;
                const int floats = bytesRead / static_cast<int>(sizeof(float));
                if (floats <= 0)
                    return;
                buffer.copyFrom(channel, firstSample_ + written, chunk.data(),
                                floats);
                written += floats;
            }
        }
        return;
    }

    const int channels = std::min(buffer.getNumChannels(), prior_.getNumChannels());
    for (int channel = 0; channel < channels; ++channel)
        buffer.copyFrom(channel, firstSample_, prior_, channel, 0, available);
}

void BlockStaging::clear()
{
    prior_.setSize(0, 0);
    spill_.reset(); // TemporaryFile borra el fichero
    spilled_ = false;
    spilledBytes_ = 0;
    spilledChannels_ = 0;
    hasCopy_ = false;
    firstSample_ = 0;
    lastSample_ = 0;
}

AudioCheck checkCommittedAudio(const juce::AudioBuffer<float> &buffer,
                               int firstSample, int lastSample, int hopSize,
                               int startFrame, int endFrame)
{
    AudioCheck check;
    const int total = buffer.getNumSamples();
    const int first = std::clamp(firstSample, 0, std::max(0, total));
    const int last = std::clamp(lastSample, first, std::max(0, total));
    check.samples = last - first;

    if (hopSize <= 0 || endFrame <= startFrame)
    {
        check.error = RenderError::InvalidRange;
        check.firstBadSample = first;
        return check;
    }

    // El bloque esperado puede quedar recortado por el final del buffer (el
    // ultimo bloque ya lo hace hoy): se exige lo declarado salvo que el tramo
    // llegue al final del buffer, donde solo se exige lo que hay.
    const int expected = (endFrame - startFrame) * hopSize;
    const int available = std::max(0, total - first);
    const int required = last >= total ? std::min(expected, available) : expected;
    if (check.samples <= 0 || check.samples < required)
    {
        check.error = RenderError::InvalidRange;
        check.firstBadSample = first;
        return check;
    }

    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
        const float *data = buffer.getReadPointer(channel);
        for (int sample = first; sample < last; ++sample)
        {
            const float value = data[sample];
            if (!std::isfinite(value))
            {
                check.error = RenderError::DspFailure;
                check.firstBadSample = sample;
                return check;
            }
        }
    }

    const float *front = buffer.getReadPointer(0);
    if (first > 0)
        check.leftSeamStep = std::abs(front[first] - front[first - 1]);
    if (last < total && last > first)
        check.rightSeamStep = std::abs(front[last] - front[last - 1]);

    const float worstStep = std::max(check.leftSeamStep, check.rightSeamStep);
    if (worstStep > kMaxSeamStep)
    {
        check.error = RenderError::DspFailure;
        check.firstBadSample = check.leftSeamStep >= check.rightSeamStep ? first : last - 1;
    }
    return check;
}

void LastGoodRegistry::publish(const Stamp &stamp,
                               const juce::AudioBuffer<float> &buffer,
                               int firstSample, int lastSample)
{
    const int total = buffer.getNumSamples();
    const int first = std::clamp(firstSample, 0, total);
    const int last = std::clamp(lastSample, first, total);
    if (last <= first || buffer.getNumChannels() <= 0 || stamp.startFrame < 0)
        return;

    Entry entry;
    entry.stamp = stamp;
    if (last - first <= BlockStaging::kMaxCopySamples)
    {
        entry.samples.setSize(buffer.getNumChannels(), last - first, false, true,
                              true);
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            entry.samples.copyFrom(channel, 0, buffer, channel, first,
                                   last - first);
    }

    for (auto &existing : entries_)
    {
        if (sameBlock(existing.stamp, stamp))
        {
            existing = std::move(entry);
            return;
        }
    }
    entries_.push_back(std::move(entry));
}

bool LastGoodRegistry::isValid(const Stamp &live) const
{
    for (const auto &entry : entries_)
    {
        if (!sameBlock(entry.stamp, live))
            continue;
        return entry.stamp.revision == live.revision &&
               entry.stamp.sourceEpoch == live.sourceEpoch;
    }
    return false;
}

bool LastGoodRegistry::invalidateIfChanged(const Stamp &live)
{
    for (auto it = entries_.begin(); it != entries_.end(); ++it)
    {
        if (!sameBlock(it->stamp, live))
            continue;
        if (it->stamp.revision == live.revision &&
            it->stamp.sourceEpoch == live.sourceEpoch)
            return false;
        entries_.erase(it);
        return true;
    }
    return false;
}

void LastGoodRegistry::invalidate(int startFrame, int endFrame)
{
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const Entry &entry)
                                  {
                                      return entry.stamp.startFrame == startFrame &&
                                             entry.stamp.endFrame == endFrame;
                                  }),
                   entries_.end());
}

void LastGoodRegistry::clear() { entries_.clear(); }

const juce::AudioBuffer<float> *LastGoodRegistry::samples(int startFrame,
                                                          int endFrame) const
{
    for (const auto &entry : entries_)
        if (entry.stamp.startFrame == startFrame && entry.stamp.endFrame == endFrame)
            return &entry.samples;
    return nullptr;
}

} // namespace renderSafety
