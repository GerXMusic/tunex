-- C5 (D-417): "Importar del proyecto" without Play, parity with the ReaScript.
-- Covers tempo map, item offset/playrate, item/take/note mutes, duplicates,
-- trimmed items and looped items. Two projects keep their own commit.
local r = reaper
local root = assert(os.getenv("TUNEX_C5_FIXTURE_DIR"))
local sender = assert(os.getenv("TUNEX_C5_REFERENCE_SCRIPT"))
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
    return r.GetExtState(section, "commit/" .. session .. "/" .. guid .. "/companion")
end

local function addTrack(project, name)
    local index = r.CountTracks(project)
    r.InsertTrackInProject(project, index, 0)
    local track = assert(r.GetTrack(project, index))
    r.GetSetMediaTrackInfo_String(track, "P_NAME", name or "Coros", true)
    return track
end

local function addAudio(project)
    local track = addTrack(project, "Coros")
    local item = assert(r.AddMediaItemToTrack(track))
    local take = assert(r.AddTakeToMediaItem(item))
    r.SetMediaItemTake_Source(take, assert(r.PCM_Source_CreateFromFile(waveform)))
    r.SetMediaItemInfo_Value(item, "D_LENGTH", 2.0)
    assert(r.TrackFX_AddByName(track, "VST3: TuneX", false, -1) >= 0)
    return track
end

local function addGuide(track)
    local fx = assert(r.TrackFX_AddByName(track, "VST3: TuneX MIDI Guide", false, -1))
    assert(fx == 0, "one companion per track")
    return fx
end

local function addMidiItem(track, startTime, length, notes, options)
    local item = assert(r.CreateNewMIDIItemInProj(track, startTime, startTime + length, false))
    local take = assert(r.GetActiveTake(item))
    local toPpq = function(time) return assert(r.MIDI_GetPPQPosFromProjTime(take, time)) end
    for _, note in ipairs(notes) do
        assert(r.MIDI_InsertNote(take, false, note[5] or false, toPpq(note[1]), toPpq(note[2]),
                                 note[6] or 0, note[3], note[4] or 96, true))
    end
    r.MIDI_Sort(take)
    if options then
        if options.playrate then
            r.SetMediaItemTakeInfo_Value(take, "D_PLAYRATE", options.playrate)
        end
        if options.offset then
            r.SetMediaItemTakeInfo_Value(take, "D_STARTOFFS", options.offset)
        end
        if options.itemMute then r.SetMediaItemInfo_Value(item, "B_MUTE", 1) end
        if options.takeMute then r.SetMediaItemTakeInfo_Value(take, "B_MUTE", 1) end
        if options.loop then
            r.SetMediaItemInfo_Value(item, "B_LOOPSRC", 1)
            r.SetMediaItemInfo_Value(item, "D_LENGTH", length * 2)
        end
        if options.trim then r.SetMediaItemInfo_Value(item, "D_LENGTH", length * 0.6) end
    end
    return item, take
end

local function getNotes(json)
    local notes = {}
    for first, last, pitch in json:gmatch("%[([%+%-%d%.eE]+)%s*,%s*([%+%-%d%.eE]+)%s*,%s*([%+%-%d%.eE]+)%s*,%s*[%+%-%d%.eE]+%]") do
        notes[#notes+1] = {tonumber(first), tonumber(last), tonumber(pitch)}
    end
    table.sort(notes, function(a, b) return a[1] == b[1] and a[3] < b[3] or a[1] < b[1] end)
    return notes
end

local function reference(track)
    local legacyWriter = setmetatable({
        GetExtState = function(sectionName, key)
            if sectionName == section and key:match("^route/") then return "" end
            return r.GetExtState(sectionName, key)
        end,
    }, { __index = r })
    local redirected = setmetatable({
        getenv = function(name) return (name == "APPDATA" or name == "TUNEX_CONFIG_DIR") and root or os.getenv(name) end,
    }, { __index = os })
    r.SetOnlyTrackSelected(track)
    local report = assert(loadfile(sender, "t", setmetatable(
        { os = redirected, reaper = legacyWriter }, { __index = _G })))()
    assert(report.ok, report.error)
    return getNotes(read(report.path)), read(report.path)
end

local function importParameter(track, fx)
    for i = 0, r.TrackFX_GetNumParams(track, fx) - 1 do
        local _, name = r.TrackFX_GetParamName(track, fx, i)
        if name == "Importar" then return i end
    end
    error("no Importar parameter")
end

local function triggerImport(project, track, fx)
    assert(r.GetPlayStateEx(project) == 0, "import must run with the transport stopped")
    local param = importParameter(track, fx)
    assert(r.TrackFX_SetParamNormalized(track, fx, param, 1), "could not trigger import")
    local scenario = coroutine.running()
    delay(0.45, function()
        assert(r.TrackFX_GetParamNormalized(track, fx, param) < 0.5, "import trigger did not reset")
        local ok, err = coroutine.resume(scenario)
        if not ok then error(debug.traceback(scenario, err)) end
    end)
    return coroutine.yield()
end

local function published(session, guid)
    return r.GetExtState(section, "publish-test/" .. session .. "/" .. guid .. "/commit")
end

local function importGuide(project, track, fx, session, guid)
    local before = published(session, guid)
    triggerImport(project, track, fx)
    local after = published(session, guid)
    local diagnostic = r.GetExtState(section, "import-test/" .. session .. "/" .. guid)
    assert(after ~= before, "import did not publish: " .. diagnostic)
    assert(r.GetPlayStateEx(project) == 0, "import moved the transport")
    return after
end

local function awaitRoute(project)
    local scenario = coroutine.running()
    wait("document route", function() return projectRoute(project) end, function(session)
        delay(0.40, function()
            local ok, err = coroutine.resume(scenario, session)
            if not ok then error(debug.traceback(scenario, err)) end
        end)
    end)
    return coroutine.yield()
end

local function compare(track, actual, stage, expected, tolerance)
    local wanted, source = reference(track)
    write(root .. "/" .. stage .. "-reaper.json", source)
    write(root .. "/" .. stage .. "-companion.json", actual)
    local got = getNotes(actual)
    assert(#wanted == expected, ("reference count %d, want %d"):format(#wanted, expected))
    assert(#got == #wanted, ("companion count %d, reference %d (want %d)"):format(
        #got, #wanted, expected))
    local maxDiff = 0.0
    for i = 1, #wanted do
        local a, b = wanted[i], got[i]
        local diff = math.max(math.abs(a[1] - b[1]), math.abs(a[2] - b[2]))
        assert(a[3] == b[3], ("note %d pitch reference %d companion %d"):format(i, a[3], b[3]))
        assert(diff <= (tolerance or 1e-8),
            ("note %d delta %.12f start %.9f/%.9f end %.9f/%.9f"):format(
                i, diff, a[1], b[1], a[2], b[2]))
        maxDiff = math.max(maxDiff, diff)
    end
    log(("%s: %d tuples, max quarter deviation %.12f"):format(stage, #got, maxDiff))
end

local function scenario()
    assert(r.GetResourcePath():lower():find("c5-midi-guide", 1, true), "requires isolated C5 profile")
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

    -- A: tempo map, duplicate pair, offset/playrate, muted item, trimmed item
    -- and a looped item.
    r.SetTempoTimeSigMarker(a, -1, 0.0, -1, -1, 120, 4, 4, false)
    r.SetTempoTimeSigMarker(a, -1, 1.0, -1, -1, 90, 4, 4, false)
    local audioA = addAudio(a)
    local midiA = addTrack(a, "Coros")
    local fx = addGuide(midiA)
    local guidA = r.GetTrackGUID(midiA):upper()
    addMidiItem(midiA, 0.20, 1.60, {
        {0.25, 0.55, 60, 96},
        {0.70, 1.10, 64, 90, true},          -- nota silenciada
        {1.20, 1.70, 67, 84},
    })
    addMidiItem(midiA, 0.20, 1.60, {
        {0.25, 0.75, 60, 96},                -- duplicado: mismo inicio/altura
        {1.45, 1.70, 69, 80},
    })
    addMidiItem(midiA, 2.20, 1.20, {
        {2.30, 2.70, 72, 96},
        {2.80, 3.10, 74, 96},
    }, { playrate = 1.5, offset = 0.10 })
    addMidiItem(midiA, 3.40, 0.80, {
        {3.50, 3.90, 91, 96},                -- ítem silenciado
    }, { itemMute = true })
    addMidiItem(midiA, 4.40, 1.20, {
        {4.50, 4.90, 76, 96},
        {5.00, 5.30, 79, 96},                -- queda fuera del ítem recortado
    }, { trim = true })
    local loopItem, loopTake = addMidiItem(midiA, 6.00, 1.00, {
        {6.10, 6.50, 81, 96},
        {6.60, 6.90, 84, 96},
    }, { loop = true })                      -- loop: el ítem dura 2x la fuente
    local rawLoopNotes = select(2, r.MIDI_CountEvts(loopTake))
    r.TrackFX_Show(audioA, 0, 3)
    local sessionA = awaitRoute(a)
    assert(commit(sessionA, guidA) == "", "import must not run on open")
    local first = importGuide(a, midiA, fx, sessionA, guidA)
    compare(midiA, first, "a-import", 9, 1e-8)
    log(("loop: source notes %d, item %.3f..%.3f, loop=1; the guide is not expanded"):format(
        rawLoopNotes, r.GetMediaItemInfo_Value(loopItem, "D_POSITION"),
        r.GetMediaItemInfo_Value(loopItem, "D_POSITION") +
            r.GetMediaItemInfo_Value(loopItem, "D_LENGTH")))

    -- A homonymous track with no notes: import must not write.
    local empty = addTrack(a, "Coros")
    local emptyFx = addGuide(empty)
    local emptyGuid = r.GetTrackGUID(empty):upper()
    addMidiItem(empty, 0.10, 0.50, {})
    local beforeEmpty = published(sessionA, emptyGuid)
    triggerImport(a, empty, emptyFx)
    assert(published(sessionA, emptyGuid) == beforeEmpty, "empty source wrote a commit")
    log("empty source: no commit")

    -- B: another project, same track name, its own session and commit.
    r.Main_OnCommand(41929, 0)
    local b = r.EnumProjects(-1, "")
    assert(b ~= a)
    r.SetTempoTimeSigMarker(b, -1, 0.0, -1, -1, 145, 4, 4, false)
    local audioB = addAudio(b)
    local midiB = addTrack(b, "Coros")
    local fxB = addGuide(midiB)
    local guidB = r.GetTrackGUID(midiB):upper()
    addMidiItem(midiB, 0.30, 1.00, {
        {0.35, 0.70, 81, 90},
        {0.75, 1.10, 83, 90},
    })
    r.TrackFX_Show(audioB, 0, 3)
    local sessionB = awaitRoute(b)
    assert(sessionB ~= sessionA and commit(sessionB, guidA) == "")
    local second = importGuide(b, midiB, fxB, sessionB, guidB)
    compare(midiB, second, "b-import", 2, 1e-8)
    assert(published(sessionA, guidA) == first, "B import touched A")
    log("two projects: A and B keep their own companion rows")
    log("PASS C5 import without Play")
end

run(function()
    local thread = coroutine.create(scenario)
    local ok, err = coroutine.resume(thread)
    if not ok then error(debug.traceback(thread, err)) end
end)
