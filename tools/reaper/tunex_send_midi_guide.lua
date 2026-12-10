-- TuneX MIDI guide sender (REAPER ReaScript, V8/D-409)
--
-- Reads the SELECTED TRACK, every MIDI item on it, and writes ONE guide JSON
-- with all the notes of the track, consumed by TuneX at
--   %APPDATA%\TuneX\guides\live\guide_<id>.json   (schema 1, atomic write)
--
-- Why the track and not the item: the guide of a song is a track (Lead, Harm 1,
-- Harm 2, Low Harm, High Harm, Doubler). The author splits and spaces the
-- items freely, so an item is an accident of editing, never the identity. V7
-- (D-406) folds every MIDI item of the track into one note list, unmuted notes
-- only, and writes one file per track: `source_id = reaper:<trackGUID>`.
--
-- Why project QN: the guide is a song-level reference. REAPER's
-- MIDI_GetProjQNFromPPQPos already folds the item position, playrate and
-- timebase, so the JSON stays correct when the item moves or the tempo map
-- changes (the quarters do not change, the seconds do).
--
-- PROJECT (V8/D-409): a guide belongs to the project it was measured in and to
-- no other. The script therefore
--   1. resolves the open project's identity - a GUID kept in the project's own
--      extended state (`SetProjExtState`, so it travels with the .rpp) plus the
--      project name and path REAPER reports ("" + "(sin guardar)" for a project
--      that was never saved);
--   2. writes `project.json` in the live folder (schema 1, the current
--      identity, which the plug-in reads; the name does NOT match `guide_*`, so
--      no reader mistakes it for a guide);
--   3. PURGES the live folder: every `guide_*.json` of a `reaper:` source whose
--      `project_id` is not this project's, and every obsolete id (three fields:
--      `reaper:<GUID>:<take>` of pre-V7 and the older positional
--      `reaper:<GUID>:<position>:<take>`), is DELETED. The author's rule
--      (2026-11-29): old guides are of no use under any concept, only the ones
--      of this project may appear. The purge touches only files this script
--      wrote (`reaper:` ids): a `file:`/`companion:` JSON is left alone.
--   4. tags the guide it writes with `project_id`, `project_name`,
--      `project_path` and `track_ordinal` (the track's position in the DAW,
--      1-based: the plug-in orders the rows by it, top of the project first).
--
-- Overlapping items are NOT an error: the notes are the union (a duplicate that
-- lands on the same start and pitch is one note, the longest end wins, exactly
-- as GuideSource::normalise() dedupes). Muted items and muted takes are skipped;
-- muted notes are counted and skipped.
--
-- Cleanup of the per-item files of the same track (`reaper:<GUID>:<take>`, and
-- the pre-R10 positional ones) used to be per track; the project purge already
-- covers it, and it stays as a second net for a folder shared with a v7 script.
--
-- Usage: select ONE track (any selection inside it) and run the script. It only
-- writes the project's extended state (a project datum, saved with the .rpp);
-- nothing else of the project is modified. Run it again after editing the track
-- to refresh. See plan/midi-guia-afinacion-hoja-de-ruta.md and D-406/D-409.

local STATE_SECTION = "TuneX"
local STATE_KEY = "project_guid"
local UNSAVED_NAME = "(sin guardar)"

local function trim(s)
    return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function jsonEscape(s)
    s = s:gsub("\\", "\\\\")
    s = s:gsub("\"", "\\\"")
    s = s:gsub("\n", "\\n")
    s = s:gsub("\r", "\\r")
    s = s:gsub("\t", "\\t")
    return s
end

local function fmt(x)
    return string.format("%.9f", x)
end

local function writeAtomic(path, text)
    local tmp = path .. ".tmp"
    local f, err = io.open(tmp, "wb")
    if not f then
        return false, err
    end
    f:write(text)
    f:close()
    os.remove(path) -- Windows os.rename does not overwrite
    local ok, rerr = os.rename(tmp, path)
    if not ok then
        os.remove(tmp)
        return false, rerr
    end
    return true
end

-- Identity of the OPEN project (V8/D-409). The GUID lives in the project's own
-- extended state, so it is restored with the .rpp by any REAPER install; it is
-- generated once, the first time the script runs in that project.
local function projectIdentity(proj)
    if not proj then
        return { id = "", name = UNSAVED_NAME, path = "" }
    end
    local _, name = reaper.GetProjectName(proj, "")
    local _, path = reaper.GetProjectPathEx(proj, "")
    name = trim(name or "")
    path = trim(path or "")

    local found, guid = reaper.GetProjExtState(proj, STATE_SECTION, STATE_KEY)
    guid = (found == 1) and trim(guid or "") or ""
    if guid == "" and reaper.genGuid then
        guid = trim(reaper.genGuid() or "")
        if guid ~= "" then
            reaper.SetProjExtState(proj, STATE_SECTION, STATE_KEY, guid)
        end
    end
    if guid == "" then
        -- genGuid unavailable: the saved path is the only stable datum there is.
        -- An unsaved project then has no identity, and `main` refuses to purge
        -- with it (deleting the folder of an unknown project is worse).
        guid = path ~= "" and ("path:" .. path) or ""
    end

    return {
        id = guid,
        name = name ~= "" and name or UNSAVED_NAME,
        path = path,
    }
end

-- Reads the two identity fields of an already written guide (the head is enough:
-- both are written before the notes).
local function readGuideIdentity(path)
    local f = io.open(path, "rb")
    if not f then
        return nil, nil
    end
    local head = f:read(4096) or ""
    f:close()
    return head:match('"source_id"%s*:%s*"([^"]*)"'),
           head:match('"project_id"%s*:%s*"([^"]*)"')
end

-- Three fields (`reaper:<GUID>:<take>`, and the older
-- `reaper:<GUID>:<position>:<take>`): one ITEM, never the track. V7 stopped
-- writing them; V8 (D-409 §4) stops keeping them, because a row per item is a
-- row that is not the track.
local function isObsoleteSourceId(id)
    local rest = id:match("^reaper:(.+)$")
    if not rest then
        return false
    end
    local _, colons = rest:gsub(":", "")
    return colons >= 1
end

local function listGuideFiles(guideDir)
    local names = {}
    local index = 0
    while true do
        local name = reaper.EnumerateFiles(guideDir, index)
        if not name then
            break
        end
        index = index + 1
        if name:match("^guide_.*%.json$") then
            names[#names + 1] = name
        end
    end
    return names
end

-- Deletes every guide of another project and every obsolete id (V8/D-409).
-- Only `reaper:` files, which are the ones this script owns: `file:` (a .mid
-- import) and `companion:` JSONs are not touched. Returns the removed count.
local function purgeForeignGuides(guideDir, projectId)
    local names = listGuideFiles(guideDir)
    local removed = 0
    for i = 1, #names do
        local full = guideDir .. "/" .. names[i]
        local id, project = readGuideIdentity(full)
        if id and id:match("^reaper:") then
            local foreign = trim(project or "") ~= projectId
            if isObsoleteSourceId(id) or foreign then
                if os.remove(full) then
                    removed = removed + 1
                end
            end
        end
    end
    return removed
end

local function writeProjectMarker(guideDir, project)
    local json = string.format(
        '{\n  "schema": 1,\n  "project_id": "%s",\n  "project_name": "%s",\n' ..
        '  "project_path": "%s",\n  "updated_utc": "%s"\n}\n',
        jsonEscape(project.id),
        jsonEscape(project.name),
        jsonEscape(project.path),
        os.date("!%Y-%m-%dT%H:%M:%SZ"))
    return writeAtomic(guideDir .. "/project.json", json)
end

-- Removes every OTHER guide file of this track: the obsolete per-item ids of
-- the same GUID and any older copy of the track id itself. A file of another
-- track is left alone (the project purge already dropped the rest).
local function removeOtherGuidesOfTrack(guideDir, trackGuid, keepPath)
    local trackId = "reaper:" .. trackGuid
    local prefix = trackId .. ":"
    local names = listGuideFiles(guideDir)

    -- Collect first: deleting while enumerating can skip the next name.
    local removed = 0
    for i = 1, #names do
        local full = guideDir .. "/" .. names[i]
        if full:lower() ~= keepPath:lower() then
            local id = readGuideIdentity(full)
            if id and (id == trackId or id:sub(1, #prefix) == prefix) then
                if os.remove(full) then
                    removed = removed + 1
                end
            end
        end
    end
    return removed
end

-- One track's notes: every MIDI item, active take, unmuted, in project QN.
-- Returns the note list, the counters and why it may be empty.
local function collectTrackNotes(track)
    local entries = {}
    local byStartPitch = {}
    local midiItems = 0
    local mutedItems = 0
    local mutedNotes = 0
    local items = reaper.CountTrackMediaItems(track)

    for i = 0, items - 1 do
        local item = reaper.GetTrackMediaItem(track, i)
        if item then
            local take = reaper.GetActiveTake(item)
            local itemMuted = reaper.GetMediaItemInfo_Value(item, "B_MUTE") ~= 0
            local takeMuted = take ~= nil and
                reaper.GetMediaItemTakeInfo_Value(take, "B_MUTE") ~= 0
            if take and reaper.TakeIsMIDI(take) then
                if itemMuted or takeMuted then
                    -- The author silenced this item: it is not part of the guide.
                    mutedItems = mutedItems + 1
                else
                    midiItems = midiItems + 1
                    local ok, notes = reaper.MIDI_CountEvts(take)
                    if ok then
                        for k = 0, notes - 1 do
                            local rok, _sel, muted, startppq, endppq, _chan, pitch, vel =
                                reaper.MIDI_GetNote(take, k)
                            if rok then
                                if muted then
                                    mutedNotes = mutedNotes + 1
                                else
                                    local sqn = reaper.MIDI_GetProjQNFromPPQPos(take, startppq)
                                    local eqn = reaper.MIDI_GetProjQNFromPPQPos(take, endppq)
                                    if eqn > sqn then
                                        -- Same start and pitch is the same note
                                        -- (overlapping items / a repeated event);
                                        -- the longest end wins, as normalise() does.
                                        local key = string.format("%.6f|%d", sqn,
                                                                  math.floor(pitch + 0.5))
                                        local known = byStartPitch[key]
                                        if known then
                                            if eqn > known[2] then
                                                known[2] = eqn
                                            end
                                        else
                                            local entry = { sqn, eqn, pitch, vel / 127.0 }
                                            byStartPitch[key] = entry
                                            entries[#entries + 1] = entry
                                        end
                                    end
                                end
                            end
                        end
                    end
                end
            end
        end
    end

    -- Deterministic order: start, then pitch.
    table.sort(entries, function(a, b)
        if a[1] ~= b[1] then return a[1] < b[1] end
        return a[3] < b[3]
    end)

    return entries, midiItems, mutedItems, mutedNotes
end

local function main()
    local owner = reaper.EnumProjects(-1, "")
    local project = projectIdentity(owner)
    local address = owner and tostring(owner):match("([%x]+)$")
    local scope = "TuneXMidiGuide.v1"
    local session = address and reaper.GetExtState(scope, "route/" .. address:upper()) or ""
    local verified = session:match("^[%x]+$") ~= nil and #session == 32

    local guideDir, purged = nil, 0
    if not verified then
        local config = os.getenv("TUNEX_CONFIG_DIR")
        if not config or config == "" then
            local appdata = os.getenv("APPDATA")
            if appdata and appdata ~= "" then
                config = appdata .. "/TuneX"
            else
                local home = os.getenv("HOME")
                if home and home ~= "" then
                    config = home .. "/Library/TuneX"
                end
            end
        end
        if not config then
            return { ok = false, error = "APPDATA, HOME y TUNEX_CONFIG_DIR sin definir" }
        end
        guideDir = config .. "/guides/live"
        reaper.RecursiveCreateDirectory(guideDir, 0)
        -- Legacy receivers still need the marker even when the selection has
        -- no guide. Validated TuneX documents never read this global channel.
        if project.id ~= "" then
            writeProjectMarker(guideDir, project)
            purged = purgeForeignGuides(guideDir, project.id)
        end
    end

    local selected = owner and reaper.CountSelectedTracks(owner) or 0
    if selected == 0 then
        return { ok = false, project = project, purged_files = purged,
                 error = "no track selected" }
    end
    -- The first selected track: a guide is ONE track.
    local track = reaper.GetSelectedTrack(owner, 0)
    if not track then
        return { ok = false, project = project, purged_files = purged,
                 error = "no track selected" }
    end

    local trackGuid = reaper.GetTrackGUID(track):upper()
    if selected > 1 then
        reaper.ShowConsoleMsg(string.format(
            "TuneX guide: %d tracks selected; using the first one. " ..
            "A guide is ONE track: select one track and run it again for " ..
            "each guide track.\n", selected))
    end
    -- V5/D-405 §2: the plugin matches `track_name` against the host track name
    -- (trimmed on both sides) to choose the owner bucket, so the origin name is
    -- written trimmed too.
    local trackName = trim(({ reaper.GetTrackName(track) })[2] or "")

    -- V7/D-406: the id is the track. No take, no item, no position.
    local sourceId = "reaper:" .. trackGuid

    -- V8/D-410: the row order of the layers panel is the DAW's track order.
    local trackNumber = math.floor(
        reaper.GetMediaTrackInfo_Value(track, "IP_TRACKNUMBER") + 0.5)
    if trackNumber < 1 then
        trackNumber = 0
    end

    local entries, midiItems, mutedItems, mutedNotes = collectTrackNotes(track)
    if midiItems == 0 then
        return { ok = false, project = project, purged_files = purged,
                 error = "the selected track has no active MIDI item" }
    end
    if #entries == 0 then
        -- Nothing to write: an empty guide is rejected by TuneX. The previous
        -- file is left alone rather than replaced by an unusable one.
        return { ok = false, project = project, purged_files = purged,
                 error = string.format(
            "the selected track has no unmuted notes (%d MIDI item(s), %d " ..
            "muted item(s), %d muted note(s))", midiItems, mutedItems,
            mutedNotes) }
    end

    local parts = {}
    for i = 1, #entries do
        local e = entries[i]
        parts[#parts + 1] = string.format("[%s,%s,%d,%.5f]",
                                          fmt(e[1]), fmt(e[2]),
                                          math.floor(e[3] + 0.5), e[4])
    end

    local label = trackName ~= "" and trackName or "MIDI"
    if verified then
        if reaper.GetExtState(scope, "route/" .. address:upper()) ~= session or
            not reaper.ValidatePtr2(owner, track, "MediaTrack*") then
            return { ok = false, project = project, error = "project route changed" }
        end
        local key = "commit/" .. session .. "/" .. trackGuid .. "/reaper"
        local revision = (tonumber(reaper.GetExtState(scope, key .. "/revision")) or 0) + 1
        local payload = ('{"format":1,"operation":"commit","session":"%s","trackGuid":"%s",' ..
            '"instance":"reascript","revision":%d,"guide":{"id":"%s","label":"%s",' ..
            '"kind":"reascript","trackName":"%s","trackOrdinal":%d,"projectId":"%s",' ..
            '"projectName":"%s","notes":[%s]}}')
            :format(session, jsonEscape(trackGuid), revision,
                    jsonEscape(sourceId), jsonEscape(label), jsonEscape(trackName),
                    trackNumber, jsonEscape(project.id), jsonEscape(project.name),
                    table.concat(parts, ","))
        reaper.SetExtState(scope, key .. "/revision", tostring(revision), false)
        reaper.SetExtState(scope, key, payload, false)
        return {
            ok = true, path = "TuneX document", project = project, track_ordinal = trackNumber,
            notes = #entries, items = midiItems, muted_items = mutedItems, muted_skipped = mutedNotes,
            purged_files = 0, removed_files = 0, source_id = sourceId, label = label,
            first = entries[1], last = entries[#entries],
        }
    end

    -- `track_name` is the ORIGIN track name: it is the role and the owner
    -- bucket of the guide (D-401, D-405), never the track that receives it.
    -- `project_*` is the identity of the project the guide was measured in
    -- (V8/D-409) and `track_ordinal` its place in the DAW (V8/D-410). Additive:
    -- old readers ignore what they do not know.
    local json = string.format(
        '{\n  "schema": 1,\n  "source_id": "%s",\n  "label": "%s",\n' ..
        '  "track_name": "%s",\n  "track_id": "%s",\n  "take": "",\n' ..
        '  "track_ordinal": %d,\n' ..
        '  "project_id": "%s",\n  "project_name": "%s",\n' ..
        '  "project_path": "%s",\n' ..
        '  "kind": "reascript",\n  "host": "REAPER",\n' ..
        '  "created_utc": "%s",\n  "notes": [%s]\n}\n',
        jsonEscape(sourceId),
        jsonEscape(label),
        jsonEscape(trackName),
        jsonEscape(trackGuid),
        trackNumber,
        jsonEscape(project.id),
        jsonEscape(project.name),
        jsonEscape(project.path),
        os.date("!%Y-%m-%dT%H:%M:%SZ"),
        table.concat(parts, ","))

    -- One file per TRACK: the name comes from the id, so re-running overwrites
    -- it and a moved or split item never produces a second one.
    local slug = sourceId:gsub("[^%w%-_%.]", "_")
    local path = guideDir .. "/guide_" .. slug .. ".json"
    local wok, werr = writeAtomic(path, json)
    if not wok then
        return { ok = false, project = project, purged_files = purged,
                 error = "write failed: " .. tostring(werr) }
    end

    local removed = removeOtherGuidesOfTrack(guideDir, trackGuid, path)

    return {
        ok = true,
        path = path,
        project = project,
        track_ordinal = trackNumber,
        notes = #entries,
        items = midiItems,
        muted_items = mutedItems,
        muted_skipped = mutedNotes,
        purged_files = purged,
        removed_files = removed,
        source_id = sourceId,
        label = label,
        first = entries[1],
        last = entries[#entries],
    }
end

local result = main()
if result.ok then
    reaper.ShowConsoleMsg(string.format(
        "TuneX guide: %d notes from %d item(s) of the track -> %s\n" ..
        "  project: %s (%s), track %d\n",
        result.notes, result.items, result.path,
        result.project.name, result.project.id, result.track_ordinal))
    if result.muted_items > 0 or result.muted_skipped > 0 then
        reaper.ShowConsoleMsg(string.format(
            "  skipped: %d muted item(s), %d muted note(s)\n",
            result.muted_items, result.muted_skipped))
    end
    if result.removed_files > 0 then
        reaper.ShowConsoleMsg(string.format(
            "  removed %d obsolete file(s) of the same track\n",
            result.removed_files))
    end
    if result.purged_files > 0 then
        reaper.ShowConsoleMsg(string.format(
            "  purged %d guide file(s) of another project\n",
            result.purged_files))
    end
else
    reaper.ShowConsoleMsg("TuneX guide: " .. tostring(result.error) .. "\n")
    if result.project and result.purged_files > 0 then
        reaper.ShowConsoleMsg(string.format(
            "  purged %d guide file(s) of another project\n",
            result.purged_files))
    end
end
return result
