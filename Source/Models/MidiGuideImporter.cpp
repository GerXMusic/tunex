// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "MidiGuideImporter.h"

#include "../Utils/Core/Constants.h"
#include "../Utils/Core/SHA256Utils.h"

#include <map>

MidiGuideImporter::Result
MidiGuideImporter::importMidiFile(const juce::File &file)
{
    Result result;
    if (!file.existsAsFile())
    {
        result.error = "the file does not exist";
        return result;
    }

    juce::FileInputStream stream(file);
    if (!stream.openedOk())
    {
        result.error = "cannot open the file";
        return result;
    }

    juce::MidiFile midi;
    if (!midi.readFrom(stream))
    {
        result.error = "not a readable MIDI file";
        return result;
    }

    // Content hash: the same exported file keeps the same identity.
    const juce::String sourceId = "file:" + SHA256Utils::fileSHA256(file);
    return fromMidiFile(midi, file.getFileNameWithoutExtension(), sourceId);
}

MidiGuideImporter::Result
MidiGuideImporter::fromMidiFile(const juce::MidiFile &midi,
                                const juce::String &label,
                                const juce::String &sourceId)
{
    Result result;

    const short timeFormat = midi.getTimeFormat();
    if (timeFormat <= 0)
    {
        result.error =
            "SMPTE-timestamped MIDI needs a tempo map; export it as PPQ";
        return result;
    }

    const double ticksPerQuarter = static_cast<double>(timeFormat);
    const auto importedAt =
        juce::Time::getCurrentTime().toISO8601(true).toStdString();

    // 0.6.5 (D-531): one guide per track AND MIDI channel with notes. A
    // format-0 export often carries every voice on one track in different
    // channels; splitting only by track showed just the first/Lead part. The
    // conductor (no notes) still creates no row. A single channel keeps the
    // 0.6.4 id and label; multi-channel/multi-track ids are stable so
    // re-importing replaces the guides instead of duplicating them.
    struct BuiltTrack
    {
        int ordinal = 0;
        juce::String trackName;
        std::map<int, std::vector<GuideNote>> byChannel;
        int noteCount = 0;
    };

    std::vector<BuiltTrack> tracksWithNotes;
    for (int trackIndex = 0; trackIndex < midi.getNumTracks(); ++trackIndex)
    {
        const auto *track = midi.getTrack(trackIndex);
        if (track == nullptr)
            continue;

        BuiltTrack builtTrack;
        for (int eventIndex = 0; eventIndex < track->getNumEvents();
             ++eventIndex)
        {
            const auto *event = track->getEventPointer(eventIndex);
            if (event == nullptr)
                continue;

            const auto &message = event->message;
            if (message.isTrackNameEvent() && builtTrack.trackName.isEmpty())
            {
                builtTrack.trackName =
                    message.getTextFromTextMetaEvent().trim();
                continue;
            }
            // Note-on with velocity 0 is a note-off in disguise; skip it (the
            // matching note-off closes the note below).
            if (!message.isNoteOn(true))
                continue;

            GuideNote note;
            note.startQuarter = event->message.getTimeStamp() / ticksPerQuarter;
            note.pitch = static_cast<float>(message.getNoteNumber());
            note.velocity = static_cast<float>(message.getVelocity()) / 127.0f;

            // Find the matching note-off in the same track. MidiMessage pairs
            // are not guaranteed to be adjacent, so scan forward.
            for (int offIndex = eventIndex + 1;
                 offIndex < track->getNumEvents(); ++offIndex)
            {
                const auto *off = track->getEventPointer(offIndex);
                if (off == nullptr)
                    continue;
                if (off->message.isNoteOff(false) &&
                    off->message.getNoteNumber() == message.getNoteNumber() &&
                    off->message.getChannel() == message.getChannel())
                {
                    note.endQuarter =
                        off->message.getTimeStamp() / ticksPerQuarter;
                    break;
                }
            }

            // Unclosed notes (a truncated export) get one beat, never a
            // negative length.
            if (note.endQuarter <= note.startQuarter)
                note.endQuarter = note.startQuarter + 1.0;

            if (note.startQuarter < 0.0 || note.pitch < MIN_MIDI_NOTE ||
                note.pitch > MAX_MIDI_NOTE)
            {
                ++result.droppedNotes;
                continue;
            }

            if (static_cast<int>(builtTrack.noteCount) >= kMaxNotes)
            {
                result.droppedNotes += 1;
                continue;
            }
            const int channel = juce::jlimit(1, 16, message.getChannel());
            builtTrack.byChannel[channel].push_back(note);
            ++builtTrack.noteCount;
        }

        if (builtTrack.noteCount <= 0 || builtTrack.byChannel.empty())
            continue;
        builtTrack.ordinal = static_cast<int>(tracksWithNotes.size()) + 1;
        tracksWithNotes.push_back(std::move(builtTrack));
    }

    if (tracksWithNotes.empty())
    {
        result.error = "the MIDI file has no notes";
        return result;
    }

    int totalSources = 0;
    for (const auto &track : tracksWithNotes)
        totalSources += static_cast<int>(track.byChannel.size());
    const int trackCount = static_cast<int>(tracksWithNotes.size());

    std::vector<GuideSource> built;
    built.reserve(static_cast<size_t>(totalSources));
    for (const auto &track : tracksWithNotes)
    {
        const int channelCount = static_cast<int>(track.byChannel.size());
        const juce::String baseName =
            track.trackName.isNotEmpty()
                ? track.trackName
                : (trackCount > 1
                       ? label + " - " + juce::String(track.ordinal)
                       : label);

        for (const auto &[channel, notes] : track.byChannel)
        {
            if (notes.empty())
                continue;

            GuideSource source;
            source.id = sourceId.toStdString();
            source.label = label.toStdString();
            source.kind = "file";
            source.importedAt = importedAt;
            source.notes = notes;
            source.normalise();

            const juce::String effectiveName =
                channelCount > 1
                    ? baseName + " - Canal " + juce::String(channel)
                    : baseName;
            source.trackName = effectiveName.toStdString();

            if (totalSources > 1)
            {
                juce::String id = sourceId + "#track:" +
                                  juce::String(track.ordinal);
                if (channelCount > 1)
                    id += "#channel:" + juce::String(channel);
                source.id = id.toStdString();
                source.label = effectiveName.toStdString();
            }
            else
            {
                // Preserve the original single-source id and file label.
                source.label = label.toStdString();
            }
            built.push_back(std::move(source));
        }
    }

    if (built.empty())
    {
        result.error = "the MIDI file has no notes";
        return result;
    }

    result.ok = true;
    result.source = built.front();
    result.sources = std::move(built);
    return result;
}

bool MidiGuideImporter::fromJson(const juce::var &json, GuideSource &destination,
                                 juce::String &error)
{
    error.clear();
    const auto *object = json.getDynamicObject();
    if (object == nullptr)
    {
        error = "the guide is not a JSON object";
        return false;
    }

    const int schema = static_cast<int>(object->getProperty("schema"));
    if (schema != kSchemaVersion)
    {
        error = "unsupported guide schema " + juce::String(schema);
        return false;
    }

    GuideSource source;
    source.id = object->getProperty("source_id").toString().toStdString();
    source.label = object->getProperty("label").toString().toStdString();
    source.kind = object->getProperty("kind").toString().toStdString();
    source.importedAt =
        object->getProperty("created_utc").toString().toStdString();
    // V2/D-401: additive. Old live JSON has no track_name; the role then comes
    // from the label. The origin name is never the owner of the sidecar.
    source.trackName =
        object->getProperty("track_name").toString().toStdString();
    // V8/D-409: which project the guide was measured in. V8/D-410: its track's
    // place in the DAW. Both additive: pre-V8 JSON leaves them empty/0.
    source.projectId =
        object->getProperty("project_id").toString().toStdString();
    source.projectName =
        object->getProperty("project_name").toString().toStdString();
    source.trackOrdinal =
        static_cast<int>(object->getProperty("track_ordinal"));
    if (source.kind.empty())
        source.kind = "file";
    if (source.id.empty())
        source.id = "live:" + source.label;

    const auto *notes = object->getProperty("notes").getArray();
    if (notes == nullptr)
    {
        error = "the guide has no notes array";
        return false;
    }
    if (notes->size() > kMaxNotes)
    {
        error = "the guide has more than " + juce::String(kMaxNotes) +
                " notes";
        return false;
    }

    int dropped = 0;
    for (const auto &entry : *notes)
    {
        const auto *values = entry.getArray();
        if (values == nullptr || values->size() < 3)
        {
            ++dropped;
            continue;
        }

        GuideNote note;
        note.startQuarter = static_cast<double>(values->getUnchecked(0));
        note.endQuarter = static_cast<double>(values->getUnchecked(1));
        note.pitch = static_cast<float>(static_cast<double>(
            values->getUnchecked(2)));
        note.velocity = values->size() > 3
                            ? static_cast<float>(static_cast<double>(
                                  values->getUnchecked(3)))
                            : 0.0f;

        const bool finite = std::isfinite(note.startQuarter) &&
                            std::isfinite(note.endQuarter) &&
                            std::isfinite(note.pitch);
        if (!finite || note.endQuarter <= note.startQuarter ||
            note.pitch < MIN_MIDI_NOTE || note.pitch > MAX_MIDI_NOTE)
        {
            ++dropped;
            continue;
        }
        note.velocity = juce::jlimit(0.0f, 1.0f, note.velocity);
        source.notes.push_back(note);
    }

    if (source.notes.empty())
    {
        error = "the guide has no valid notes";
        return false;
    }

    source.normalise();
    destination = std::move(source);
    return true;
}

bool MidiGuideImporter::importJsonFile(const juce::File &file,
                                       GuideSource &destination,
                                       juce::String &error)
{
    error.clear();
    if (!file.existsAsFile())
    {
        error = "the guide file does not exist";
        return false;
    }
    if (file.getSize() > kMaxJsonBytes)
    {
        error = "the guide file is larger than 8 MB";
        return false;
    }

    juce::var json;
    const auto parseResult = juce::JSON::parse(file.loadFileAsString(), json);
    if (parseResult.failed())
    {
        error = "invalid JSON: " + parseResult.getErrorMessage();
        return false;
    }
    return fromJson(json, destination, error);
}

std::vector<GuideSource>
MidiGuideImporter::readLiveGuides(const juce::File &liveDirectory,
                                  int *rejectedFiles)
{
    std::vector<GuideSource> guides;
    if (rejectedFiles != nullptr)
        *rejectedFiles = 0;

    if (!liveDirectory.isDirectory())
        return guides;

    for (const auto &entry :
         juce::RangedDirectoryIterator(liveDirectory, false, "guide_*.json"))
    {
        const auto file = entry.getFile();
        if (!file.existsAsFile())
            continue;

        GuideSource source;
        juce::String error;
        if (importJsonFile(file, source, error))
            guides.push_back(std::move(source));
        else if (rejectedFiles != nullptr)
            ++*rejectedFiles;
    }
    return guides;
}
