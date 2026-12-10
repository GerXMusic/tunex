-- D-417 / C5: Haru Teto copy. Import the 92-note project MIDI with the
-- transport stopped, keep the audio hash, then Stop and Pause at 90.9 s against
-- an incomplete control at 90.5 s. The visual/auditory check is the user's.
local r = reaper
local root = assert(os.getenv("TUNEX_C5_HARU_DIR"))
local sender = assert(os.getenv("TUNEX_C5_HARU_REFERENCE"))
local section = "TuneXMidiGuide.v1"
local mcp = (os.getenv("TEMP") or os.getenv("TMPDIR") or "/tmp"):gsub("\\", "/") .. "/tunex-mcp"
local leadGuid = "{67AC375F-BB4C-4149-95F3-2832D498D1F9}"

local function write(path, text, append)
    local f = assert(io.open(path, append and "ab" or "wb"))
    f:write(text)
    f:close()
end

local function log(text)
    write(root .. "/haru.txt", text .. "\n", true)
end

local function fileText(path)
    local f = io.open(path, "rb")
    if not f then return nil end
    local text = f:read("*a")
    f:close()
    return text
end

local function number(text, key)
    return tonumber(text:match('"' .. key .. '"%s*:%s*([%+%-%d%.eE]+)'))
end

local function stringField(text, key)
    return text:match('"' .. key .. '"%s*:%s*"([^"]*)"')
end

local function await(label, predicate, seconds)
    local caller = coroutine.running()
    local deadline = r.time_precise() + (seconds or 30)
    local function check()
        local ok, value = pcall(predicate)
        if not ok then log("FAIL " .. tostring(value)); return end
        if value then
            local resumed, errorMessage = coroutine.resume(caller, value)
            if not resumed then log("FAIL " .. debug.traceback(caller, errorMessage)) end
        elseif r.time_precise() < deadline then
            r.defer(check)
        else
            log("FAIL timeout: " .. label)
        end
    end
    r.defer(check)
    return coroutine.yield()
end

local function pause(seconds)
    local untilTime = r.time_precise() + seconds
    await("pause", function() return r.time_precise() >= untilTime end, seconds + 1)
end

local function request(instance, command, more)
    local id = r.genGuid():gsub("[{}%-]", "")
    local from = mcp .. "/request_" .. id .. ".json"
    local to = mcp .. "/response_" .. id .. ".json"
    write(from .. ".tmp", ('{"request_id":"%s","target_instance":"%s","command":"%s"%s}')
        :format(id, instance, command, more or ""))
    assert(os.rename(from .. ".tmp", from))
    local text = await(command, function() return fileText(to) end)
    os.remove(to)
    assert(text:match('"ok"%s*:%s*true'), command .. ": " .. text)
    return text
end

local function instances()
    local result = {}
    for i = 0, 500 do
        local file = r.EnumerateFiles(mcp, i)
        if not file then break end
        local id = file:match("^instance_(.+)%.json$")
        if id then result[id] = fileText(mcp .. "/" .. file) or "" end
    end
    return result
end

local function findFx(track, needle)
    for i = 0, r.TrackFX_GetCount(track) - 1 do
        local _, name = r.TrackFX_GetFXName(track, i, "")
        if name:find(needle, 1, true) then return i end
    end
end

local function findParam(track, fx, wanted)
    for i = 0, r.TrackFX_GetNumParams(track, fx) - 1 do
        local _, name = r.TrackFX_GetParamName(track, fx, i)
        if name == wanted then return i end
    end
    error("no parameter " .. wanted)
end

local function trackByGuid(project, guid)
    for i = 0, r.CountTracks(project) - 1 do
        local track = r.GetTrack(project, i)
        if r.GetTrackGUID(track):upper() == guid then return track end
    end
end

local function route(project)
    local address = assert(tostring(project):match("([%x]+)$")):upper()
    local session = r.GetExtState(section, "route/" .. address)
    return session ~= "" and session
end

local function scenario()
    assert(r.GetResourcePath():lower():find("c5-haru", 1, true), "requires isolated C5 Haru profile")
    local project = r.EnumProjects(-1, "")
    local track = assert(trackByGuid(project, leadGuid), "ARA Lead track missing")
    local projectName = ({ r.GetProjectName(project, "") })[2] or ""
    log(("project %s, tracks %d, Lead %s"):format(
        projectName, r.CountTracks(project), leadGuid))

    local midiItem, midiTake, midiNotes
    local firstQuarter, lastQuarter = math.huge, -math.huge
    local lastPitch, lastPpq
    for i = 0, r.CountTrackMediaItems(track) - 1 do
        local item = r.GetTrackMediaItem(track, i)
        local take = r.GetActiveTake(item)
        log(("item %d %.6f..%.6f loop=%d takes=%s"):format(
            i, r.GetMediaItemInfo_Value(item, "D_POSITION"),
            r.GetMediaItemInfo_Value(item, "D_POSITION") +
                r.GetMediaItemInfo_Value(item, "D_LENGTH"),
            r.GetMediaItemInfo_Value(item, "B_LOOPSRC"),
            take and (r.TakeIsMIDI(take) and "midi" or "audio") or "none"))
        if take and r.TakeIsMIDI(take) then
            local ok, count = r.MIDI_CountEvts(take)
            assert(ok)
            log(("MIDI item %.6f..%.6f notes %d srcLen %.6f soffs %.6f rate %.6f"):format(
                r.GetMediaItemInfo_Value(item, "D_POSITION"),
                r.GetMediaItemInfo_Value(item, "D_POSITION") +
                    r.GetMediaItemInfo_Value(item, "D_LENGTH"), count,
                r.GetMediaItemTakeInfo_Value(take, "D_LENGTH"),
                r.GetMediaItemTakeInfo_Value(take, "D_STARTOFFS"),
                r.GetMediaItemTakeInfo_Value(take, "D_PLAYRATE")))
            for k = 0, count - 1 do
                local got, _, _, first, last, _, pitch = r.MIDI_GetNote(take, k)
                assert(got)
                local sqn = r.MIDI_GetProjQNFromPPQPos(take, first)
                local eqn = r.MIDI_GetProjQNFromPPQPos(take, last)
                if sqn < firstQuarter then firstQuarter = sqn end
                if eqn > lastQuarter then
                    lastQuarter = eqn
                    lastPitch, lastPpq = pitch, last
                end
            end
            if not midiNotes or count > midiNotes then
                midiItem, midiTake, midiNotes = item, take, count
            end
        end
    end
    assert(midiNotes == 92, "the ARA Lead MIDI item must have 92 notes, got " .. tostring(midiNotes))
    local firstSeconds = r.TimeMap2_QNToTime(project, firstQuarter)
    local lastSeconds = r.TimeMap2_QNToTime(project, lastQuarter)
    log(("Lead MIDI: %d notes, first %.6f s, last end %.6f s (pitch %s ppq %.3f projtime %.6f)"):format(
        midiNotes, firstSeconds, lastSeconds, tostring(lastPitch), lastPpq or -1,
        lastPpq and r.MIDI_GetProjTimeFromPPQPos(midiTake, lastPpq) or -1))

    local tuneFx = assert(findFx(track, "TuneX"), "TuneX FX missing on ARA Lead")
    r.TrackFX_Show(track, tuneFx, 3)
    local instance = await("TuneX editor and analysis", function()
        for id, state in pairs(instances()) do
            if state:match('"plugin_editor_open"%s*:%s*true') and
                (number(state, "project_notes") or 0) > 0 then return id end
        end
    end, 180)
    log("TuneX instance " .. instance)
    pause(0.5)
    local hashBefore = assert(stringField(request(instance, "probe_audio"), "publish_hash"))
    log("audio hash before import " .. hashBefore)

    -- Precedence: a ReaScript row first, then the explicit import replaces it.
    r.SetOnlyTrackSelected(track)
    local report = assert(loadfile(sender, "t"))()
    assert(report.ok, tostring(report.error))
    log(("ReaScript row: %s, %d notes"):format(report.source_id, report.notes))
    pause(0.8)
    local reaperRow = request(instance, "midi_guides")
    assert(number(reaperRow, "guide_count") == 1 and
        (stringField(reaperRow, "id") or ""):find("^reaper:") and
        number(reaperRow, "total_notes") == 92, reaperRow)
    log("ReaScript row visible before import")

    local guideFx = r.TrackFX_AddByName(track, "VST3: TuneX MIDI Guide", false, -1)
    assert(guideFx >= 0, "could not insert the companion on ARA Lead")
    local session = await("document route", function() return route(project) end, 20)
    local guid = r.GetTrackGUID(track):upper()
    local function published()
        return r.GetExtState(section, "publish-test/" .. session .. "/" .. guid .. "/commit")
    end
    pause(0.6)
    local beforeImport = published()
    local importParam = findParam(track, guideFx, "Importar")
    assert(r.GetPlayStateEx(project) == 0, "import must be measured with transport stopped")
    assert(r.TrackFX_SetParamNormalized(track, guideFx, importParam, 1))
    await("import trigger resets", function()
        return r.TrackFX_GetParamNormalized(track, guideFx, importParam) < 0.5
    end, 10)
    pause(0.6)
    local diagnostic = r.GetExtState(section, "import-test/" .. session .. "/" .. guid)
    assert(published() ~= beforeImport, "import published no commit: " .. diagnostic)
    local importText = request(instance, "midi_guides")
    assert(number(importText, "guide_count") == 1 and number(importText, "total_notes") == 92,
        importText)
    assert((stringField(importText, "id") or ""):find("^companion:"), importText)
    log("import: companion row with 92 notes; transport " .. tostring(r.GetPlayStateEx(project)))
    local hashAfterImport = assert(stringField(request(instance, "probe_audio"), "publish_hash"))
    assert(hashAfterImport == hashBefore, "import changed the published audio")
    log("audio hash after import " .. hashAfterImport)

    -- One pass from 53.0 s, Stop at 90.9 s.
    local function capture(stopAt, pausing)
        assert(r.GetPlayStateEx(project) == 0)
        r.GetSetRepeatEx(project, 0)
        r.SetEditCurPos2(project, 53.0, false, false)
        local before = published()
        local param = findParam(track, guideFx, "Capturar")
        assert(r.TrackFX_SetParamNormalized(track, guideFx, param, 1))
        pause(0.30)
        assert(r.TrackFX_GetParamNormalized(track, guideFx, param) > 0.5, "capture did not arm")
        r.OnPlayButtonEx(project)
        await("play reaches " .. stopAt, function()
            return r.GetPlayPositionEx(project) >= stopAt
        end, 180)
        if pausing then r.OnPauseButtonEx(project) else r.OnStopButtonEx(project) end
        await("capture settles", function()
            return r.TrackFX_GetParamNormalized(track, guideFx, param) < 0.5
        end, 20)
        pause(0.5)
        return before, published()
    end

    local stopBefore, stopAfter = capture(90.9, false)
    assert(stopAfter ~= stopBefore, "Stop at 90.9 did not publish")
    log("Stop 90.9: published; " .. r.GetExtState(section,
        "capture-test/" .. session .. "/" .. guid))
    local stopRow = request(instance, "midi_guides")
    log(("Stop row: %s notes %d"):format(
        tostring(stringField(stopRow, "id")), number(stopRow, "total_notes") or -1))
    local hashStop = assert(stringField(request(instance, "probe_audio"), "publish_hash"))
    assert(hashStop == hashBefore, "Stop capture changed the published audio")

    local pauseBefore, pauseAfter = capture(90.9, true)
    assert(pauseAfter ~= pauseBefore, "Pause at 90.9 did not publish")
    local pausedCommit = pauseAfter
    log("Pause 90.9: published; " .. r.GetExtState(section,
        "capture-test/" .. session .. "/" .. guid))
    assert((r.GetPlayStateEx(project) & 2) ~= 0, "transport is not paused")
    r.OnStopButtonEx(project)
    pause(0.5)
    assert(published() == pausedCommit, "Stop after Pause published twice")
    log("Stop after Pause: no second publish")
    local pauseRow = request(instance, "midi_guides")
    log(("Pause row: %s notes %d"):format(
        tostring(stringField(pauseRow, "id")), number(pauseRow, "total_notes") or -1))
    local hashPause = assert(stringField(request(instance, "probe_audio"), "publish_hash"))
    assert(hashPause == hashBefore, "Pause capture changed the published audio")

    local controlBefore, controlAfter = capture(90.2, false)
    local controlDiagnostic = r.GetExtState(section, "capture-test/" .. session .. "/" .. guid)
    log("control 90.2: " .. controlDiagnostic)
    assert(controlAfter == controlBefore, "incomplete control replaced the guide")
    assert(controlDiagnostic:find("antes de", 1, true),
        "no early-end explanation: " .. controlDiagnostic)
    log("control 90.2: not published")
    local hashControl = assert(stringField(request(instance, "probe_audio"), "publish_hash"))
    assert(hashControl == hashBefore, "control capture changed the published audio")

    write(root .. "/haru-hashes.txt", table.concat({
        "before " .. hashBefore,
        "after-import " .. hashAfterImport,
        "after-stop " .. hashStop,
        "after-pause " .. hashPause,
        "after-control " .. hashControl,
    }, "\n") .. "\n")
    log("PASS C5 Haru")
end

local ok, err = xpcall(function()
    local thread = coroutine.create(scenario)
    local resumed, errorMessage = coroutine.resume(thread)
    if not resumed then error(debug.traceback(thread, errorMessage)) end
end, debug.traceback)
if not ok then log("FAIL " .. tostring(err)) end
