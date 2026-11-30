// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "MidiGuideLive.h"

#include "MidiGuideImporter.h"

#include <algorithm>
#include <cstring>
#include <set>

namespace midiGuideLive
{
namespace
{
constexpr juce::uint64 kFnvOffset = 1469598103934665603ull;
constexpr juce::uint64 kFnvPrime = 1099511628211ull;

void mix(juce::uint64& hash, const void* data, std::size_t bytes)
{
    const auto* raw = static_cast<const juce::uint8*>(data);
    for (std::size_t i = 0; i < bytes; ++i)
    {
        hash ^= raw[i];
        hash *= kFnvPrime;
    }
}

// Length + bytes, so "ab"+"c" and "a"+"bc" do not mix to the same hash.
void mixText(juce::uint64& hash, const std::string& text)
{
    const auto size = static_cast<juce::uint64>(text.size());
    mix(hash, &size, sizeof(size));
    mix(hash, text.data(), text.size());
}
} // namespace

juce::String contentHash(const GuideSource& guide)
{
    juce::uint64 hash = kFnvOffset;
    const auto count = static_cast<juce::uint64>(guide.notes.size());
    mix(hash, &count, sizeof(count));
    for (const auto& note : guide.notes)
    {
        // Field by field, bit exact: a moved note changes the hash even when
        // the list still has the same length.
        mix(hash, &note.startQuarter, sizeof(note.startQuarter));
        mix(hash, &note.endQuarter, sizeof(note.endQuarter));
        mix(hash, &note.pitch, sizeof(note.pitch));
        mix(hash, &note.velocity, sizeof(note.velocity));
    }
    // D-405 §3: renaming the origin track (or relabelling the take) is a change
    // of the guide even when every note stayed put.
    mixText(hash, guide.trackName);
    mixText(hash, guide.label);
    return juce::String::formatted("%016llx",
                                   static_cast<unsigned long long>(hash));
}

juce::String stableSourceId(const juce::String& trackGuid,
                            const juce::String& takeKey)
{
    // V7/D-406: no take key means the guide of the whole TRACK. That is the
    // canonical live id now; the three-field form is only read.
    if (takeKey.trim().isEmpty())
        return "reaper:" + trackGuid.trim();

    juce::String take = takeKey.trim();
    if (take.isEmpty())
        take = "midi";
    // A colon would add a fourth field and make the id look like the old
    // positional one (isLegacyReaperSourceId). The ReaScript does the same.
    take = take.replaceCharacter(':', '_');
    return "reaper:" + trackGuid.trim() + ":" + take;
}

juce::String trackGuidOfReaperSourceId(const juce::String& sourceId)
{
    if (!sourceId.startsWith("reaper:"))
        return {};
    const int start = 7; // after "reaper:"
    const int end = sourceId.indexOfChar(start, ':');
    const juce::String guid =
        end < 0 ? sourceId.substring(start) : sourceId.substring(start, end);
    // A guid never travels with spaces and is never empty: `reaper:` and
    // `reaper::take` are not live ids of a track.
    return guid.trim().isEmpty() ? juce::String() : guid.trim();
}

bool isTrackLevelReaperSourceId(const juce::String& sourceId)
{
    if (trackGuidOfReaperSourceId(sourceId).isEmpty())
        return false;
    return sourceId.indexOfChar(7, ':') < 0;
}

bool isPerItemReaperSourceId(const juce::String& sourceId)
{
    // Three fields, and not the old positional shape (that one is counted
    // apart). Both are obsolete; this one is the V5/V6 id.
    if (trackGuidOfReaperSourceId(sourceId).isEmpty())
        return false;
    if (isTrackLevelReaperSourceId(sourceId))
        return false;
    return !isLegacyReaperSourceId(sourceId);
}

ProjectInfo readProjectInfo(const juce::File& directory)
{
    ProjectInfo info;
    if (!directory.isDirectory())
        return info;
    const auto file = directory.getChildFile("project.json");
    if (!file.existsAsFile())
        return info;

    juce::var root;
    if (juce::JSON::parse(file.loadFileAsString(), root).failed())
        return info;
    const auto* object = root.getDynamicObject();
    if (object == nullptr)
        return info;

    info.id = object->getProperty("project_id").toString().trim();
    info.name = object->getProperty("project_name").toString();
    info.path = object->getProperty("project_path").toString();
    info.found = info.id.isNotEmpty();
    // V9/D-411: read even when the id is empty: the file's AGE is the
    // freshness signal (a .lua run after this document opened).
    info.modifiedTimeMs = file.getLastModificationTime().toMilliseconds();
    return info;
}

bool isLegacyReaperSourceId(const juce::String& sourceId)
{
    if (!sourceId.startsWith("reaper:"))
        return false;

    const int trackEnd = sourceId.indexOfChar(':');
    if (trackEnd < 0)
        return false;
    const int third = sourceId.indexOfChar(trackEnd + 1, ':');
    if (third < 0)
        return false; // only two fields: not a ReaScript live id

    juce::String rest = sourceId.substring(third + 1);
    const int fieldEnd = rest.indexOfChar(':');
    if (fieldEnd <= 0)
        return false; // no take field after it: not the old shape

    const juce::String maybePosition = rest.substring(0, fieldEnd);
    if (!maybePosition.containsOnly("0123456789.-"))
        return false;
    return maybePosition.containsAnyOf("0123456789");
}

juce::File liveFileFor(const juce::File& directory,
                       const juce::String& sourceId)
{
    // Same slug as tools/reaper/tunex_send_midi_guide.lua.
    juce::String slug;
    for (int i = 0; i < sourceId.length(); ++i)
    {
        const auto c = sourceId[i];
        const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                          c == '.';
        slug << (keep ? c : '_');
    }
    return directory.getChildFile("guide_" + slug + ".json");
}

bool retireLiveFile(const juce::File& directory, const juce::String& sourceId)
{
    if (directory.getFullPathName().isEmpty() || sourceId.isEmpty())
        return false;
    auto file = liveFileFor(directory, sourceId);
    if (!file.existsAsFile())
        return true; // nothing to remove

    // Out of the scanner's "guide_*.json" pattern first (an atomic rename), so
    // a scan that is running now cannot resurrect a half-removed guide; then
    // the bytes go. If the rename fails the delete is still attempted: the
    // caller learns the truth from the result.
    auto retired = file.getSiblingFile(file.getFileName() + ".retired");
    if (retired.existsAsFile())
        retired.deleteFile();
    if (file.moveFileTo(retired))
        return retired.deleteFile();
    return file.deleteFile();
}

Status statusFor(const GuideSource& guide, const HostTempoMap& tempo,
                 const juce::String& lastAppliedHash)
{
    Status status;
    status.notes = static_cast<int>(guide.notes.size());
    status.updatedAt = juce::String(guide.importedAt);
    status.hash = contentHash(guide);
    status.changedSinceApply =
        lastAppliedHash.isNotEmpty() && lastAppliedHash != status.hash;

    if (!guide.notes.empty())
    {
        double first = guide.notes.front().startQuarter;
        double last = guide.notes.front().endQuarter;
        for (const auto& note : guide.notes)
        {
            first = std::min(first, note.startQuarter);
            last = std::max(last, note.endQuarter);
        }
        status.hostStartSeconds = tempo.timeForQuarter(first);
        status.hostEndSeconds = tempo.timeForQuarter(last);
    }
    return status;
}

LiveDirectoryScanner::Result
LiveDirectoryScanner::scan(const juce::File& directory)
{
    Result result;
    if (!directory.isDirectory())
    {
        // No folder is not "no guides": the caller keeps what the sidecar
        // loaded (D-363).
        cache.clear();
        return result;
    }
    result.directoryExists = true;
    result.project = readProjectInfo(directory);

    std::vector<juce::File> files;
    for (const auto& entry :
         juce::RangedDirectoryIterator(directory, false, "guide_*.json"))
        if (entry.getFile().existsAsFile())
            files.push_back(entry.getFile());

    // Deterministic order: if two files ever share an id, the last name wins,
    // not whatever the file system returned.
    std::sort(files.begin(), files.end(),
              [](const juce::File& a, const juce::File& b)
              {
                  return a.getFileName() < b.getFileName();
              });

    std::map<juce::String, int> indexById;
    std::vector<juce::String> seenPaths;
    seenPaths.reserve(files.size());

    for (const auto& file : files)
    {
        const juce::String path = file.getFullPathName();
        seenPaths.push_back(path);
        const juce::int64 modified =
            file.getLastModificationTime().toMilliseconds();
        const juce::int64 size = file.getSize();

        auto found = cache.find(path);
        if (found != cache.end() && found->second.modified == modified &&
            found->second.size == size)
        {
            ++result.reused;
        }
        else
        {
            GuideSource source;
            juce::String error;
            if (!MidiGuideImporter::importJsonFile(file, source, error))
            {
                ++result.rejected;
                cache.erase(path);
                continue;
            }
            Cached cached;
            cached.modified = modified;
            cached.size = size;
            cached.source = std::move(source);
            cache[path] = std::move(cached);
            ++result.reRead;
            found = cache.find(path);
        }

        const GuideSource& source = found->second.source;
        if (isLegacyReaperSourceId(juce::String(source.id)))
        {
            // A pre-R10 file (position inside the id). Ignored, not deleted:
            // the file is the user's, but it must not become a second guide.
            ++result.ignored;
            continue;
        }
        if (isPerItemReaperSourceId(juce::String(source.id)))
        {
            // V8/D-409 §4: the pre-V7 per-item id named one ITEM. V8 no longer
            // keeps it "so its notes are not lost": the row of a track is its
            // track-level guide, and the .lua rewrites the file when it runs.
            ++result.obsolete;
            continue;
        }

        const auto insert = indexById.emplace(source.id,
                                              static_cast<int>(result.guides.size()));
        if (!insert.second)
            result.guides[static_cast<std::size_t>(insert.first->second)] =
                source; // one guide per identity
        else
            result.guides.push_back(source);
    }

    // V7/D-406: the unit is the track. When the track-level guide of a GUID is
    // present, any per-item id of that same GUID is the same source track and
    // cannot become a second row (a project whose script was run before V7, or
    // a stale file the cleanup could not remove).
    std::set<juce::String> trackLevelGuids;
    for (const auto& guide : result.guides)
        if (isTrackLevelReaperSourceId(juce::String(guide.id)))
            trackLevelGuids.insert(
                trackGuidOfReaperSourceId(juce::String(guide.id)));
    if (!trackLevelGuids.empty())
    {
        std::vector<GuideSource> kept;
        kept.reserve(result.guides.size());
        for (auto& guide : result.guides)
        {
            const auto guid = trackGuidOfReaperSourceId(juce::String(guide.id));
            if (!guid.isEmpty() &&
                !isTrackLevelReaperSourceId(juce::String(guide.id)) &&
                trackLevelGuids.count(guid) > 0)
            {
                ++result.superseded;
                continue;
            }
            kept.push_back(std::move(guide));
        }
        result.guides.swap(kept);
    }

    // Drop cached sources whose file is gone, so the memory of the scanner
    // does not grow with every re-run.
    for (auto it = cache.begin(); it != cache.end();)
    {
        if (std::find(seenPaths.begin(), seenPaths.end(), it->first) ==
            seenPaths.end())
            it = cache.erase(it);
        else
            ++it;
    }

    return result;
}
} // namespace midiGuideLive
