#include "../Domain/NoteAmplitude.h"
#include "ProjectSerializer.h"
#include "../Domain/MelRebuild.h"
#include "../Utils/Core/Constants.h"
#include "../Domain/PitchCurveProcessor.h"
#include "../Domain/NotePitch.h"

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

// D-225: v5 stored the union transition on the arriving (right) note as
// `slideMs`; the field now lives on the left note as `transitionOutMs` (the
// selected note owns the union with the next one). Once the whole note list is
// loaded, move every legacy value to the previous note in timeline order.
// A value on the first note has no union to its left and is discarded.
void migrateLegacySlideMs(Project& project, const juce::var& notesVar)
{
    if (!notesVar.isArray())
        return;

    struct Legacy
    {
        int startFrame = 0;
        int endFrame = 0;
        int ms = 0;
    };
    std::vector<Legacy> legacy;
    for (int i = 0; i < notesVar.size(); ++i)
    {
        const auto noteVar = notesVar[i];
        if (!noteVar.isObject())
            continue;
        if (noteVar.hasProperty("transitionOutMs"))
            continue; // already the new format
        if (!noteVar.hasProperty("slideMs"))
            continue;
        Legacy entry;
        entry.startFrame = static_cast<int>(noteVar.getProperty("startFrame", 0));
        entry.endFrame = static_cast<int>(noteVar.getProperty("endFrame", 0));
        entry.ms = static_cast<int>(noteVar.getProperty("slideMs", 0));
        if (entry.ms > 0)
            legacy.push_back(entry);
    }
    if (legacy.empty())
        return;

    auto& notes = project.getNotes();
    for (const auto& entry : legacy)
    {
        size_t index = notes.size();
        for (size_t i = 0; i < notes.size(); ++i)
        {
            if (!notes[i].isRest() &&
                notes[i].getStartFrame() == entry.startFrame &&
                notes[i].getEndFrame() == entry.endFrame)
            {
                index = i;
                break;
            }
        }
        if (index == 0 || index >= notes.size())
            continue; // first note (or unmatchable): no union to the left

        size_t previous = index;
        while (previous > 0)
        {
            --previous;
            if (!notes[previous].isRest())
                break;
        }
        if (previous >= index || notes[previous].isRest())
            continue;
        if (notes[previous].getTransitionOutMs() == 0)
            notes[previous].setTransitionOutMs(entry.ms);
    }
}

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

bool ProjectSerializer::saveToFile(const Project& project, const juce::File& file) {
    // A .pitchnet document is self-contained: retain its rendered waveform and
    // analysis caches so it can reopen without the original source audio.
    auto json = toJson(project, true, true);
    auto jsonString = juce::JSON::toString(json, true); // Pretty print

    return file.replaceWithText(jsonString);
}

bool ProjectSerializer::loadFromFile(Project& project, const juce::File& file) {
    auto jsonString = file.loadFileAsString();
    if (jsonString.isEmpty())
        return false;

    auto json = juce::JSON::parse(jsonString);
    if (!json.isObject())
        return false;

    return fromJson(project, json);
}

juce::var ProjectSerializer::toJson(const Project& project,
                                    bool includeAnalysisCache,
                                    bool includePitchData) {
    auto* obj = new juce::DynamicObject();

    // Metadata
    obj->setProperty("formatVersion", FORMAT_VERSION);
    obj->setProperty("name", project.getName());
    obj->setProperty("audioPath", project.getFilePath().getFullPathName());
    obj->setProperty("audioSha256", project.getAudioSha256());

    obj->setProperty("uiWidth", project.uiWidth);
    obj->setProperty("uiHeight", project.uiHeight);
    obj->setProperty("thumbnailVisible", project.thumbnailVisible);

    // Audio settings
    obj->setProperty("sampleRate", project.getAudioData().sampleRate);
    obj->setProperty("timelineOffsetSeconds",
                     project.getAudioData().timelineOffsetSeconds);
    juce::Array<juce::var> regionRanges;
    for (const auto &[start, end] :
         project.getAudioData().playbackRegionRanges) {
        juce::Array<juce::var> range;
        range.add(start);
        range.add(end);
        regionRanges.add(range);
    }
    obj->setProperty("playbackRegionRanges", regionRanges);

    // Global parameters
    obj->setProperty("globalPitchOffset", project.getGlobalPitchOffset());
    obj->setProperty("formantShift", project.getFormantShift());
    obj->setProperty("volume", project.getVolume());
    if (project.isBypassProcessing())
        obj->setProperty("bypassProcessing", true);
    obj->setProperty("pitchCenter", project.getPitchCenter());
    // Per-document engine (D-174). Omitted when the document follows the
    // shared preference, so projects written before the field keep loading.
    if (const auto engine = project.getSynthesisEngine())
        obj->setProperty("synthesisEngine",
                         synthesisEngineTypeToString(*engine));
    obj->setProperty("scaleMode", static_cast<int>(project.getScaleMode()));
    obj->setProperty("preferredScaleMode",
                     static_cast<int>(project.getRegionKeyMode()));
    obj->setProperty("scaleRootNote", project.getRegionKeyRoot());
    obj->setProperty("detectedKeyRoot", project.getDetectedScaleRootNote());
    obj->setProperty("detectedKeyMode", static_cast<int>(project.getDetectedScaleMode()));
    // 0.4.0 (V4): additive flag. An old project has no key and loads invalid.
    obj->setProperty("detectedKeyValid", project.hasDetectedKey());
    obj->setProperty("useProjectKey", project.getUseProjectKey());
    obj->setProperty("projectKeyRoot", project.getProjectKeyRoot());
    obj->setProperty("projectKeyMode", static_cast<int>(project.getProjectKeyMode()));
    obj->setProperty("projectKeyInitialized", project.getMacroParameters()->projectKeyInitialized);
    obj->setProperty("pitchReferenceHz", project.getPitchReferenceHz());
    obj->setProperty("snapToSemitones", project.getSnapToSemitones());
    obj->setProperty("dragSnapMode",
                     static_cast<int>(project.getDragSnapMode()));
    obj->setProperty("timelineDisplayMode",
                     static_cast<int>(project.getTimelineDisplayMode()));
    obj->setProperty("timelineBeatNumerator", project.getTimelineBeatNumerator());
    obj->setProperty("timelineBeatDenominator", project.getTimelineBeatDenominator());
    obj->setProperty("timelineTempoBpm", project.getTimelineTempoBpm());
    obj->setProperty("timelineGridDivision",
                     static_cast<int>(project.getTimelineGridDivision()));
    obj->setProperty("timelineSnapCycle", project.getTimelineSnapCycle());

    // Loop range
    const auto& loopRange = project.getLoopRange();
    auto* loopObj = new juce::DynamicObject();
    loopObj->setProperty("enabled", loopRange.enabled);
    loopObj->setProperty("start", loopRange.startSeconds);
    loopObj->setProperty("end", loopRange.endSeconds);
    obj->setProperty("loop", juce::var(loopObj));

    // Notes array
    juce::Array<juce::var> notesArray;
    for (const auto& note : project.getNotes()) {
        notesArray.add(noteToJson(note, includeAnalysisCache,
                                  includePitchData));
    }
    obj->setProperty("notes", notesArray);

    // D-311: materialized MIDI guides. Additive key: an old build that rewrites
    // the project loses them, exactly like any other unknown key, and a project
    // without guides loads with an empty vector. FORMAT_VERSION stays 5.
    juce::Array<juce::var> guidesArray;
    for (const auto& guide : project.getMidiGuides()) {
        auto* guideObj = new juce::DynamicObject();
        guideObj->setProperty("id", juce::String(guide.id));
        guideObj->setProperty("label", juce::String(guide.label));
        guideObj->setProperty("kind", juce::String(guide.kind));
        guideObj->setProperty("importedAt", juce::String(guide.importedAt));
        juce::Array<juce::var> guideNotes;
        guideNotes.ensureStorageAllocated(
            static_cast<int>(guide.notes.size()));
        for (const auto& note : guide.notes) {
            juce::Array<juce::var> entry;
            entry.add(note.startQuarter);
            entry.add(note.endQuarter);
            entry.add(static_cast<double>(note.pitch));
            entry.add(static_cast<double>(note.velocity));
            guideNotes.add(juce::var(entry));
        }
        guideObj->setProperty("notes", juce::var(guideNotes));
        guidesArray.add(juce::var(guideObj));
    }
    obj->setProperty("midiGuides", guidesArray);

    if (includePitchData)
        obj->setProperty("pitchData", pitchDataToJson(project.getAudioData()));
    if (includeAnalysisCache) {
        obj->setProperty("waveform", audioBufferToJson(project.getAudioData().waveform));
        obj->setProperty("originalWaveform",
                         audioBufferToJson(project.getAudioData().originalWaveform));
        obj->setProperty("melSpectrogram",
                         melSpectrogramToJson(project.getAudioData().melSpectrogram));
    }

    juce::Array<juce::var> segmentRanges;
    for (const auto& range : project.getAudioData().segmentChunkRanges) {
        juce::Array<juce::var> rangeArray;
        rangeArray.add(range.first);
        rangeArray.add(range.second);
        segmentRanges.add(rangeArray);
    }
    obj->setProperty("segmentChunkRanges", segmentRanges);

    if (includeAnalysisCache) {
        juce::Array<juce::var> debugChunks;
        for (const auto& chunk : project.getAudioData().segmentDebugChunks) {
            auto* chunkObj = new juce::DynamicObject();
            chunkObj->setProperty("chunkIndex", chunk.chunkIndex);
            chunkObj->setProperty("startFrame", chunk.startFrame);
            chunkObj->setProperty("endFrame", chunk.endFrame);
            chunkObj->setProperty("shortRestThreshold", chunk.shortRestThreshold);
            juce::Array<juce::var> events;
            for (const auto& event : chunk.events) {
                auto* eventObj = new juce::DynamicObject();
                eventObj->setProperty("startFrame", event.startFrame);
                eventObj->setProperty("endFrame", event.endFrame);
                eventObj->setProperty("attachedStartFrame", event.attachedStartFrame);
                eventObj->setProperty("midiNote", event.midiNote);
                eventObj->setProperty("isRest", event.isRest);
                eventObj->setProperty("durationSeconds", event.durationSeconds);
                eventObj->setProperty("durationFrames", event.durationFrames);
                events.add(juce::var(eventObj));
            }
            chunkObj->setProperty("events", events);
            debugChunks.add(juce::var(chunkObj));
        }
        obj->setProperty("segmentDebugChunks", debugChunks);
    }

    return juce::var(obj);
}

bool ProjectSerializer::fromJson(Project& project, const juce::var& json) {
    if (!json.isObject())
        return false;

    const int formatVersion =
        static_cast<int>(json.getProperty("formatVersion", 1));
    if (formatVersion < 1 || formatVersion > FORMAT_VERSION)
        return false;

    // Metadata
    project.setName(json.getProperty("name", "Untitled").toString());
    project.setFilePath(juce::File(json.getProperty("audioPath", "").toString()));
    project.setAudioSha256(json.getProperty("audioSha256", "").toString());

    project.uiWidth = juce::jlimit(0, 16384, static_cast<int>(json.getProperty("uiWidth", 0)));
    project.uiHeight = juce::jlimit(0, 16384, static_cast<int>(json.getProperty("uiHeight", 0)));
    project.thumbnailVisible = static_cast<bool>(json.getProperty("thumbnailVisible", false));

    // Audio settings
    auto& audioData = project.getAudioData();
    audioData.sampleRate = json.getProperty("sampleRate", 44100);
    audioData.timelineOffsetSeconds =
        static_cast<double>(json.getProperty("timelineOffsetSeconds", 0.0));
    audioData.playbackRegionRanges.clear();
    if (auto *ranges = json.getProperty("playbackRegionRanges", juce::var())
                           .getArray()) {
        for (const auto &rangeVar : *ranges) {
            if (auto *range = rangeVar.getArray(); range && range->size() >= 2)
                audioData.playbackRegionRanges.emplace_back(
                    static_cast<double>((*range)[0]),
                    static_cast<double>((*range)[1]));
        }
    }

    // Load the stored region key before resolving inheritance.
    project.setUseProjectKey(false);

    // D-311: MIDI guides (absent in older projects -> empty).
    project.getMidiGuides().clear();
    if (auto* guides = json.getProperty("midiGuides", juce::var()).getArray()) {
        for (const auto& guideVar : *guides) {
            if (!guideVar.isObject())
                continue;
            GuideSource guide;
            guide.id = guideVar.getProperty("id", "").toString().toStdString();
            guide.label =
                guideVar.getProperty("label", "").toString().toStdString();
            guide.kind =
                guideVar.getProperty("kind", "file").toString().toStdString();
            guide.importedAt =
                guideVar.getProperty("importedAt", "").toString().toStdString();
            if (auto* guideNotes =
                    guideVar.getProperty("notes", juce::var()).getArray()) {
                for (const auto& entryVar : *guideNotes) {
                    if (auto* values = entryVar.getArray()) {
                        if (values->size() < 3)
                            continue;
                        GuideNote note;
                        note.startQuarter =
                            static_cast<double>((*values)[0]);
                        note.endQuarter = static_cast<double>((*values)[1]);
                        note.pitch =
                            static_cast<float>(static_cast<double>((*values)[2]));
                        note.velocity =
                            values->size() > 3
                                ? static_cast<float>(
                                      static_cast<double>((*values)[3]))
                                : 0.0f;
                        if (note.endQuarter > note.startQuarter)
                            guide.notes.push_back(note);
                    }
                }
            }
            guide.normalise();
            project.getMidiGuides().push_back(std::move(guide));
        }
    }

    // Global parameters
    project.setGlobalPitchOffset(static_cast<float>(json.getProperty("globalPitchOffset", 0.0)));
    project.setFormantShift(static_cast<float>(json.getProperty("formantShift", 0.0)));
    project.setVolume(static_cast<float>(json.getProperty("volume", 0.0)));
    project.setBypassProcessing(
        static_cast<bool>(json.getProperty("bypassProcessing", false)));
    project.setPitchCenter(static_cast<float>(json.getProperty("pitchCenter", 0.0)));
    {
        // D-174: only the three concrete engines are document state. Anything
        // else (absent, empty, unknown) leaves the document following the
        // shared preference, exactly as before the field existed.
        const auto engineText =
            json.getProperty("synthesisEngine", juce::var()).toString();
        if (engineText == "PSOLA")
            project.setSynthesisEngine(SynthesisEngineType::Psola);
        else if (engineText == "Pitchcore")
            project.setSynthesisEngine(SynthesisEngineType::Pitchcore);
        else if (engineText == "Vocoder")
            project.setSynthesisEngine(SynthesisEngineType::Vocoder);
        else
            project.clearSynthesisEngine();
    }
    {
        const int scaleModeValue = static_cast<int>(json.getProperty(
            "scaleMode", static_cast<int>(ScaleMode::Chromatic)));
        if (scaleModeValue >= static_cast<int>(ScaleMode::Chromatic) &&
            scaleModeValue <= static_cast<int>(ScaleMode::WholeTone))
            project.setScaleMode(static_cast<ScaleMode>(scaleModeValue));
        else
            project.setScaleMode(ScaleMode::Chromatic);
    }
    {
        const ScaleMode activeMode = project.getScaleMode();
        const ScaleMode preferredDefault =
            activeMode != ScaleMode::Chromatic ? activeMode : ScaleMode::Major;
        const int preferredModeValue = static_cast<int>(json.getProperty(
            "preferredScaleMode", static_cast<int>(preferredDefault)));
        if (preferredModeValue >= static_cast<int>(ScaleMode::Major) &&
            preferredModeValue <= static_cast<int>(ScaleMode::WholeTone))
            project.setPreferredScaleMode(
                static_cast<ScaleMode>(preferredModeValue));
    }
    project.setScaleRootNote(static_cast<int>(json.getProperty("scaleRootNote", 0)));
    project.setProjectKey(static_cast<int>(json.getProperty("projectKeyRoot", project.getRegionKeyRoot())),
        static_cast<ScaleMode>(static_cast<int>(json.getProperty("projectKeyMode", static_cast<int>(project.getRegionKeyMode())))));
    project.getMacroParameters()->projectKeyInitialized = static_cast<bool>(json.getProperty("projectKeyInitialized", true));
    const int detectedMode = static_cast<int>(json.getProperty("detectedKeyMode", static_cast<int>(project.getRegionKeyMode())));
    project.setDetectedKey(static_cast<int>(json.getProperty("detectedKeyRoot", project.getRegionKeyRoot())),
        detectedMode >= static_cast<int>(ScaleMode::Major) && detectedMode <= static_cast<int>(ScaleMode::WholeTone)
            ? static_cast<ScaleMode>(detectedMode) : ScaleMode::Major);
    if (!static_cast<bool>(json.getProperty("detectedKeyValid", false)))
        project.setDetectedKeyInvalid();
    project.setUseProjectKey(static_cast<bool>(json.getProperty("useProjectKey", true)));
    project.setPitchReferenceHz(static_cast<int>(json.getProperty("pitchReferenceHz", 440)));
    project.setSnapToSemitones(static_cast<bool>(
        json.getProperty("snapToSemitones", false)));
    {
        const int dragSnapModeValue = static_cast<int>(json.getProperty(
            "dragSnapMode", static_cast<int>(DragSnapMode::Chromatic)));
        if (dragSnapModeValue >= static_cast<int>(DragSnapMode::Chromatic) &&
            dragSnapModeValue <= static_cast<int>(DragSnapMode::Scale))
            project.setDragSnapMode(
                static_cast<DragSnapMode>(dragSnapModeValue));
        else
            project.setDragSnapMode(DragSnapMode::Chromatic);
    }
    {
        const int modeValue = static_cast<int>(json.getProperty(
            "timelineDisplayMode", static_cast<int>(TimelineDisplayMode::Beats)));
        if (modeValue >= static_cast<int>(TimelineDisplayMode::Beats) &&
            modeValue <= static_cast<int>(TimelineDisplayMode::Time))
            project.setTimelineDisplayMode(static_cast<TimelineDisplayMode>(modeValue));
        else
            project.setTimelineDisplayMode(TimelineDisplayMode::Beats);
    }
    project.setTimelineBeatSignature(
        static_cast<int>(json.getProperty("timelineBeatNumerator", 4)),
        static_cast<int>(json.getProperty("timelineBeatDenominator", 4)));
    project.setTimelineTempoBpm(
        static_cast<double>(json.getProperty("timelineTempoBpm", 120.0)));
    {
        const int gridValue = static_cast<int>(json.getProperty(
            "timelineGridDivision", static_cast<int>(TimelineGridDivision::Quarter)));
        switch (gridValue)
        {
            case static_cast<int>(TimelineGridDivision::Whole):
            case static_cast<int>(TimelineGridDivision::Half):
            case static_cast<int>(TimelineGridDivision::Quarter):
            case static_cast<int>(TimelineGridDivision::Eighth):
            case static_cast<int>(TimelineGridDivision::Sixteenth):
            case static_cast<int>(TimelineGridDivision::ThirtySecond):
                project.setTimelineGridDivision(static_cast<TimelineGridDivision>(gridValue));
                break;
            default:
                project.setTimelineGridDivision(TimelineGridDivision::Quarter);
                break;
        }
    }
    project.setTimelineSnapCycle(static_cast<bool>(
        json.getProperty("timelineSnapCycle", false)));

    // Loop range
    auto loopVar = json.getProperty("loop", juce::var());
    if (loopVar.isObject()) {
        const double loopStart = loopVar.getProperty("start", 0.0);
        const double loopEnd = loopVar.getProperty("end", 0.0);
        project.setLoopRange(loopStart, loopEnd);
        project.setLoopEnabled(loopVar.getProperty("enabled", false));
    }

    // Notes
    project.clearNotes();
    auto notesVar = json.getProperty("notes", juce::var());
    if (notesVar.isArray()) {
        for (int i = 0; i < notesVar.size(); ++i) {
            Note note;
            if (noteFromJson(note, notesVar[i],
                             project.getPitchCenter() > 0.0001f)) {
                project.addNote(std::move(note));
            }
        }
    }
    migrateLegacySlideMs(project, notesVar);

    // Pitch data
    auto pitchDataVar = json.getProperty("pitchData", juce::var());
    if (pitchDataVar.isObject()) {
        pitchDataFromJson(audioData, pitchDataVar);
    }
    audioBufferFromJson(audioData.waveform,
                        json.getProperty("waveform", juce::var()));
    audioBufferFromJson(audioData.originalWaveform,
                        json.getProperty("originalWaveform", juce::var()));
    melSpectrogramFromJson(audioData.melSpectrogram,
                           json.getProperty("melSpectrogram", juce::var()));
    audioData.segmentChunkRanges.clear();
    if (auto *ranges = json.getProperty("segmentChunkRanges", juce::var())
                           .getArray()) {
        for (const auto& rangeVar : *ranges) {
            if (auto *range = rangeVar.getArray(); range && range->size() >= 2)
                audioData.segmentChunkRanges.emplace_back(
                    static_cast<int>((*range)[0]),
                    static_cast<int>((*range)[1]));
        }
    }
    audioData.segmentDebugChunks.clear();
    if (auto *chunks = json.getProperty("segmentDebugChunks", juce::var())
                           .getArray()) {
        for (const auto& chunkVar : *chunks) {
            if (!chunkVar.isObject())
                continue;
            AudioData::SegmentDebugChunk chunk;
            chunk.chunkIndex = static_cast<int>(chunkVar.getProperty("chunkIndex", 0));
            chunk.startFrame = static_cast<int>(chunkVar.getProperty("startFrame", 0));
            chunk.endFrame = static_cast<int>(chunkVar.getProperty("endFrame", 0));
            chunk.shortRestThreshold =
                static_cast<int>(chunkVar.getProperty("shortRestThreshold", 0));
            if (auto *events = chunkVar.getProperty("events", juce::var())
                                   .getArray()) {
                for (const auto& eventVar : *events) {
                    if (!eventVar.isObject())
                        continue;
                    AudioData::SegmentDebugEvent event;
                    event.startFrame = static_cast<int>(eventVar.getProperty("startFrame", 0));
                    event.endFrame = static_cast<int>(eventVar.getProperty("endFrame", 0));
                    event.attachedStartFrame =
                        static_cast<int>(eventVar.getProperty("attachedStartFrame", 0));
                    event.midiNote =
                        static_cast<float>(eventVar.getProperty("midiNote", 0.0));
                    event.isRest =
                        static_cast<bool>(eventVar.getProperty("isRest", false));
                    event.durationSeconds =
                        static_cast<float>(eventVar.getProperty("durationSeconds", 0.0));
                    event.durationFrames =
                        static_cast<int>(eventVar.getProperty("durationFrames", 0));
                    chunk.events.push_back(event);
                }
            }
            audioData.segmentDebugChunks.push_back(std::move(chunk));
        }
    }

    if (audioData.originalWaveform.getNumSamples() > 0)
        for (auto& note : project.getNotes())
            NoteAmplitude::update(note, audioData);

    // Rebuild curves if needed
    if (!audioData.f0.empty() && (audioData.basePitch.empty() || audioData.deltaPitch.empty())) {
        PitchCurveProcessor::rebuildCurvesFromSource(project, audioData.f0);
    }

    // Ensure every note has originalDeltaPitch populated.
    // The serializer may not have persisted it (older format), or
    // rebuildCurvesFromSource was skipped because basePitch/deltaPitch
    // were already loaded from the file.  Extract from global deltaPitch
    // so that rebuildBaseFromNotes() can resample correctly instead of
    // producing zero delta.
    {
        const int totalFrames = static_cast<int>(audioData.deltaPitch.size());
        for (auto& note : project.getNotes())
        {
            if (note.isRest() || note.hasOriginalDeltaPitch())
                continue;

            const int startFrame = note.getStartFrame();
            const int endFrame = note.getEndFrame();
            const int numFrames = endFrame - startFrame;
            if (numFrames <= 0)
                continue;

            std::vector<float> origDelta(static_cast<size_t>(numFrames));
            for (int i = 0; i < numFrames; ++i)
            {
                const int globalIdx = startFrame + i;
                if (globalIdx >= 0 && globalIdx < totalFrames)
                    origDelta[static_cast<size_t>(i)] = audioData.deltaPitch[static_cast<size_t>(globalIdx)];
            }
            note.setOriginalDeltaPitch(std::move(origDelta));
        }
    }

    project.setModified(false);
    return true;
}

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
    const auto metadataJson =
        juce::JSON::toString(toJson(project, false, false), false);
    const auto& audioData = project.getAudioData();
    const bool includeSourceDerivedData =
        mode == BinaryArchiveMode::selfContained;
    // The mel spectrogram is a pure function of originalWaveform, so v10+
    // archives omit it (~8MB for a 3 minute take) and rebuild it on load.
    const int archiveFlags =
        includeSourceDerivedData
            ? kProjectArchiveHasOriginalWaveform |
                  kProjectArchiveHasRenderedWaveform
            : 0;

    if (!out.writeInt(static_cast<int>(kProjectArchiveMagic)) ||
        !out.writeInt(kProjectArchiveVersion) ||
        !out.writeInt(archiveFlags) ||
        !writeString(out, metadataJson) ||
        (includeSourceDerivedData &&
         !writeAudioBuffer(out, audioData.waveform)) ||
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

juce::var ProjectSerializer::noteToJson(const Note& note,
                                        bool includeAnalysisCache,
                                        bool includePitchData) {
    auto* obj = new juce::DynamicObject();

    obj->setProperty("startFrame", note.getStartFrame());
    obj->setProperty("endFrame", note.getEndFrame());
    obj->setProperty("srcStartFrame", note.getSrcStartFrame());
    obj->setProperty("srcEndFrame", note.getSrcEndFrame());
    obj->setProperty("midiNote", note.getMidiNote());
    obj->setProperty("lastNonMacroMidiNote", note.getLastNonMacroMidiNote());
    obj->setProperty("originalMidiNote", note.getOriginalMidiNote());
    obj->setProperty("pitchOffset", note.getPitchOffset());
    // D-303: additive key, only when the cut separated the render center from
    // the visible one. Absent (the normal case) loads as 0, so no archive
    // version changes.
    if (std::abs(note.getRenderCenterOffset()) > 1.0e-6f)
        obj->setProperty("renderCenterOffset", note.getRenderCenterOffset());
    obj->setProperty("volumeDb", note.getVolumeDb());
    // 0.3.12: additive keys, only when set, so every older project round-trips
    // to the same JSON. FORMAT_VERSION does not change.
    if (note.getFadeInFrames() > 0)
        obj->setProperty("fadeInFrames", note.getFadeInFrames());
    if (note.getFadeOutFrames() > 0)
        obj->setProperty("fadeOutFrames", note.getFadeOutFrames());
    if (std::abs(note.getFadeInCurve()) > 1.0e-6f)
        obj->setProperty("fadeInCurve", note.getFadeInCurve());
    if (std::abs(note.getFadeOutCurve()) > 1.0e-6f)
        obj->setProperty("fadeOutCurve", note.getFadeOutCurve());
    obj->setProperty("muted", note.isMuted());
    obj->setProperty("deleted", note.isDeleted());
    // 0.3.0 V6: additive key. A gap is also deleted+rest, so an older reader
    // hides it exactly as a tombstone; the key only tells the renderer which
    // silence law to use.
    if (note.isGap())
        obj->setProperty("gap", true);
    obj->setProperty("sourceAmplitude", note.getSourceAmplitude());
    obj->setProperty("formantShift", note.getFormantShift());
    obj->setProperty("rest", note.isRest());

    // Per-note engine (M2 fase 1, D-125). Optional: Inherit is omitted, so a
    // project written before this field existed round-trips to the same JSON
    // and no archive version has to change.
    if (note.getEngine() != NoteEngine::Inherit)
        obj->setProperty("noteEngine", noteEngineToString(note.getEngine()));
    if (note.getBlockEngineOverride() != NoteEngine::Inherit)
        obj->setProperty("blockEngineOverride",
                         noteEngineToString(note.getBlockEngineOverride()));

    // Lyric/Phoneme
    if (note.hasLyric())
        obj->setProperty("lyric", note.getLyric());
    if (note.hasPhoneme())
        obj->setProperty("phoneme", note.getPhoneme());
    if (note.hasRenderedEdit())
        obj->setProperty("renderedEdit", true);

    // Pitch tool transformation parameters (non-destructive)
    // D-308: the new model stores three independent layers. `tilt` is the
    // general one; the fines are written only when set. The old tiltLeft/
    // tiltRight pair is still written (as the general tilt) so an older build
    // sees the same overall slope. A reader that finds `tilt` uses the new
    // model; if it does not, it migrates the old pair.
    if (note.getTilt() != 0.0f)
        obj->setProperty("tilt", note.getTilt());
    if (note.getTiltFineLeft() != 0.0f)
        obj->setProperty("tiltFineLeft", note.getTiltFineLeft());
    if (note.getTiltFineRight() != 0.0f)
        obj->setProperty("tiltFineRight", note.getTiltFineRight());
    obj->setProperty("tiltLeft", note.getTilt());
    obj->setProperty("tiltRight", -note.getTilt());
    obj->setProperty("vibrato", note.getVibrato());
    obj->setProperty("pitchDrift", note.getPitchDrift());
    obj->setProperty("smoothLeftFrames", note.getSmoothLeftFrames());
    obj->setProperty("smoothRightFrames", note.getSmoothRightFrames());
    if (note.getTransitionOutMs() != 0)
        obj->setProperty("transitionOutMs", note.getTransitionOutMs());
    // 0.3.0 (V5): only written when the transition was created under the new
    // share; an older project has no key and keeps the legacy 0.50 law.
    if (note.getTransitionMix() > 0.0f)
        obj->setProperty("transitionMix", note.getTransitionMix());

    // Per-note original delta pitch (pristine curve from analysis)
    if (includePitchData && note.hasOriginalDeltaPitch())
        obj->setProperty("originalDeltaPitch", floatArrayToString(note.getOriginalDeltaPitch(), 4));
    if (includePitchData && note.hasBakedDeltaPitch())
        obj->setProperty("bakedDeltaPitch", floatArrayToString(note.getBakedDeltaPitch(), 4));
    // 0.4.0 (V5): manual pencil layer. Additive keys, only when painted, so
    // every older project round-trips unchanged and FORMAT_VERSION stays 5.
    if (includePitchData && note.hasPencilFrames())
    {
        obj->setProperty("pencilPitch",
                         floatArrayToString(note.getPencilPitch(), 4));
        std::vector<bool> mask;
        mask.reserve(note.getPencilMask().size());
        for (auto covered : note.getPencilMask())
            mask.push_back(covered != 0);
        obj->setProperty("pencilMask", boolArrayToString(mask));
    }

    if (includeAnalysisCache) {
        if (note.hasDeltaPitch())
            obj->setProperty("deltaPitch", floatArrayToString(note.getDeltaPitch(), 4));
        if (!note.getF0Values().empty())
            obj->setProperty("f0Values", floatArrayToString(note.getF0Values(), 2));
    }

    // Per-note delta scale/offset
    if (std::abs(note.getDeltaScale() - 1.0f) > 0.0001f)
        obj->setProperty("deltaScale", note.getDeltaScale());
    if (std::abs(note.getDeltaOffset()) > 0.0001f)
        obj->setProperty("deltaOffset", note.getDeltaOffset());

    return juce::var(obj);
}

bool ProjectSerializer::noteFromJson(Note& note, const juce::var& json,
                                     bool hadPitchCorrection) {
    if (!json.isObject())
        return false;

    const int startFrame = json.getProperty("startFrame", 0);
    const int endFrame = json.getProperty("endFrame", 0);
    note.setStartFrame(startFrame);
    note.setEndFrame(endFrame);
    // Backward compat: if srcStartFrame/srcEndFrame not in file, default to startFrame/endFrame
    note.setSrcStartFrame(static_cast<int>(json.getProperty("srcStartFrame", startFrame)));
    note.setSrcEndFrame(static_cast<int>(json.getProperty("srcEndFrame", endFrame)));
    const float midiNote =
        static_cast<float>(json.getProperty("midiNote", 60.0));
    const float originalMidiNote = static_cast<float>(
        json.getProperty("originalMidiNote", midiNote));
    note.setOriginalMidiNote(originalMidiNote);
    // Projects written before lastNonMacroMidiNote existed used the analyzed
    // pitch as the macro source after any correction had been applied.
    const float legacySourceMidi = hadPitchCorrection ? originalMidiNote : midiNote;
    NotePitch::restore(note, midiNote,
                       static_cast<float>(json.getProperty("lastNonMacroMidiNote",
                                                           legacySourceMidi)));
    note.setPitchOffset(static_cast<float>(json.getProperty("pitchOffset", 0.0)));
    // D-303: optional; absent in every project written before the field, and
    // in every note that was never cut.
    note.setRenderCenterOffset(
        static_cast<float>(json.getProperty("renderCenterOffset", 0.0)));
    note.setVolumeDb(static_cast<float>(json.getProperty("volumeDb", 0.0)));
    // 0.3.12: optional fade keys; absent in every project written before.
    note.setFadeInFrames(static_cast<int>(json.getProperty("fadeInFrames", 0)));
    note.setFadeOutFrames(static_cast<int>(json.getProperty("fadeOutFrames", 0)));
    note.setFadeInCurve(static_cast<float>(json.getProperty("fadeInCurve", 0.0)));
    note.setFadeOutCurve(static_cast<float>(json.getProperty("fadeOutCurve", 0.0)));
    note.setMuted(static_cast<bool>(json.getProperty("muted", false)));
    note.setSourceAmplitude(static_cast<float>(json.getProperty("sourceAmplitude", 0.0)));
    note.setFormantShift(static_cast<float>(json.getProperty("formantShift", 0.0)));
    note.setRest(json.getProperty("rest", false));
    // D-299: additive key (like "muted" in D-245). A deleted note is also a
    // rest, so an older reader hides it instead of resurrecting it as a pitch
    // note if it ignores the key.
    note.setDeleted(json.getProperty("deleted", false));
    note.setGap(static_cast<bool>(json.getProperty("gap", false)));
    if (note.isGap()) {
        // The middle of a Separation with space is always a tombstone.
        note.setDeleted(true);
    }
    if (note.isDeleted())
        note.setRest(true);

    // Per-note engine (M2 fase 1, D-125). Absent in every project written
    // before the field existed: that loads as Inherit, exactly the previous
    // behaviour. Unknown text also falls back to Inherit.
    const juce::var engineVar = json.getProperty("noteEngine", juce::var());
    note.setEngine(engineVar.isVoid()
                       ? NoteEngine::Inherit
                       : stringToNoteEngine(engineVar.toString()));
    const juce::var overrideVar =
        json.getProperty("blockEngineOverride", juce::var());
    note.setBlockEngineOverride(
        overrideVar.isVoid() ? NoteEngine::Inherit
                             : stringToNoteEngine(overrideVar.toString()));

    // Lyric/Phoneme
    auto lyric = json.getProperty("lyric", juce::var());
    if (!lyric.isVoid())
        note.setLyric(lyric.toString());

    auto phoneme = json.getProperty("phoneme", juce::var());
    if (!phoneme.isVoid())
        note.setPhoneme(phoneme.toString());

    // Pitch tool transformation parameters (with defaults for backwards compatibility)
    // D-308: if `tilt` exists this is the new three-layer model. Otherwise
    // migrate the old pair: tilt = (tiltLeft - tiltRight) / 2, fines = 0. That
    // reproduces the old composite curve exactly (same base, same delta).
    auto tiltVar = json.getProperty("tilt", juce::var());
    if (!tiltVar.isVoid())
    {
        note.setTilt(static_cast<float>(tiltVar));
        note.setTiltFineLeft(
            static_cast<float>(json.getProperty("tiltFineLeft", 0.0)));
        note.setTiltFineRight(
            static_cast<float>(json.getProperty("tiltFineRight", 0.0)));
    }
    else
    {
        const float oldLeft =
            static_cast<float>(json.getProperty("tiltLeft", 0.0));
        const float oldRight =
            static_cast<float>(json.getProperty("tiltRight", 0.0));
        note.setTilt((oldLeft - oldRight) * 0.5f);
        note.setTiltFineLeft(0.0f);
        note.setTiltFineRight(0.0f);
    }
    note.setVibrato(static_cast<float>(json.getProperty("vibrato", 1.0)));
    note.setPitchDrift(static_cast<float>(json.getProperty("pitchDrift", 1.0)));
    note.setSmoothLeftFrames(json.getProperty("smoothLeftFrames", 0));
    note.setSmoothRightFrames(json.getProperty("smoothRightFrames", 0));
    // D-225: the transition lives on the note that owns the union with the
    // NEXT note. v5 stored it as `slideMs` on the arriving (right) note; that
    // legacy key is migrated in fromJson once the whole note list is loaded,
    // so it is deliberately not read here.
    note.setTransitionOutMs(
        static_cast<int>(json.getProperty("transitionOutMs", 0)));
    note.setTransitionMix(
        static_cast<float>(json.getProperty("transitionMix", 0.0)));
    // D-223: blendPct is no longer a user parameter; old projects may still
    // carry it and it is deliberately dropped.

    // Per-note original delta pitch (pristine curve from analysis)
    auto origDeltaStr = json.getProperty("originalDeltaPitch", juce::var());
    if (!origDeltaStr.isVoid() && origDeltaStr.toString().isNotEmpty())
        note.setOriginalDeltaPitch(stringToFloatArray(origDeltaStr.toString()));

    auto bakedDeltaStr = json.getProperty("bakedDeltaPitch", juce::var());
    if (!bakedDeltaStr.isVoid() && bakedDeltaStr.toString().isNotEmpty())
        note.setBakedDeltaPitch(stringToFloatArray(bakedDeltaStr.toString()));

    // 0.4.0 (V5): manual pencil layer. Absent in every older project -> empty.
    auto pencilPitchStr = json.getProperty("pencilPitch", juce::var());
    auto pencilMaskStr = json.getProperty("pencilMask", juce::var());
    if (!pencilPitchStr.isVoid() && pencilPitchStr.toString().isNotEmpty() &&
        !pencilMaskStr.isVoid())
    {
        auto pitch = stringToFloatArray(pencilPitchStr.toString());
        auto maskBools = stringToBoolArray(pencilMaskStr.toString());
        if (!pitch.empty() && pitch.size() == maskBools.size())
        {
            std::vector<std::uint8_t> mask;
            mask.reserve(maskBools.size());
            for (bool covered : maskBools)
                mask.push_back(covered ? 1 : 0);
            note.setPencil(std::move(pitch), std::move(mask));
        }
    }

    auto deltaStr = json.getProperty("deltaPitch", juce::var());
    if (!deltaStr.isVoid() && deltaStr.toString().isNotEmpty())
        note.setDeltaPitch(stringToFloatArray(deltaStr.toString()));
    auto f0ValuesStr = json.getProperty("f0Values", juce::var());
    if (!f0ValuesStr.isVoid() && f0ValuesStr.toString().isNotEmpty())
        note.setF0Values(stringToFloatArray(f0ValuesStr.toString()));
    const auto legacySynthWaveform =
        json.getProperty("synthWaveform", juce::var());
    const bool hasRenderedEdit =
        static_cast<bool>(json.getProperty("renderedEdit", false)) ||
        (!legacySynthWaveform.isVoid() &&
         legacySynthWaveform.toString().isNotEmpty());
    note.setRenderedEdit(hasRenderedEdit);
    if (hasRenderedEdit)
        note.setSynthDirty(false);
    // Per-note delta scale/offset
    note.setDeltaScale(static_cast<float>(json.getProperty("deltaScale", 1.0)));
    note.setDeltaOffset(static_cast<float>(json.getProperty("deltaOffset", 0.0)));

    return true;
}

juce::var ProjectSerializer::pitchDataToJson(const AudioData& audioData) {
    auto* obj = new juce::DynamicObject();

    // Store as compact strings for efficiency
    obj->setProperty("f0", floatArrayToString(audioData.f0, 2));
    obj->setProperty("rawF0", floatArrayToString(audioData.rawF0, 2));
    obj->setProperty("cleanedF0", floatArrayToString(audioData.cleanedF0, 2));
    obj->setProperty("denseF0", floatArrayToString(audioData.denseF0, 2));
    obj->setProperty("baseF0", floatArrayToString(audioData.baseF0, 2));
    obj->setProperty("basePitch", floatArrayToString(audioData.basePitch, 4));
    obj->setProperty("deltaPitch", floatArrayToString(audioData.deltaPitch, 4));
    obj->setProperty("voicedMask", boolArrayToString(audioData.voicedMask));
    obj->setProperty("vadMask", boolArrayToString(audioData.vadMask));

    return juce::var(obj);
}

bool ProjectSerializer::pitchDataFromJson(AudioData& audioData, const juce::var& json) {
    if (!json.isObject())
        return false;

    audioData.f0 = stringToFloatArray(json.getProperty("f0", "").toString());
    audioData.rawF0 =
        stringToFloatArray(json.getProperty("rawF0", "").toString());
    audioData.cleanedF0 =
        stringToFloatArray(json.getProperty("cleanedF0", "").toString());
    audioData.denseF0 =
        stringToFloatArray(json.getProperty("denseF0", "").toString());
    audioData.baseF0 = stringToFloatArray(json.getProperty("baseF0", "").toString());
    if (audioData.baseF0.empty())
        audioData.baseF0 = audioData.f0; // Backward compatibility
    audioData.basePitch = stringToFloatArray(json.getProperty("basePitch", "").toString());
    audioData.deltaPitch = stringToFloatArray(json.getProperty("deltaPitch", "").toString());
    audioData.voicedMask = stringToBoolArray(json.getProperty("voicedMask", "").toString());
    audioData.vadMask = stringToBoolArray(json.getProperty("vadMask", "").toString());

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

    return true;
}

juce::var ProjectSerializer::audioBufferToJson(const juce::AudioBuffer<float>& buffer) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("channels", buffer.getNumChannels());
    obj->setProperty("samples", buffer.getNumSamples());

    juce::Array<juce::var> channelData;
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
        std::vector<float> samples(static_cast<size_t>(buffer.getNumSamples()));
        if (!samples.empty())
            std::copy(buffer.getReadPointer(ch),
                      buffer.getReadPointer(ch) + buffer.getNumSamples(),
                      samples.begin());
        channelData.add(floatArrayToString(samples, 6));
    }
    obj->setProperty("data", channelData);
    return juce::var(obj);
}

bool ProjectSerializer::audioBufferFromJson(juce::AudioBuffer<float>& buffer, const juce::var& json) {
    if (!json.isObject())
        return false;

    auto* data = json.getProperty("data", juce::var()).getArray();
    if (!data)
        return false;

    const int channels = std::max(0, static_cast<int>(
        json.getProperty("channels", data->size())));
    const int samples = std::max(0, static_cast<int>(
        json.getProperty("samples", 0)));
    if (channels <= 0 || samples <= 0) {
        buffer.setSize(0, 0);
        return true;
    }

    buffer.setSize(channels, samples, false, false, true);
    buffer.clear();
    for (int ch = 0; ch < std::min(channels, data->size()); ++ch) {
        auto values = stringToFloatArray((*data)[ch].toString());
        const int count = std::min(samples, static_cast<int>(values.size()));
        if (count > 0)
            std::copy(values.begin(), values.begin() + count,
                      buffer.getWritePointer(ch));
    }
    return true;
}

juce::var ProjectSerializer::melSpectrogramToJson(const std::vector<std::vector<float>>& mel) {
    auto* obj = new juce::DynamicObject();
    obj->setProperty("frames", static_cast<int>(mel.size()));
    obj->setProperty("bins", mel.empty() ? 0 : static_cast<int>(mel.front().size()));

    std::vector<float> flat;
    size_t total = 0;
    for (const auto& frame : mel)
        total += frame.size();
    flat.reserve(total);
    for (const auto& frame : mel)
        flat.insert(flat.end(), frame.begin(), frame.end());
    obj->setProperty("data", floatArrayToString(flat, 6));
    return juce::var(obj);
}

bool ProjectSerializer::melSpectrogramFromJson(std::vector<std::vector<float>>& mel, const juce::var& json) {
    if (!json.isObject())
        return false;

    const int frames = std::max(0, static_cast<int>(json.getProperty("frames", 0)));
    const int bins = std::max(0, static_cast<int>(json.getProperty("bins", 0)));
    if (frames <= 0 || bins <= 0) {
        mel.clear();
        return true;
    }

    auto flat = stringToFloatArray(json.getProperty("data", "").toString());
    mel.assign(static_cast<size_t>(frames), std::vector<float>(static_cast<size_t>(bins), 0.0f));
    const size_t count = std::min(flat.size(), static_cast<size_t>(frames) * static_cast<size_t>(bins));
    for (size_t i = 0; i < count; ++i)
        mel[i / static_cast<size_t>(bins)][i % static_cast<size_t>(bins)] = flat[i];
    return true;
}

juce::String ProjectSerializer::floatArrayToString(const std::vector<float>& arr, int precision) {
    if (arr.empty())
        return {};

    juce::StringArray parts;
    parts.ensureStorageAllocated(static_cast<int>(arr.size()));

    for (float v : arr) {
        parts.add(juce::String(v, precision));
    }

    return parts.joinIntoString(" ");
}

std::vector<float> ProjectSerializer::stringToFloatArray(const juce::String& str) {
    if (str.isEmpty())
        return {};

    juce::StringArray parts;
    parts.addTokens(str, " ", "");

    std::vector<float> result;
    result.reserve(static_cast<size_t>(parts.size()));

    for (const auto& p : parts) {
        if (p.isNotEmpty())
            result.push_back(p.getFloatValue());
    }

    return result;
}

juce::String ProjectSerializer::boolArrayToString(const std::vector<bool>& arr) {
    if (arr.empty())
        return {};

    juce::String result;
    result.preallocateBytes(arr.size());

    for (bool b : arr) {
        result << (b ? '1' : '0');
    }

    return result;
}

std::vector<bool> ProjectSerializer::stringToBoolArray(const juce::String& str) {
    if (str.isEmpty())
        return {};

    std::vector<bool> result;
    result.reserve(static_cast<size_t>(str.length()));

    for (int i = 0; i < str.length(); ++i) {
        result.push_back(str[i] == '1');
    }

    return result;
}
