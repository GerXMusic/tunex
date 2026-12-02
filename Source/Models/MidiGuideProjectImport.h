// TuneX - Copyright (C) 2026 Keinoaza. AGPL-3.0.
#pragma once

#include "MidiGuide.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

/**
 * Reading the active take of a MIDI item for the explicit "Importar del
 * proyecto" action (D-417).
 *
 * The rules are the ones of tools/reaper/tunex_send_midi_guide.lua:
 *   - a muted note is counted and skipped;
 *   - a note is kept only when its converted end is greater than its start;
 *   - same start (the ReaScript key rounds the project quarter to `%.6f`) and
 *     same pitch is one note, and the longest end wins;
 *   - the result is ordered by start, then pitch.
 *
 * The PPQ -> project quarter conversion is supplied by the caller because
 * MIDI_GetProjQNFromPPQPos folds the item position, offset, playrate and the
 * project timebase; nothing here assumes a constant tempo or an untrimmed item.
 */
namespace midiGuideProjectImport
{
struct RawNote
{
    double startPPQ = 0.0;
    double endPPQ = 0.0;
    int pitch = 60;
    int velocity = 0;
    bool muted = false;
};

struct Note
{
    double startQuarter = 0.0;
    double endQuarter = 0.0;
    int pitch = 60;
    float velocity = 0.0f;
};

struct TakeRead
{
    std::vector<Note> notes;
    int mutedNotes = 0;
    bool ok = true;
};

// One take. A non-finite conversion means the host could not place a note;
// the whole read is rejected rather than publishing a partial guide.
template <typename ToQuarter>
TakeRead fromTake(const std::vector<RawNote>& raw, ToQuarter toQuarter)
{
    TakeRead result;
    result.notes.reserve(raw.size());
    for (const auto& note : raw)
    {
        if (note.muted)
        {
            ++result.mutedNotes;
            continue;
        }
        const double begin = toQuarter(note.startPPQ);
        const double finish = toQuarter(note.endPPQ);
        if (!std::isfinite(begin) || !std::isfinite(finish))
        {
            result.ok = false;
            result.notes.clear();
            return result;
        }
        if (!(finish > begin))
            continue;
        result.notes.push_back({begin, finish, note.pitch,
                                static_cast<float>(note.velocity) / 127.0f});
    }
    return result;
}

// Cross-take ordering and de-duplication, matching the ReaScript exactly.
inline std::vector<Note> normalise(std::vector<Note> notes)
{
    std::sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) {
        if (a.startQuarter != b.startQuarter)
            return a.startQuarter < b.startQuarter;
        return a.pitch < b.pitch;
    });

    // The ReaScript groups by "%.6f|pitch", so two events with the same key
    // merge even when another pitch sits between them; do the same.
    std::vector<Note> deduped;
    deduped.reserve(notes.size());
    std::map<std::pair<std::int64_t, int>, std::size_t> index;
    for (const auto& note : notes)
    {
        const auto key = std::make_pair(
            static_cast<std::int64_t>(std::llround(note.startQuarter * 1.0e6)),
            note.pitch);
        const auto found = index.find(key);
        if (found == index.end())
        {
            index.emplace(key, deduped.size());
            deduped.push_back(note);
            continue;
        }
        auto& previous = deduped[found->second];
        if (note.endQuarter > previous.endQuarter)
            previous.endQuarter = note.endQuarter;
    }
    std::sort(deduped.begin(), deduped.end(), [](const Note& a, const Note& b) {
        if (a.startQuarter != b.startQuarter)
            return a.startQuarter < b.startQuarter;
        return a.pitch < b.pitch;
    });
    return deduped;
}
} // namespace midiGuideProjectImport
