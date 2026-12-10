// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

// 0.5.9: archivo binario del proyecto separado de ProjectSerializer.cpp para
// que el serializador JSON no crezca con el contenedor DAW.

#include "ProjectSerializer.h"
#include "../Domain/MelRebuild.h"
#include "../Domain/NoteAmplitude.h"
#include "../Domain/NotePitch.h"
#include "../Domain/PitchCurveProcessor.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace
{
constexpr std::uint32_t kProjectArchiveMagic = 0x504E4152u; // PNAR
constexpr int kProjectArchiveVersion = 11;
constexpr int kProjectArchiveHasOriginalWaveform = 1 << 0;
constexpr int kProjectArchiveHasMelSpectrogram = 1 << 1;
constexpr int kProjectArchiveHasRenderedWaveform = 1 << 2;

bool writeString(juce::OutputStream& out, const juce::String& text)
{
    const auto bytes = text.getNumBytesAsUTF8();
    return out.writeInt64(static_cast<juce::int64>(bytes)) &&
           out.write(text.toRawUTF8(), bytes);
}

juce::String readString(juce::InputStream& in)
{
    const auto bytes = in.readInt64();
    if (bytes < 0 || bytes > std::numeric_limits<int>::max())
        return {};

    juce::MemoryBlock data(static_cast<size_t>(bytes));
    if (bytes > 0 && in.read(data.getData(), static_cast<int>(bytes)) != bytes)
        return {};

    return juce::String(
        juce::CharPointer_UTF8(static_cast<const char*>(data.getData())),
        static_cast<size_t>(bytes));
}

bool writeFloatVector(juce::OutputStream& out, const std::vector<float>& values)
{
    if (!out.writeInt64(static_cast<juce::int64>(values.size())))
        return false;
    if (values.empty())
        return true;
    return out.write(values.data(), values.size() * sizeof(float));
}

bool readFloatVector(juce::InputStream& in, std::vector<float>& values)
{
    const auto count = in.readInt64();
    if (count < 0 || count > std::numeric_limits<int>::max())
        return false;

    values.resize(static_cast<size_t>(count));
    if (values.empty())
        return true;

    const auto bytes = static_cast<int>(values.size() * sizeof(float));
    return in.read(values.data(), bytes) == bytes;
}

bool writeBoolVector(juce::OutputStream& out, const std::vector<bool>& values)
{
    if (!out.writeInt64(static_cast<juce::int64>(values.size())))
        return false;

    for (bool value : values)
        if (!out.writeByte(value ? 1 : 0))
            return false;
    return true;
}

bool readBoolVector(juce::InputStream& in, std::vector<bool>& values)
{
    const auto count = in.readInt64();
    if (count < 0 || count > std::numeric_limits<int>::max())
        return false;

    values.assign(static_cast<size_t>(count), false);
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = in.readByte() != 0;
    return true;
}

bool writeAudioBuffer(juce::OutputStream& out,
                      const juce::AudioBuffer<float>& buffer)
{
    if (!out.writeInt(buffer.getNumChannels()) ||
        !out.writeInt(buffer.getNumSamples()))
        return false;

    const auto bytes = static_cast<size_t>(buffer.getNumSamples()) *
                       sizeof(float);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        if (bytes > 0 && !out.write(buffer.getReadPointer(ch), bytes))
            return false;
    return true;
}

bool readAudioBuffer(juce::InputStream& in, juce::AudioBuffer<float>& buffer)
{
    const int channels = in.readInt();
    const int samples = in.readInt();
    if (channels < 0 || samples < 0)
        return false;

    buffer.setSize(channels, samples, false, false, true);
    buffer.clear();
    const auto bytes = static_cast<size_t>(samples) * sizeof(float);
    for (int ch = 0; ch < channels; ++ch)
        if (bytes > 0 &&
            in.read(buffer.getWritePointer(ch), static_cast<int>(bytes)) !=
                static_cast<int>(bytes))
            return false;
    return true;
}

bool readMel(juce::InputStream& in, std::vector<std::vector<float>>& mel)
{
    const auto frames = in.readInt64();
    if (frames < 0 || frames > std::numeric_limits<int>::max())
        return false;

    mel.resize(static_cast<size_t>(frames));
    for (auto& frame : mel)
        if (!readFloatVector(in, frame))
            return false;
    return true;
}
} // namespace

bool ProjectSerializer::toBinaryArchive(const Project& project,
                                        juce::MemoryBlock& destData,
                                        BinaryArchiveMode mode)
{
    destData.setSize(0);
    juce::MemoryOutputStream out(destData, false);
    return toBinaryArchive(project, out, mode);
}

bool ProjectSerializer::toBinaryArchive(const Project& project,
                                        juce::OutputStream& out,
                                        BinaryArchiveMode mode)
{
    // 0.5.9 (D-494): además del modelo, el archivo lleva la huella del modelo
    // guardado y la del modelo que produjo el audio persistido. Al cargar, si
    // no coinciden, el audio es de una edición anterior y se descarta.
    //
    // El audio persistido es SIEMPRE el render procesado
    // (buildPersistenceAudio): la vista de bypass no se guarda. Un proyecto
    // editado incluye su waveform en el archivo aunque sea host-backed; sin
    // ediciones se omite y la hidratación la reconstruye desde la fuente.
    const auto modelRevision = project.computeModelFingerprint();
    const bool hasPendingAudio =
        project.hasDirtyNotes() || project.hasF0DirtyRange();
    // 1 = "audio atrasado" explícito; 0 queda reservado para archivos viejos.
    const auto audioRevision = hasPendingAudio ? 1ull : modelRevision;

    auto metadata = toJson(project, false, false);
    if (auto *metadataObject = metadata.getDynamicObject())
    {
        metadataObject->setProperty(
            "modelRevision",
            juce::String::toHexString(
                static_cast<juce::int64>(modelRevision)));
        metadataObject->setProperty(
            "audioRevision",
            juce::String::toHexString(
                static_cast<juce::int64>(audioRevision)));
    }
    const auto metadataJson = juce::JSON::toString(metadata, false);
    const auto& audioData = project.getAudioData();
    const bool includeSourceDerivedData =
        mode == BinaryArchiveMode::selfContained;
    const bool includeRenderedWaveform =
        includeSourceDerivedData || project.hasRegionEdits();
    // The mel spectrogram is a pure function of originalWaveform, so v10+
    // archives omit it (~8MB for a 3 minute take) and rebuild it on load.
    const int archiveFlags =
        (includeSourceDerivedData ? kProjectArchiveHasOriginalWaveform : 0) |
        (includeRenderedWaveform ? kProjectArchiveHasRenderedWaveform : 0);

    if (!out.writeInt(static_cast<int>(kProjectArchiveMagic)) ||
        !out.writeInt(kProjectArchiveVersion) ||
        !out.writeInt(archiveFlags) ||
        !writeString(out, metadataJson) ||
        (includeRenderedWaveform &&
         !writeAudioBuffer(out, project.buildPersistenceAudio())) ||
        (includeSourceDerivedData &&
         !writeAudioBuffer(out, audioData.originalWaveform)) ||
        !writeFloatVector(out, audioData.f0) ||
        !writeFloatVector(out, audioData.rawF0) ||
        !writeFloatVector(out, audioData.cleanedF0) ||
        !writeFloatVector(out, audioData.denseF0) ||
        !writeFloatVector(out, audioData.baseF0) ||
        !writeFloatVector(out, audioData.basePitch) ||
        !writeFloatVector(out, audioData.deltaPitch) ||
        !writeBoolVector(out, audioData.voicedMask) ||
        !writeBoolVector(out, audioData.vadMask))
        return false;

    if (!out.writeInt64(
            static_cast<juce::int64>(audioData.segmentDebugChunks.size())))
        return false;
    for (const auto& chunk : audioData.segmentDebugChunks) {
        if (!out.writeInt(chunk.chunkIndex) ||
            !out.writeInt(chunk.startFrame) ||
            !out.writeInt(chunk.endFrame) ||
            !out.writeInt(chunk.shortRestThreshold) ||
            !out.writeInt64(static_cast<juce::int64>(chunk.events.size())))
            return false;

        for (const auto& event : chunk.events) {
            if (!out.writeInt(event.startFrame) ||
                !out.writeInt(event.endFrame) ||
                !out.writeInt(event.attachedStartFrame) ||
                !out.writeFloat(event.midiNote) ||
                !out.writeBool(event.isRest) ||
                !out.writeFloat(event.durationSeconds) ||
                !out.writeInt(event.durationFrames))
                return false;
        }
    }

    const auto& notes = project.getNotes();
    if (!out.writeInt64(static_cast<juce::int64>(notes.size())))
        return false;
    for (const auto& note : notes) {
        if (!writeFloatVector(out, note.getOriginalDeltaPitch()) ||
            !writeFloatVector(out, note.getDeltaPitch()) ||
            !writeFloatVector(out, note.getBakedDeltaPitch()) ||
            !writeFloatVector(out, note.getF0Values()) ||
            !writeFloatVector(out, note.getPencilPitch()))
            return false;
        std::vector<bool> pencilMask;
        pencilMask.reserve(note.getPencilMask().size());
        for (auto covered : note.getPencilMask())
            pencilMask.push_back(covered != 0);
        if (!writeBoolVector(out, pencilMask))
            return false;
    }

    return true;
}

bool ProjectSerializer::fromBinaryArchive(Project& project, const void* data,
                                          size_t sizeInBytes)
{
    if (!data || sizeInBytes < 8)
        return false;

    juce::MemoryInputStream in(data, sizeInBytes, false);
    if (static_cast<std::uint32_t>(in.readInt()) != kProjectArchiveMagic)
        return false;
    const int archiveVersion = in.readInt();
    if (archiveVersion < 1 || archiveVersion > kProjectArchiveVersion)
        return false;

    const int archiveFlags =
        archiveVersion >= 4 ? in.readInt() : kProjectArchiveHasOriginalWaveform;
    const bool hasOriginalWaveform =
        (archiveFlags & kProjectArchiveHasOriginalWaveform) != 0;
    // Versions before 7 always stored the rendered project waveform.
    const bool hasRenderedWaveform =
        archiveVersion < 7 ||
        (archiveFlags & kProjectArchiveHasRenderedWaveform) != 0;
    // Versions before 6 always stored the global mel spectrogram, including
    // host-backed archives that omitted only originalWaveform.
    const bool hasMelSpectrogram =
        archiveVersion < 6 ||
        (archiveFlags & kProjectArchiveHasMelSpectrogram) != 0;

    const auto metadataJson = readString(in);
    auto metadata = juce::JSON::parse(metadataJson);
    if (!metadata.isObject() || !fromJson(project, metadata))
        return false;

    auto& audioData = project.getAudioData();
    if (hasRenderedWaveform) {
        if (!readAudioBuffer(in, audioData.waveform))
            return false;
    } else {
        audioData.waveform.setSize(0, 0);
    }
    if (hasOriginalWaveform) {
        if (!readAudioBuffer(in, audioData.originalWaveform))
            return false;
    } else {
        audioData.originalWaveform.setSize(0, 0);
    }
    if (!readFloatVector(in, audioData.f0))
        return false;

    if (archiveVersion >= 3) {
        if (!readFloatVector(in, audioData.rawF0) ||
            !readFloatVector(in, audioData.cleanedF0) ||
            !readFloatVector(in, audioData.denseF0))
            return false;
    }

    if (!readFloatVector(in, audioData.baseF0) ||
        !readFloatVector(in, audioData.basePitch) ||
        !readFloatVector(in, audioData.deltaPitch) ||
        !readBoolVector(in, audioData.voicedMask) ||
        !readBoolVector(in, audioData.vadMask))
        return false;
    if (hasMelSpectrogram) {
        if (!readMel(in, audioData.melSpectrogram))
            return false;
    } else {
        audioData.melSpectrogram.clear();
    }

    const auto debugChunkCount = in.readInt64();
    if (debugChunkCount < 0 ||
        debugChunkCount > std::numeric_limits<int>::max())
        return false;
    audioData.segmentDebugChunks.clear();
    audioData.segmentDebugChunks.reserve(static_cast<size_t>(debugChunkCount));
    for (juce::int64 i = 0; i < debugChunkCount; ++i) {
        AudioData::SegmentDebugChunk chunk;
        chunk.chunkIndex = in.readInt();
        chunk.startFrame = in.readInt();
        chunk.endFrame = in.readInt();
        chunk.shortRestThreshold = in.readInt();

        const auto eventCount = in.readInt64();
        if (eventCount < 0 || eventCount > std::numeric_limits<int>::max())
            return false;
        chunk.events.reserve(static_cast<size_t>(eventCount));
        for (juce::int64 eventIndex = 0; eventIndex < eventCount;
             ++eventIndex) {
            AudioData::SegmentDebugEvent event;
            event.startFrame = in.readInt();
            event.endFrame = in.readInt();
            event.attachedStartFrame = in.readInt();
            event.midiNote = in.readFloat();
            event.isRest = in.readBool();
            event.durationSeconds = in.readFloat();
            event.durationFrames = in.readInt();
            chunk.events.push_back(event);
        }
        audioData.segmentDebugChunks.push_back(std::move(chunk));
    }

    const auto noteCount = in.readInt64();
    if (noteCount < 0 || noteCount > std::numeric_limits<int>::max() ||
        static_cast<size_t>(noteCount) != project.getNotes().size())
        return false;

    for (auto& note : project.getNotes()) {
        std::vector<float> originalDelta;
        std::vector<float> delta;
        std::vector<float> bakedDelta;
        std::vector<float> f0Values;

        if (!readFloatVector(in, originalDelta) ||
            !readFloatVector(in, delta))
            return false;
        if (archiveVersion >= 9 && !readFloatVector(in, bakedDelta))
            return false;
        if (!readFloatVector(in, f0Values))
            return false;

        std::vector<float> pencilPitch;
        std::vector<bool> pencilMask;
        if (archiveVersion >= 11) {
            if (!readFloatVector(in, pencilPitch) ||
                !readBoolVector(in, pencilMask))
                return false;
        }

        // Version 1 stored two redundant per-note waveform caches. Consume
        // them for backward compatibility; version 2 derives both views from
        // the project-level waveform buffers.
        if (archiveVersion == 1) {
            std::vector<float> obsoleteClipWaveform;
            std::vector<float> obsoleteSrcClipWaveform;
            if (!readFloatVector(in, obsoleteClipWaveform) ||
                !readFloatVector(in, obsoleteSrcClipWaveform))
                return false;
        }

        // Versions through 7 stored a full per-note synthesized waveform.
        // Consume it for compatibility, retain only the semantic fact that
        // the note contributed rendered audio, and let the project-level or
        // processed-region composite remain authoritative.
        bool hadLegacySynthWaveform = false;
        if (archiveVersion <= 7) {
            in.readInt(); // obsolete synth preroll
            std::vector<float> obsoleteSynthWaveform;
            if (!readFloatVector(in, obsoleteSynthWaveform))
                return false;
            hadLegacySynthWaveform = !obsoleteSynthWaveform.empty();
        }

        // Versions 1-4 stored a redundant per-note copy of mel frames.
        // Source frame ranges identify the same data in the project-level mel
        // spectrogram, so consume the legacy field without retaining it.
        if (archiveVersion <= 4) {
            std::vector<std::vector<float>> obsoleteClipMel;
            if (!readMel(in, obsoleteClipMel))
                return false;
        }

        if (!originalDelta.empty())
            note.setOriginalDeltaPitch(std::move(originalDelta));
        if (!delta.empty())
            note.setDeltaPitch(std::move(delta));
        if (!bakedDelta.empty())
            note.setBakedDeltaPitch(std::move(bakedDelta));
        if (!f0Values.empty())
            note.setF0Values(std::move(f0Values));
        if (archiveVersion >= 11) {
            std::vector<std::uint8_t> mask;
            mask.reserve(pencilMask.size());
            for (bool covered : pencilMask)
                mask.push_back(covered ? 1 : 0);
            note.setPencil(std::move(pencilPitch), std::move(mask));
        }
        if (hadLegacySynthWaveform) {
            note.setRenderedEdit(true);
            note.setSynthDirty(false);
        }
    }

    if (audioData.baseF0.empty())
        audioData.baseF0 = audioData.f0;
    if (audioData.rawF0.empty()) {
        audioData.rawF0 = audioData.f0;
        if (audioData.voicedMask.size() == audioData.rawF0.size()) {
            for (size_t i = 0; i < audioData.rawF0.size(); ++i)
                if (!audioData.voicedMask[i])
                    audioData.rawF0[i] = 0.0f;
        }
    }
    if (audioData.cleanedF0.empty())
        audioData.cleanedF0 = audioData.rawF0;
    if (audioData.denseF0.empty())
        audioData.denseF0 = audioData.f0;

    // v10+ archives omit the mel spectrogram, which is a deterministic
    // function of the pristine source waveform. Rebuild it with exactly the
    // parameters EditorController analysed with; the DSP lives in
    // Audio/DSP/MelRebuild.cpp behind a Domain declaration so Models does not
    // include Audio. Host-backed ARA archives carry no originalWaveform and
    // are hydrated from the host instead.
    melRebuild::rebuildIfMissing(audioData);

    project.setModified(false);
    return true;
}

