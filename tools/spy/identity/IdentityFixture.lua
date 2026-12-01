-- TuneX - Copyright (C) 2026 Keinoaza
-- AGPL-3.0. C1 identity test. Run only in a fresh, isolated REAPER profile.

local r = reaper
local root = assert(os.getenv("TUNEX_C1_FIXTURE_DIR"))
local copy = os.getenv("TUNEX_C1_FIXTURE_COPY") == "1"
local fxName = os.getenv("TUNEX_C1_FIXTURE_FX") or "VST3: TuneX Identity Probe"
local sourceFxName = os.getenv("TUNEX_C1_FIXTURE_SOURCE_FX") or "VST3: TuneX Identity Emitter"
local fixture = root .. "/B.rpp"
local wav = root .. "/probe.wav"
local scopeSection = "TuneXC1Fixture"

local function log(message)
    local f = assert(io.open(root .. (copy and "/copy.txt" or "/fixture.txt"), "a"))
    f:write(message, "\n")
    f:close()
end

local function run(operation)
    local ok, err = xpcall(operation, debug.traceback)
    if not ok then
        log("FAIL " .. err)
    end
end

local function deferFor(seconds, operation)
    local due = r.time_precise() + seconds
    local function poll()
        if r.time_precise() < due then
            r.defer(poll)
        else
            run(operation)
        end
    end
    r.defer(poll)
end

local function active()
    return r.EnumProjects(-1, "")
end

local function marker(project)
    local _, value = r.GetProjExtState(project, "TuneXC1Probe", "project")
    return value
end

local function describe(project, stage)
    for i = 0, r.CountTracks(project) - 1 do
        local track = r.GetTrack(project, i)
        local _, name = r.GetTrackName(track)
        log(("%s marker=%s project=%s active=%s track=%s guid=%s name=%s fx=%d input_fx=%d")
            :format(stage, marker(project), tostring(project), tostring(active()),
                    tostring(track), r.GetTrackGUID(track), name, r.TrackFX_GetCount(track),
                    r.TrackFX_GetRecCount(track)))
    end
end

local function newTrack(project)
    local index = r.CountTracks(project)
    r.InsertTrackInProject(project, index, 0)
    local track = assert(r.GetTrack(project, index))
    r.GetSetMediaTrackInfo_String(track, "P_NAME", "Coros", true)
    return track
end

local function addAudio(track)
    local item = assert(r.AddMediaItemToTrack(track))
    local take = assert(r.AddTakeToMediaItem(item))
    r.SetMediaItemTake_Source(take, assert(r.PCM_Source_CreateFromFile(wav)))
    r.SetMediaItemInfo_Value(item, "D_LENGTH", 0.2)
end

local function addProbe(track, inputFx)
    local name = inputFx and sourceFxName or fxName
    local index = r.TrackFX_AddByName(track, name, inputFx, -1)
    assert(index >= 0, name .. " was not scanned")
    if inputFx then
        index = index | 0x1000000
    end
    log(("insert track_guid=%s fx_guid=%s input=%s"):format(
        r.GetTrackGUID(track), r.TrackFX_GetFXGUID(track, index), tostring(inputFx)))
end

local function setup(project, name)
    assert(r.CountTracks(project) == 0 and r.CountMediaItems(project) == 0,
           "expected an empty tab")
    r.SetProjExtState(project, "TuneXC1Probe", "project", name)
    -- Deliberately the same persisted project ID: live routing must still
    -- distinguish both tabs, as it must for copies of a saved .rpp.
    r.SetProjExtState(project, "TuneX", "project_guid", "{C1-SAME-ARCHIVED-ID}")
    local audioTrack = newTrack(project)
    addAudio(audioTrack)
    addProbe(audioTrack, false)
    local midiTrack = newTrack(project)
    r.GetSetMediaTrackInfo_String(midiTrack, "P_EXT:TuneXC1Source", "1", true)
    -- This VST3 has its own non-ARA class; REAPER can bind ARA even in input FX
    -- if the plug-in advertises it.
    addProbe(midiTrack, true)
    r.UpdateArrange()
end

run(function()
    log("host=" .. r.GetAppVersion() .. " resource=" .. r.GetResourcePath())
    if copy then
        assert(marker(active()) == "B", "the stored B fixture was not opened")
        assert(not r.HasExtState(scopeSection, "fixture-process"),
               "volatile publication was visible from another host process")
        describe(active(), "copy")
        return
    end

    local audio = assert(io.open(wav, "wb"))
    local samples = 9600
    local header = string.pack("<c4I4c4c4I4I2I2I4I4I2I2c4I4", "RIFF",
        36 + samples * 2, "WAVE", "fmt ", 16, 1, 1, 48000, 96000, 2, 16, "data", samples * 2)
    audio:write(header, ("\0"):rep(samples * 2))
    audio:close()

    local a = active()
    setup(a, "A")
    r.SetExtState(scopeSection, "fixture-process", "A process", false)
    r.SetExtState(scopeSection, tostring(a), "A delivery", false)
    describe(a, "A-unsaved")
    deferFor(0.8, function()
        r.Main_OnCommand(41929, 0) -- New project tab, ignore default template
        local b = active()
        assert(b ~= a, "B must be a different tab")
        setup(b, "B")
        assert(r.GetExtState(scopeSection, tostring(a)) == "A delivery")
        assert(not r.HasExtState(scopeSection, tostring(b)), "A delivery visible under B")
        assert(not r.ValidatePtr2(b, r.GetTrack(a, 0), "MediaTrack*"), "A track belongs to B")
        describe(a, "B-active")
        describe(b, "B-active")
        deferFor(0.8, function()
            r.SelectProjectInstance(a)
            describe(a, "A-active")
            describe(b, "A-active")
            deferFor(0.8, function()
                r.SelectProjectInstance(b)
                r.Main_SaveProjectEx(b, fixture, 0)
                -- Main_SaveProjectEx writes the copy without naming the open
                -- tab. Load the saved file in B before testing a clean close.
                r.Main_openProject("noprompt:" .. fixture)
                local saved = active()
                assert(saved ~= a and marker(saved) == "B" and r.IsProjectDirty(saved) == 0,
                       "saved B did not open cleanly")
                r.Main_OnCommand(40860, 0) -- Close current project tab
                assert(active() == a and r.EnumProjects(1, "") == nil, "failed to close B")
                describe(a, "B-closed")
                deferFor(0.8, function()
                    r.Main_OnCommand(41929, 0)
                    r.Main_openProject("noprompt:" .. fixture)
                    local reopened = active()
                    assert(reopened ~= a and marker(reopened) == "B", "wrong tab reopened")
                    describe(a, "B-reopened")
                    describe(reopened, "B-reopened")
                    log("fixture-done")
                end)
            end)
        end)
    end)
end)
