// TuneX - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#include "ReaperMidiGuideLink.h"
#include "../Models/MidiGuideProjectImport.h"

#if JUCE_WINDOWS
#include <guiddef.h>
#include <pluginterfaces/vst/ivsthostapplication.h>
#include <limits>

namespace cockos
{
using namespace Steinberg;
#include "../../third_party/JUCE/examples/Plugins/extern/reaper_vst3_interfaces.h"
} // namespace cockos

namespace reaperMidiGuide
{
namespace
{
constexpr auto section = "TuneXMidiGuide.v1";
}

Client::~Client()
{
    setIHostApplication(nullptr);
}

void Client::setIHostApplication(Steinberg::FUnknown* context)
{
    void* next = nullptr;
    if (context != nullptr)
        context->queryInterface(INLINE_UID_OF(cockos::IReaperHostApplication), &next);
    if (application != nullptr)
        application->release();
    application = static_cast<cockos::IReaperHostApplication*>(next);
}

template <typename Function>
Function Client::api(const char* name) const
{
    auto* host = static_cast<cockos::IReaperHostApplication*>(application);
    return host != nullptr ? reinterpret_cast<Function>(host->getReaperApi(name)) : nullptr;
}

Client::Owner Client::owner() const
{
    auto* host = static_cast<cockos::IReaperHostApplication*>(application);
    const auto enumerate = api<ReaProject* (*)(int, char*, int)>("EnumProjects");
    const auto validate = api<bool (*)(ReaProject*, void*, const char*)>("ValidatePtr2");
    if (host == nullptr || enumerate == nullptr || validate == nullptr)
        return {};

    auto* project = static_cast<ReaProject*>(host->getReaperParent(3));
    if (project == nullptr)
        return {};
    bool open = false;
    for (int index = 0; auto* candidate = enumerate(index, nullptr, 0); ++index)
        if (candidate == project)
        {
            open = true;
            break;
        }
    if (!open)
        return {};

    auto* track = static_cast<MediaTrack*>(host->getReaperParent(1));
    if (auto* take = static_cast<MediaItem_Take*>(host->getReaperParent(2)))
    {
        const auto takeInfo = api<void* (*)(MediaItem_Take*, const char*, void*)>("GetSetMediaItemTakeInfo");
        if (takeInfo == nullptr || !validate(project, take, "MediaItem_Take*"))
            return {};
        auto* takeTrack = static_cast<MediaTrack*>(takeInfo(take, "P_TRACK", nullptr));
        if (track != nullptr && track != takeTrack)
            return {};
        track = takeTrack;
    }
    const auto guid = validatedGuid(project, track);
    return guid.isNotEmpty() ? Owner{project, guid, track} : Owner{};
}

juce::String Client::validatedGuid(ReaProject* project, MediaTrack* track) const
{
    const auto trackInfo = api<void* (*)(MediaTrack*, const char*, void*)>("GetSetMediaTrackInfo");
    const auto validate = api<bool (*)(ReaProject*, void*, const char*)>("ValidatePtr2");
    const auto guid = api<const GUID* (*)(MediaTrack*)>("GetTrackGUID");
    const auto format = api<void (*)(const GUID*, char*)>("guidToString");
    if (track == nullptr || validate == nullptr || trackInfo == nullptr ||
        guid == nullptr || format == nullptr || !validate(project, track, "MediaTrack*") ||
        trackInfo(track, "P_PROJECT", nullptr) != project)
        return {};
    const auto* value = guid(track);
    if (value == nullptr)
        return {};
    char str[64] {};
    format(value, str);
    return juce::String(str).toUpperCase();
}

juce::StringArray Client::uniqueTrackGuids(ReaProject* project) const
{
    const auto count = api<int (*)(ReaProject*)>("CountTracks");
    const auto track = api<MediaTrack* (*)(ReaProject*, int)>("GetTrack");
    juce::StringArray tracks, ambiguous;
    if (project == nullptr || count == nullptr || track == nullptr)
        return tracks;
    const int numTracks = count(project);
    for (int index = 0; index < numTracks; ++index)
    {
        const auto id = validatedGuid(project, track(project, index));
        if (id.isEmpty() || ambiguous.contains(id))
            continue;
        if (tracks.contains(id))
        {
            tracks.removeString(id);
            ambiguous.add(id);
        }
        else
            tracks.add(id);
    }
    return tracks;
}

void Client::markProjectDirty(ReaProject* project) const
{
    const auto mark = api<void (*)(ReaProject*)>("MarkProjectDirty");
    if (project != nullptr && mark != nullptr)
        mark(project);
}

int Client::playState(ReaProject* project) const
{
    const auto read = api<int (*)(ReaProject*)>("GetPlayStateEx");
    return read != nullptr && project != nullptr ? read(project) : -1;
}

int Client::projectRevision(ReaProject* project) const
{
    const auto read = api<int (*)(ReaProject*)>("GetProjectStateChangeCount");
    return read != nullptr && project != nullptr ? read(project) : -1;
}

double Client::quarterAt(ReaProject* project, double seconds) const
{
    const auto read = api<double (*)(ReaProject*, double)>("TimeMap2_timeToQN");
    return read != nullptr && project != nullptr
        ? read(project, seconds) : std::numeric_limits<double>::quiet_NaN();
}

bool Client::readTakeNotes(MediaItem_Take* take, std::vector<ProjectNote>& notes,
                           int& mutedNotes) const
{
    const auto count = api<int (*)(MediaItem_Take*, int*, int*, int*)>("MIDI_CountEvts");
    const auto getNote = api<bool (*)(MediaItem_Take*, int, bool*, bool*, double*, double*,
                                      int*, int*, int*)>("MIDI_GetNote");
    const auto quarter = api<double (*)(MediaItem_Take*, double)>("MIDI_GetProjQNFromPPQPos");
    if (take == nullptr || count == nullptr || getNote == nullptr || quarter == nullptr)
        return false;
    int noteCount = 0, ccCount = 0, textCount = 0;
    if (count(take, &noteCount, &ccCount, &textCount) == 0 || noteCount < 0)
        return false;
    std::vector<midiGuideProjectImport::RawNote> raw;
    raw.reserve(static_cast<std::size_t>(noteCount));
    for (int index = 0; index < noteCount; ++index)
    {
        bool selected = false, muted = false;
        double start = 0.0, finish = 0.0;
        int channel = 0, pitch = 0, velocity = 0;
        if (!getNote(take, index, &selected, &muted, &start, &finish,
                     &channel, &pitch, &velocity))
            return false;
        raw.push_back({start, finish, pitch, velocity, muted});
    }
    const auto read = midiGuideProjectImport::fromTake(
        raw, [take, &quarter](double ppq) { return quarter(take, ppq); });
    if (!read.ok)
        return false;
    mutedNotes += read.mutedNotes;
    notes.reserve(notes.size() + read.notes.size());
    for (const auto& note : read.notes)
        notes.push_back({note.startQuarter, note.endQuarter, note.pitch, note.velocity});
    return true;
}

Client::ProjectNotes Client::readTrackNotes(const Owner& source) const
{
    ProjectNotes result;
    const auto count = api<int (*)(MediaTrack*)>("CountTrackMediaItems");
    const auto itemAt = api<void* (*)(MediaTrack*, int)>("GetTrackMediaItem");
    const auto activeTake = api<MediaItem_Take* (*)(void*)>("GetActiveTake");
    const auto isMidi = api<bool (*)(MediaItem_Take*)>("TakeIsMIDI");
    const auto itemValue = api<double (*)(void*, const char*)>("GetMediaItemInfo_Value");
    const auto takeValue = api<double (*)(MediaItem_Take*, const char*)>("GetMediaItemTakeInfo_Value");
    if (source.track == nullptr || count == nullptr || itemAt == nullptr ||
        activeTake == nullptr || isMidi == nullptr || itemValue == nullptr ||
        takeValue == nullptr)
    {
        result.error = "API de items MIDI no disponible";
        return result;
    }

    std::vector<ProjectNote> collected;
    for (int index = 0, total = count(source.track); index < total; ++index)
    {
        auto* item = itemAt(source.track, index);
        if (item == nullptr)
            continue;
        auto* take = activeTake(item);
        if (take == nullptr || !isMidi(take))
            continue;
        if (itemValue(item, "B_MUTE") != 0.0 || takeValue(take, "B_MUTE") != 0.0)
        {
            ++result.mutedItems;
            continue;
        }
        ++result.midiItems;
        if (!readTakeNotes(take, collected, result.mutedNotes))
        {
            result.error = "No se pudo validar toda la toma MIDI";
            return result;
        }
    }

    std::vector<midiGuideProjectImport::Note> notes;
    notes.reserve(collected.size());
    for (const auto& note : collected)
        notes.push_back({note.startQuarter, note.endQuarter, note.pitch,
                         static_cast<float>(note.velocity)});
    for (const auto& note : midiGuideProjectImport::normalise(std::move(notes)))
        result.notes.push_back({note.startQuarter, note.endQuarter, note.pitch, note.velocity});
    result.valid = true;
    return result;
}

Client::CaptureRange Client::captureRange(const Owner& source) const
{
    const auto trackValue = api<double (*)(MediaTrack*, const char*)>("GetMediaTrackInfo_Value");
    const auto numSends = api<int (*)(MediaTrack*, int)>("GetTrackNumSends");
    const auto sendValue = api<double (*)(MediaTrack*, int, int, const char*)>("GetTrackSendInfo_Value");
    const auto count = api<int (*)(MediaTrack*)>("CountTrackMediaItems");
    const auto itemAt = api<void* (*)(MediaTrack*, int)>("GetTrackMediaItem");
    const auto activeTake = api<MediaItem_Take* (*)(void*)>("GetActiveTake");
    const auto isMidi = api<bool (*)(MediaItem_Take*)>("TakeIsMIDI");
    const auto itemValue = api<double (*)(void*, const char*)>("GetMediaItemInfo_Value");
    const auto takeValue = api<double (*)(MediaItem_Take*, const char*)>("GetMediaItemTakeInfo_Value");
    const auto midiHash = api<bool (*)(MediaItem_Take*, bool, char*, int)>("MIDI_GetHash");
    const auto tempoCount = api<int (*)(ReaProject*)>("CountTempoTimeSigMarkers");
    const auto tempoPoint = api<bool (*)(ReaProject*, int, double*, int*, double*, double*, int*, int*, bool*)>(
        "GetTempoTimeSigMarker");
    const auto baseTempo = api<void (*)(ReaProject*, double, int*, int*, double*)>("TimeMap_GetTimeSigAtTime");
    const auto qnToTime = api<double (*)(ReaProject*, double)>("TimeMap2_QNToTime");
    if (source.track == nullptr || trackValue == nullptr || numSends == nullptr ||
        sendValue == nullptr || count == nullptr || itemAt == nullptr ||
        activeTake == nullptr || isMidi == nullptr || itemValue == nullptr || takeValue == nullptr ||
        midiHash == nullptr || tempoCount == nullptr || tempoPoint == nullptr || baseTempo == nullptr)
        return {};

    // VST3 receives the already merged stream. Reject tracks that could inject
    // external MIDI rather than attributing received notes to this track's items.
    if (trackValue(source.track, "I_RECARM") != 0.0)
        return {};
    for (int i = 0; i < numSends(source.track, -1); ++i)
        if ((static_cast<int>(sendValue(source.track, -1, i, "I_MIDIFLAGS")) & 31) != 31 &&
            sendValue(source.track, -1, i, "B_MUTE") == 0.0)
            return {};

    CaptureRange range;
    const auto append = [&range](double value)
    {
        range.signature << juce::String(value, 17) << ';';
    };
    int num = 0, den = 0;
    double bpm = 0.0;
    baseTempo(source.project, 0.0, &num, &den, &bpm);
    append(bpm);
    append(num);
    append(den);
    append(quarterAt(source.project, 0.0));
    for (int i = 0, n = tempoCount(source.project); i < n; ++i)
    {
        double time = 0.0, beat = 0.0;
        int measure = 0;
        bool ramp = false;
        if (!tempoPoint(source.project, i, &time, &measure, &beat, &bpm, &num, &den, &ramp))
            return {};
        append(time);
        append(bpm);
        append(num);
        append(den);
        append(ramp ? 1 : 0);
    }
    range.signature << '|';
    bool found = false;
    bool notesInferable = true, haveNote = false;
    double noteBeginQuarter = 0.0, noteEndQuarter = 0.0;
    for (int i = 0, n = count(source.track); i < n; ++i)
    {
        auto* item = itemAt(source.track, i);
        if (item == nullptr || itemValue(item, "B_MUTE") != 0.0)
            continue;
        auto* take = activeTake(item);
        if (take == nullptr || !isMidi(take) || takeValue(take, "B_MUTE") != 0.0)
            continue;
        const auto start = itemValue(item, "D_POSITION");
        const auto end = start + itemValue(item, "D_LENGTH");
        if (!std::isfinite(start) || !std::isfinite(end) || end <= start)
            continue;
        char hash[128] {};
        if (!midiHash(take, false, hash, sizeof(hash)))
            return {};
        range.signature << hash << ';';
        append(start);
        append(end);
        append(itemValue(item, "B_LOOPSRC"));
        append(takeValue(take, "D_STARTOFFS"));
        append(takeValue(take, "D_PLAYRATE"));
        range.begin = found ? std::min(range.begin, start) : start;
        range.end = found ? std::max(range.end, end) : end;
        found = true;

        std::vector<ProjectNote> notes;
        int mutedNotes = 0;
        const auto sourceLength = takeValue(take, "D_LENGTH");
        const bool repeats = itemValue(item, "B_LOOPSRC") != 0.0 &&
            sourceLength > 0.0 && (end - start) > sourceLength + 1.0e-6;
        if (repeats || !readTakeNotes(take, notes, mutedNotes))
        {
            // Un ítem que repite su fuente no permite inferir el fin de la
            // última nota sin expandir el loop; se conserva la regla C3.
            notesInferable = false;
            continue;
        }
        const auto itemBeginQuarter = quarterAt(source.project, start);
        const auto itemEndQuarter = quarterAt(source.project, end);
        if (!std::isfinite(itemBeginQuarter) || !std::isfinite(itemEndQuarter) ||
            itemEndQuarter <= itemBeginQuarter)
        {
            notesInferable = false;
            continue;
        }
        for (const auto& note : notes)
        {
            const auto noteStart = std::max(note.startQuarter, itemBeginQuarter);
            const auto noteFinish = std::min(note.endQuarter, itemEndQuarter);
            if (!(noteFinish > noteStart))
                continue;
            noteBeginQuarter = haveNote ? std::min(noteBeginQuarter, noteStart)
                                        : noteStart;
            noteEndQuarter = haveNote ? std::max(noteEndQuarter, noteFinish)
                                      : noteFinish;
            haveNote = true;
        }
    }
    if (notesInferable && haveNote && qnToTime != nullptr)
    {
        const auto begin = qnToTime(source.project, noteBeginQuarter);
        const auto end = qnToTime(source.project, noteEndQuarter);
        if (std::isfinite(begin) && std::isfinite(end) && end > begin)
        {
            range.noteBegin = begin;
            range.noteEnd = end;
            range.noteBounded = true;
        }
    }
    range.valid = true;
    return range;
}

juce::String Client::trackName(const Owner& owner) const
{
    const auto read = api<bool (*)(MediaTrack*, char*, int)>("GetTrackName");
    char name[4096] {};
    return read != nullptr && owner.track != nullptr && read(owner.track, name, sizeof(name))
        ? juce::String::fromUTF8(name) : juce::String();
}

int Client::trackOrdinal(const Owner& owner) const
{
    const auto read = api<double (*)(MediaTrack*, const char*)>("GetMediaTrackInfo_Value");
    return read != nullptr && owner.track != nullptr
        ? juce::jmax(0, static_cast<int>(read(owner.track, "IP_TRACKNUMBER"))) : 0;
}

juce::String Client::read(const juce::String& key) const
{
    const auto read = api<const char* (*)(const char*, const char*)>("GetExtState");
    if (read != nullptr)
        if (const auto* value = read(section, key.toRawUTF8()))
            return juce::String::fromUTF8(value);
    return {};
}

void Client::write(const juce::String& key, const juce::String& value) const
{
    const auto write = api<void (*)(const char*, const char*, const char*, bool)>("SetExtState");
    if (write != nullptr)
        write(section, key.toRawUTF8(), value.toRawUTF8(), false);
}

void Client::erase(const juce::String& key) const
{
    const auto erase = api<void (*)(const char*, const char*, bool)>("DeleteExtState");
    if (erase != nullptr)
        erase(section, key.toRawUTF8(), false);
}

juce::String routeKey(ReaProject* project)
{
    return "route/" + juce::String::toHexString(reinterpret_cast<juce::uint64>(project))
                          .paddedLeft('0', 16).toUpperCase();
}

juce::String activeSession(const Client& host, ReaProject* project, juce::uint32 now)
{
    if (project == nullptr)
        return {};
    const auto session = host.read(routeKey(project));
    if (session.isEmpty())
        return {};
    const auto stamp = host.read("alive/" + session);
    if (stamp.isEmpty() || now - static_cast<juce::uint32>(stamp.getLargeIntValue()) > heartbeatLifetimeMs)
        return {};
    return session;
}

juce::String presenceKey(const juce::String& session, const juce::String& guid)
{
    return "presence/" + session + "/" + guid;
}

juce::String commitKey(const juce::String& session, const juce::String& guid,
                       const juce::String& origin)
{
    return "commit/" + session + "/" + guid + "/" + origin;
}

juce::String formatPresence(const juce::String& session, const juce::String& guid,
                            const juce::String& instance, const juce::String& label,
                            juce::uint32 stamp)
{
    juce::DynamicObject::Ptr message = new juce::DynamicObject;
    message->setProperty("format", 1);
    message->setProperty("operation", "presence");
    message->setProperty("session", session);
    message->setProperty("trackGuid", guid);
    message->setProperty("instance", instance);
    message->setProperty("revision", static_cast<juce::int64>(stamp) + 1);
    message->setProperty("label", label);
    return juce::JSON::toString(juce::var(message.get()), true);
}

juce::String readPresence(const Client& client, const juce::String& session,
                          const juce::String& guid, juce::uint32 now)
{
    const auto message = juce::JSON::parse(client.read(presenceKey(session, guid)));
    const auto revision = static_cast<juce::int64>(message.getProperty("revision", {}));
    if (message.getProperty("format", {}) != juce::var(1) ||
        message.getProperty("operation", {}).toString() != "presence" ||
        message.getProperty("session", {}).toString() != session ||
        message.getProperty("trackGuid", {}).toString() != guid ||
        message.getProperty("instance", {}).toString().isEmpty() ||
        revision < 1 || revision > 0x100000000LL ||
        now - static_cast<juce::uint32>(revision - 1) > heartbeatLifetimeMs)
        return {};
    return message.getProperty("label", {}).toString();
}
} // namespace reaperMidiGuide
#endif
