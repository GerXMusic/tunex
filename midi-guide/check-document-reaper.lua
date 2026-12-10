-- C4: document integration in an isolated REAPER profile.
local r = reaper
local root = assert(os.getenv("TUNEX_C4_FIXTURE_DIR"))
local audio = assert(os.getenv("TUNEX_C4_AUDIO"))
local sender = assert(os.getenv("TUNEX_C4_REFERENCE_SCRIPT"))
local stage = os.getenv("TUNEX_C4_STAGE") or "initial"
local mcp = (os.getenv("TEMP") or os.getenv("TMPDIR") or "/tmp"):gsub("\\", "/") .. "/tunex-mcp"
local section = "TuneXMidiGuide.v1"

local function fileText(path)
    local f = io.open(path, "rb")
    if not f then return nil end
    local text = f:read("*a")
    f:close()
    return text
end

local function write(path, text, append)
    local f = assert(io.open(path, append and "ab" or "wb"))
    f:write(text)
    f:close()
end

local function log(text)
    write(root .. "/" .. stage .. ".txt", text .. "\n", true)
end

local function await(label, predicate, seconds)
    local caller = coroutine.running()
    local deadline = r.time_precise() + (seconds or 20)
    local function check()
        local ok, value = pcall(predicate)
        if not ok then log("FAIL " .. tostring(value)); return end
        if value then
            local resumed, error = coroutine.resume(caller, value)
            if not resumed then log("FAIL " .. debug.traceback(caller, error)) end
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

local function readNumber(text, key)
    return tonumber(text:match('"' .. key .. '"%s*:%s*([%+%-%d%.eE]+)'))
end

local function readString(text, key)
    return text:match('"' .. key .. '"%s*:%s*"([^"]*)"')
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

local function openEditor(track, alreadyOpen)
    local old = instances()
    r.TrackFX_Show(track, 0, 3)
    local instance = await("TuneX opens and analyses a vocal clip", function()
        for id, state in pairs(instances()) do
            if (alreadyOpen or not old[id]) and
                state:match('"plugin_editor_open"%s*:%s*true') and
                (readNumber(state, "project_notes") or 0) > 0 then return id end
        end
    end, 120)
    request(instance, "show_rail_panel", ',"panel":"layers"')
    return instance
end

local function active()
    return r.EnumProjects(-1, "")
end

local function route(project)
    local ptr = assert(tostring(project):match("([%x]+)$")):upper()
    local session = r.GetExtState(section, "route/" .. ptr)
    return session ~= "" and session
end

local function addAudioTrack(project)
    local idx = r.CountTracks(project)
    r.InsertTrackInProject(project, idx, 0)
    local track = assert(r.GetTrack(project, idx))
    r.GetSetMediaTrackInfo_String(track, "P_NAME", "Coros", true)
    local item = assert(r.AddMediaItemToTrack(track))
    local take = assert(r.AddTakeToMediaItem(item))
    r.SetMediaItemTake_Source(take, assert(r.PCM_Source_CreateFromFile(audio)))
    r.SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", 21)
    r.SetMediaItemInfo_Value(item, "D_LENGTH", 4)
    assert(r.TrackFX_AddByName(track, "VST3: TuneX", false, -1) == 0)
    return track, item
end

local function testNote(instance)
    local text = request(instance, "list_notes")
    local sr = assert(readNumber(text, "sample_rate"))
    local hop = assert(readNumber(text, "hop_size"))
    local offset = assert(readNumber(request(instance, "guide_debug"), "active_offset"))
    for fields in text:gmatch("{([^{}]+)}") do
        local first, last = readNumber(fields, "start_frame"), readNumber(fields, "end_frame")
        local pitch = readNumber(fields, "midi")
        if first and last and pitch and fields:match('"rest"%s*:%s*false') then
            local begin, finish = first * hop / sr + offset, last * hop / sr + offset
            if begin > 0.05 and finish < 3.65 and finish - begin > 0.11 then
                return begin, finish, math.floor(pitch + 0.5) + 1
            end
        end
    end
    error("No usable note in first four seconds")
end

local function capture(project, track)
    local param = -1
    for i = 0, r.TrackFX_GetNumParams(track, 1) - 1 do
        local _, name = r.TrackFX_GetParamName(track, 1, i)
        if name == "Capturar" then param = i; break end
    end
    assert(param >= 0)
    r.GetSetRepeatEx(project, 0)
    r.SetEditCurPos2(project, 0, false, false)
    assert(r.TrackFX_SetParamNormalized(track, 1, param, 1))
    pause(0.35)
    assert(r.TrackFX_GetParamNormalized(track, 1, param) > 0.5)
    r.OnPlayButtonEx(project)
    await("play to the end of the MIDI item", function() return r.GetPlayPositionEx(project) > 3.82 end)
    r.OnStopButtonEx(project)
    await("capture stopped", function() return r.TrackFX_GetParamNormalized(track, 1, param) < 0.5 end)
    pause(0.6)
end

local function oneGuide(instance, origin, pitch)
    local text = request(instance, "midi_guides")
    assert(readNumber(text, "guide_count") == 1 and readNumber(text, "total_notes") == 1, text)
    assert(readString(text, "id"):find("^" .. origin .. ":"), text)
    assert(readNumber(text, "first_pitch") == pitch, text)
    log(origin .. ": 1 row / 1 note / pitch " .. pitch)
end

local function fileExists(name)
    return fileText(root .. "/" .. name) ~= nil
end

local function saveCopy(project, name)
    r.Main_SaveProjectEx(project, root .. "/" .. name, 0)
    assert(fileExists(name), "not saved: " .. name)
end

local function initial()
    local a = active()
    assert(r.CountTracks(a) == 0)
    local wanted, audioItem = addAudioTrack(a)
    r.SetMediaItemSelected(audioItem, true)
    local aSession = await("A project route without editor", function() return route(a) end)
    log("A obtained its session before opening the editor")
    local reader = openEditor(wanted)
    local begin, finish, pitch = testNote(reader)
    local hash = assert(readString(request(reader, "probe_audio"), "publish_hash"))
    local guid = r.GetTrackGUID(wanted):upper()

    assert(r.TrackFX_AddByName(wanted, "VST3: TuneX MIDI Guide", false, -1) == 1)
    local midi = assert(r.CreateNewMIDIItemInProj(wanted, 0, 3.7, false))
    local take = assert(r.GetActiveTake(midi))
    local toPpq = function(time) return r.MIDI_GetPPQPosFromProjTime(take, time) end
    assert(r.MIDI_InsertNote(take, false, false, toPpq(begin), toPpq(finish),
                            0, pitch - 2, 96, false))
    r.SetOnlyTrackSelected(wanted)
    local redirected = setmetatable({
        getenv = function(name) return (name == "APPDATA" or name == "TUNEX_CONFIG_DIR") and root or os.getenv(name) end,
    }, { __index = os })
    local scriptEnv = setmetatable({os = redirected}, {__index = _G})
    local function sendGuide()
        local report = assert(loadfile(sender, "t", scriptEnv))()
        assert(report.ok and report.path == "TuneX document", tostring(report.error))
        pause(0.6)
    end
    sendGuide()
    oneGuide(reader, "reaper", pitch - 2)

    -- D-417: the explicit import replaces the ReaScript row and is persisted.
    assert(r.MIDI_SetNote(take, 0, nil, nil, nil, nil, nil, pitch + 2, nil, false))
    local importParam = -1
    for i = 0, r.TrackFX_GetNumParams(wanted, 1) - 1 do
        local _, name = r.TrackFX_GetParamName(wanted, 1, i)
        if name == "Importar" then importParam = i; break end
    end
    assert(importParam >= 0, "no Importar parameter")
    assert(r.TrackFX_SetParamNormalized(wanted, 1, importParam, 1))
    await("import trigger resets", function()
        return r.TrackFX_GetParamNormalized(wanted, 1, importParam) < 0.5
    end, 10)
    pause(0.6)
    oneGuide(reader, "companion", pitch + 2)
    log("explicit import replaced the ReaScript row")

    assert(r.MIDI_SetNote(take, 0, nil, nil, nil, nil, nil, pitch, nil, false))
    capture(a, wanted)
    oneGuide(reader, "companion", pitch)
    local stable = request(reader, "probe_audio")
    assert(readString(stable, "publish_hash") == hash and hash ~= "none", stable)
    log("capture and coexistence: publish_hash " .. hash .. " unchanged")
    assert(r.MIDI_SetNote(take, 0, nil, nil, nil, nil, nil, pitch + 1, nil, false))
    capture(a, wanted)
    oneGuide(reader, "companion", pitch + 1)
    assert(r.MIDI_SetNote(take, 0, nil, nil, nil, nil, nil, pitch - 2, nil, false))
    sendGuide()
    oneGuide(reader, "companion", pitch + 1)
    log("a later ReaScript commit did not displace the companion")
    local application = request(reader, "apply_midi_guide", ',"scope":"active"')
    assert((readNumber(application, "changed") or readNumber(application, "changes") or 0) > 0,
        application)
    log("applied on the verified owning ARA track")
    local undo = request(reader, "undo")
    assert(readNumber(undo, "shifted_notes") == 0, undo)
    r.TrackFX_Delete(wanted, 1)
    saveCopy(a, "with-guide.rpp")
    write(root .. "/expected.txt", tostring(pitch + 1))
    write(root .. "/session.txt", aSession)

    local wrongTrack, wrongItem = addAudioTrack(a)
    r.SelectAllMediaItems(a, false)
    r.SetMediaItemSelected(wrongItem, true)
    local wrongReader = openEditor(wrongTrack)
    oneGuide(wrongReader, "companion", pitch + 1)
    local wrongHash = readString(request(wrongReader, "probe_audio"), "publish_hash")
    local rejected = request(wrongReader, "apply_midi_guide", ',"scope":"active"')
    assert(readNumber(rejected, "changed") == 0 and rejected:match('"read_only"%s*:%s*true'), rejected)
    assert(readString(request(wrongReader, "probe_audio"), "publish_hash") == wrongHash)
    log("homonymous audio track in A: read-only; publish_hash unchanged")

    r.Main_OnCommand(41929, 0)
    local b = active()
    local other, itemB = addAudioTrack(b)
    r.SetMediaItemSelected(itemB, true)
    local bReader = openEditor(other)
    local bSession = await("B project route", function() return route(b) end)
    assert(bSession ~= aSession)
    assert(r.GetExtState(section, "commit/" .. bSession .. "/" .. guid .. "/companion") == "")
    assert(readNumber(request(bReader, "midi_guides"), "guide_count") == 0)
    log("B Coros received 0 guides with A open")
    r.SelectProjectInstance(a)
    r.Main_openProject("noprompt:" .. root .. "/with-guide.rpp")
    assert(r.IsProjectDirty(active()) == 0, "saved A did not reopen cleanly")
    r.Main_OnCommand(40860, 0)
    assert(active() == b and r.EnumProjects(1, "") == nil, "A was not closed")
    log("PASS C4 initial")
end

local function restore()
    assert(r.CountTracks(active()) > 0, "pass the saved .rpp before the check script")
    local track = assert(r.GetTrack(active(), 0))
    assert(r.TrackFX_GetCount(track) == 1, "companion must not be active")
    local reader = openEditor(track, true) -- the fresh profile may restore the floating editor
    local session = await("fresh route after reopen", function() return route(active()) end)
    assert(session ~= fileText(root .. "/session.txt"), "the initial session was reused")
    if stage == "restored" then
        oneGuide(reader, "companion", assert(tonumber(fileText(root .. "/expected.txt"))))
        log("READY C4 remove")
        await("press the guide's accessible remove button", function()
            return fileExists("removed.signal")
        end, 60)
        local text = request(reader, "midi_guides")
        assert(readNumber(text, "guide_count") == 0, text)
        saveCopy(active(), "without-guide.rpp")
        log("PASS C4 restored-and-removed")
    else
        local text = request(reader, "midi_guides")
        assert(readNumber(text, "guide_count") == 0, text)
        log("PASS C4 reopened-without-guide")
    end
end

local entry = coroutine.create(function()
    assert(r.GetResourcePath():lower():find("c4-midi-guide", 1, true), "requires isolated C4 profile")
    if stage == "initial" then initial() else restore() end
end)
local ok, err = coroutine.resume(entry)
if not ok then log("FAIL " .. debug.traceback(entry, err)) end
