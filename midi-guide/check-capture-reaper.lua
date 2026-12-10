-- C3 gate: real VST3 capture compared with the ReaScript file writer.
local r = reaper
local root = assert(os.getenv("TUNEX_C3_FIXTURE_DIR"))
local scriptPath = assert(os.getenv("TUNEX_C3_REFERENCE_SCRIPT"))
local section = "TuneXMidiGuide.v1"
local waveform = root .. "/test.wav"

local function log(text)
    local file = assert(io.open(root .. "/result.txt", "a"))
    file:write(text, "\n")
    file:close()
end

local function write(path, text)
    local file = assert(io.open(path, "wb"))
    file:write(text)
    file:close()
end

local function read(path)
    local file = assert(io.open(path, "rb"))
    local content = file:read("*a")
    file:close()
    return content
end

local function run(step)
    local ok, err = xpcall(step, debug.traceback)
    if not ok then log("FAIL " .. err) end
end

local function wait(label, condition, nextStep, seconds)
    local deadline = r.time_precise() + (seconds or 15)
    local function poll()
        run(function()
            local value = condition()
            if value then
                nextStep(value)
            elseif r.time_precise() < deadline then
                r.defer(poll)
            else
                error("timed out: " .. label)
            end
        end)
    end
    r.defer(poll)
end

local function delay(seconds, nextStep)
    local deadline = r.time_precise() + seconds
    wait("delay", function() return r.time_precise() >= deadline end, nextStep, seconds + 1)
end

local function projectRoute(project)
    local address = assert(tostring(project):match("([%x]+)$"))
    local session = r.GetExtState(section, "route/" .. address:upper())
    return session ~= "" and session
end

local function commit(session, guid)
    local published = r.GetExtState(section, "publish-test/" .. session .. "/" .. guid .. "/commit")
    if published ~= "" then return published end
    return r.GetExtState(section, "commit/" .. session .. "/" .. guid .. "/companion")
end

local function addTrack(project)
    local index = r.CountTracks(project)
    r.InsertTrackInProject(project, index, 0)
    local track = assert(r.GetTrack(project, index))
    r.GetSetMediaTrackInfo_String(track, "P_NAME", "Coros", true)
    return track
end

local function addAudio(project)
    local t = addTrack(project)
    local item = assert(r.AddMediaItemToTrack(t))
    local take = assert(r.AddTakeToMediaItem(item))
    r.SetMediaItemTake_Source(take, assert(r.PCM_Source_CreateFromFile(waveform)))
    r.SetMediaItemInfo_Value(item, "D_LENGTH", 2.0)
    assert(r.TrackFX_AddByName(t, "VST3: TuneX", false, -1) >= 0)
    return t
end

local function addMidiTrack(project, pitch, instances)
    local t = addTrack(project)
    for i = 0, instances - 1 do
        assert(r.TrackFX_AddByName(t, "VST3: TuneX MIDI Guide", false, -1) == i)
    end
    local takes = {}
    for i, row in ipairs({{0.15, 0.68}, {0.90, 1.46}}) do
        local item = assert(r.CreateNewMIDIItemInProj(t, row[1], row[2], false))
        local take = assert(r.GetActiveTake(item))
        local ppq = function(time) return r.MIDI_GetPPQPosFromProjTime(take, time) end
        assert(r.MIDI_InsertNote(take, false, false, ppq(row[1]+0.05), ppq(row[1]+0.25),
                                0, pitch+i-1, 96, true))
        assert(r.MIDI_InsertNote(take, false, i == 2, ppq(row[1]+0.29), ppq(row[1]+0.40),
                                4, pitch+i+1, 84, true))
        r.MIDI_Sort(take)
        takes[i] = take
    end
    return t, takes
end

local function getNotes(json)
    local notes = {}
    for first, last, pitch in json:gmatch("%[([%+%-%d%.eE]+)%s*,%s*([%+%-%d%.eE]+)%s*,%s*([%+%-%d%.eE]+)%s*,%s*[%+%-%d%.eE]+%]") do
        notes[#notes+1] = {tonumber(first), tonumber(last), tonumber(pitch)}
    end
    table.sort(notes, function(a, b) return a[1] == b[1] and a[3] < b[3] or a[1] < b[1] end)
    return notes
end

local function compareReference(project, track, actual, stage, expectedCount)
    local redirected = setmetatable({
        getenv = function(name) return (name == "APPDATA" or name == "TUNEX_CONFIG_DIR") and root or os.getenv(name) end,
    }, { __index = os })
    local legacyWriter = setmetatable({
        GetExtState = function(sectionName, key)
            if sectionName == section and key:match("^route/") then return "" end
            return r.GetExtState(sectionName, key)
        end,
    }, { __index = r })
    r.SetOnlyTrackSelected(track)
    assert(r.EnumProjects(-1, "") == project)
    local reference = assert(loadfile(scriptPath, "t", setmetatable(
        {os = redirected, reaper = legacyWriter}, {__index = _G})))()
    assert(reference.ok, reference.error)
    local source = read(reference.path)
    write(root .. "/" .. stage .. "-reaper.json", source)
    write(root .. "/" .. stage .. "-companion.json", actual)
    local expected, got = getNotes(source), getNotes(actual)
    assert(#expected == expectedCount and #got == #expected,
           ("notes mismatch: companion %d / reaper %d (want %d)"):format(#got, #expected, expectedCount))
    local maxDiff = 0.0
    for i, wanted in ipairs(expected) do
        local observed = got[i]
        local diff = math.max(math.abs(wanted[1] - observed[1]), math.abs(wanted[2] - observed[2]))
        assert(wanted[3] == observed[3] and diff <= 0.00012,
               ("note %d wanted %.8f/%.8f/%d got %.8f/%.8f/%d"):format(
                   i, wanted[1], wanted[2], wanted[3], observed[1], observed[2], observed[3]))
        maxDiff = math.max(maxDiff, diff)
    end
    log(("%s: %d tuples, max quarter deviation %.8f"):format(stage, #got, maxDiff))
end

local function captureParameter(track, fx)
    local param = assert(r.TrackFX_GetParamFromIdent(track, fx, "capture"))
    if param < 0 then
        for i = 0, r.TrackFX_GetNumParams(track, fx) - 1 do
            local _, name = r.TrackFX_GetParamName(track, fx, i)
            if name == "Capturar" then param = i; break end
        end
    end
    assert(param >= 0, "no Capturar parameter for ReaScript")
    return param
end

local function capture(project, track, fx, session, guid, stopAt, accept, finished, during)
    local before = commit(session, guid)
    assert(r.GetPlayStateEx(project) == 0)
    assert(r.GetSetRepeatEx(project, 0) == 0)
    r.SetEditCurPos2(project, 0, false, false)
    local param = captureParameter(track, fx)
    local beforeArmRevision = r.GetProjectStateChangeCount(project)
    assert(r.TrackFX_SetParamNormalized(track, fx, param, 1), "could not arm capture")
    delay(0.28, function()
        assert(r.TrackFX_GetParamNormalized(track, fx, param) > 0.5, "capture did not arm")
        local beforePlayRevision = r.GetProjectStateChangeCount(project)
        r.OnPlayButtonEx(project)
        local ranDuring = false
        wait("playback reaches stop position", function()
            local position = r.GetPlayPositionEx(project)
            if during and not ranDuring and position > 0.3 then
                ranDuring = true
                during(param)
            end
            return position >= stopAt
        end, function()
            local beforeStopRevision = r.GetProjectStateChangeCount(project)
            r.OnStopButtonEx(project)
            wait("capture settles after stop", function()
                return r.TrackFX_GetParamNormalized(track, fx, param) < 0.5
            end, function()
                delay(0.12, function()
                    local after = commit(session, guid)
                    log(("pass FX %d project revisions %d/%d/%d/%d"):format(
                        fx, beforeArmRevision, beforePlayRevision, beforeStopRevision,
                        r.GetProjectStateChangeCount(project)))
                    assert((after ~= before) == accept, "unexpected commit after stop: " .. after ..
                        " diagnostic=" .. r.GetExtState(section, "capture-test/" .. session .. "/" .. guid))
                    finished(after)
                end)
            end)
        end)
    end)
end

-- Keep the sequence of capture scenarios readable while the host runs one
-- step at a time on its defer loop.
local function performCapture(project, track, fx, session, guid, stopAt, accept, during)
    local scenario = coroutine.running()
    capture(project, track, fx, session, guid, stopAt, accept, function(value)
        local ok, err = coroutine.resume(scenario, value)
        if not ok then error(debug.traceback(scenario, err)) end
    end, during)
    return coroutine.yield()
end

local function awaitRoute(project, name)
    local scenario = coroutine.running()
    wait("document " .. name .. " route", function() return projectRoute(project) end, function(session)
        delay(0.40, function()
            local ok, err = coroutine.resume(scenario, session)
            if not ok then error(debug.traceback(scenario, err)) end
        end)
    end)
    return coroutine.yield()
end

local function settle(seconds)
    local scenario = coroutine.running()
    delay(seconds, function()
        local ok, err = coroutine.resume(scenario)
        if not ok then error(debug.traceback(scenario, err)) end
    end)
    return coroutine.yield()
end

-- D-417: item with trailing silence. The last note ends at 2.100 s, the item
-- ends at 3.000 s, so a stop at 2.300 s exercises the note-bounded rule; the
-- old C3 item-bounded rule would have rejected it.
local function addTailTrack(project)
    local t = addTrack(project)
    assert(r.TrackFX_AddByName(t, "VST3: TuneX MIDI Guide", false, -1) == 0)
    local item = assert(r.CreateNewMIDIItemInProj(t, 1.0, 3.0, false))
    local take = assert(r.GetActiveTake(item))
    local ppq = function(time) return r.MIDI_GetPPQPosFromProjTime(take, time) end
    assert(r.MIDI_InsertNote(take, false, false, ppq(1.10), ppq(1.50), 0, 50, 96, true))
    assert(r.MIDI_InsertNote(take, false, false, ppq(1.70), ppq(2.10), 0, 52, 96, true))
    r.MIDI_Sort(take)
    return t
end

local function captureTo(project, track, fx, target, finish)
    local scenario = coroutine.running()
    local session = assert(projectRoute(project))
    local guid = r.GetTrackGUID(track):upper()
    local before = commit(session, guid)
    assert(r.GetPlayStateEx(project) == 0)
    assert(r.GetSetRepeatEx(project, 0) == 0)
    r.SetEditCurPos2(project, 0, false, false)
    local param = captureParameter(track, fx)
    assert(r.TrackFX_SetParamNormalized(track, fx, param, 1))
    delay(0.28, function()
        assert(r.TrackFX_GetParamNormalized(track, fx, param) > 0.5, "capture did not arm")
        r.OnPlayButtonEx(project)
        wait("playback reaches " .. target, function()
            return r.GetPlayPositionEx(project) >= target
        end, function()
            finish()
            wait("capture settles", function()
                return r.TrackFX_GetParamNormalized(track, fx, param) < 0.5
            end, function()
                delay(0.25, function()
                    local after = commit(session, guid)
                    local diagnostic = r.GetExtState(section,
                        "capture-test/" .. session .. "/" .. guid)
                    local ok, err = coroutine.resume(scenario, {
                        before = before, after = after, session = session,
                        guid = guid, diagnostic = diagnostic,
                    })
                    if not ok then error(debug.traceback(scenario, err)) end
                end)
            end)
        end)
    end)
    return coroutine.yield()
end

run(function()
    assert(r.GetResourcePath():lower():find("c3-midi-guide", 1, true), "requires isolated C3 profile")
    local a = r.EnumProjects(-1, "")
    assert(r.CountTracks(a) == 0)
    local count = 96000
    local header = string.pack("<c4I4c4c4I4I2I2I4I4I2I2c4I4", "RIFF", 36 + count*2,
        "WAVE", "fmt ", 16, 1, 1, 48000, 96000, 2, 16, "data", count*2)
    local samples = {}
    for i = 1, count do
        samples[i] = string.pack("<i2", math.floor(4000 * math.sin(i * 2 * math.pi * 196 / 48000)))
    end
    write(waveform, header .. table.concat(samples))
    r.SetTempoTimeSigMarker(a, -1, 0.72, -1, -1, 90, 0, 0, false)
    local audioA = addAudio(a)
    local midiA, takesA = addMidiTrack(a, 60, 2)
    addMidiTrack(a, 90, 0) -- concurrent MIDI on a different homonymous track
    local guidA = r.GetTrackGUID(midiA):upper()
    r.TrackFX_Show(audioA, 0, 3)
    local scenario = coroutine.create(function()
        local sessionA = awaitRoute(a, "A")
        local first = performCapture(a, midiA, 0, sessionA, guidA, 1.63, true)
        compareReference(a, midiA, first, "a-first", 3)
        local firstInstance = assert(first:match('"instance"%s*:%s*"([^"]+)"'))

        assert(r.MIDI_DeleteNote(takesA[1], 1))
        assert(r.MIDI_SetNote(takesA[1], 0, nil, nil, nil, nil, nil, 66, nil, false))
        local recapture = performCapture(a, midiA, 0, sessionA, guidA, 1.63, true)
        compareReference(a, midiA, recapture, "a-recapture", 2)
        assert(recapture:find(firstInstance, 1, true), "recapture changed instance ID")
        local second = performCapture(a, midiA, 1, sessionA, guidA, 1.63, true)
        compareReference(a, midiA, second, "a-second-instance", 2)
        assert(not second:find(firstInstance, 1, true), "second FX used the first instance ID")

        performCapture(a, midiA, 0, sessionA, guidA, 0.35, false)
        log("early stop preserved prior commit")
        performCapture(a, midiA, 0, sessionA, guidA, 1.63, false, function(param)
            assert(r.TrackFX_SetParamNormalized(midiA, 0, param, 0))
        end)
        log("explicit cancellation preserved prior commit")
        performCapture(a, midiA, 0, sessionA, guidA, 1.63, false, function()
            assert(r.MIDI_SetNote(takesA[1], 0, nil, nil, nil, nil, nil, 67, nil, false))
        end)
        log("MIDI edit during playback preserved prior commit")

        r.Main_OnCommand(41929, 0)
        local b = r.EnumProjects(-1, "")
        assert(b ~= a)
        r.SetTempoTimeSigMarker(b, -1, 0.72, -1, -1, 145, 0, 0, false)
        local audioB = addAudio(b)
        local midiB = addMidiTrack(b, 73, 1)
        local guidB = r.GetTrackGUID(midiB):upper()
        r.TrackFX_Show(audioB, 0, 3)
        local sessionB = awaitRoute(b, "B")
        assert(sessionB ~= sessionA and commit(sessionB, guidA) == "")
        local other = performCapture(b, midiB, 0, sessionB, guidB, 1.63, true)
        compareReference(b, midiB, other, "b-first", 3)
        assert(commit(sessionA, guidA) == second and commit(sessionA, guidB) == "")
        for i = r.CountTrackMediaItems(midiB) - 1, 0, -1 do
            assert(r.DeleteTrackMediaItem(midiB, r.GetTrackMediaItem(midiB, i)))
        end
        local empty = performCapture(b, midiB, 0, sessionB, guidB, 0.3, true)
        assert(#getNotes(empty) == 0 and empty:match('"notes"%s*:%s*%[%s*%]'))
        write(root .. "/b-empty-companion.json", empty)
        assert(commit(sessionA, guidA) == second)
        log("B empty recapture replaced its notes with [] and left A unchanged")

        -- D-417: trailing silence, early end and Pause without a double send.
        local tail = addTailTrack(b)
        local green = captureTo(b, tail, 0, 2.30, function() r.OnStopButtonEx(b) end)
        log(("trailing silence: stop 2.300 before=%d after=%d %s"):format(
            #green.before, #green.after, green.diagnostic))
        assert(green.after ~= green.before, "silence stop did not publish")
        local red = captureTo(b, tail, 0, 1.60, function() r.OnStopButtonEx(b) end)
        log(("trailing silence: stop 1.600 before=%d after=%d %s"):format(
            #red.before, #red.after, red.diagnostic))
        assert(red.after == green.after, "early stop replaced the guide")
        assert(red.diagnostic:find("antes de", 1, true),
            "no early-end explanation: " .. red.diagnostic)
        log("trailing silence: stop 1.600 not published; " .. red.diagnostic)
        local paused = captureTo(b, tail, 0, 2.30, function() r.OnPauseButtonEx(b) end)
        assert(paused.after ~= green.after, "pause did not publish")
        assert((r.GetPlayStateEx(b) & 2) ~= 0, "transport is not paused")
        r.OnStopButtonEx(b)
        settle(0.40)
        assert(commit(paused.session, paused.guid) == paused.after,
            "stop after pause published twice")
        log("pause: one publish; stop after pause did not publish again")
        r.OnPlayButtonEx(b)
        settle(0.50)
        r.OnStopButtonEx(b)
        settle(0.40)
        assert(commit(paused.session, paused.guid) == paused.after,
            "resume+stop published again")
        log("pause/resume: no joined pass and no second publish")
        log("PASS C3 playback capture")
    end)
    local ok, err = coroutine.resume(scenario)
    if not ok then error(debug.traceback(scenario, err)) end
end)
