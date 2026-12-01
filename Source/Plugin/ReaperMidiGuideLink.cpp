// TuneX - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#include "ReaperMidiGuideLink.h"

#if JUCE_WINDOWS
#include <guiddef.h>
#include <pluginterfaces/vst/ivsthostapplication.h>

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
    return guid.isNotEmpty() ? Owner{project, guid} : Owner{};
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
