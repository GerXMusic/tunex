-- C2 host gate. Run with an alternate, empty REAPER profile using both VST3s.
-- Builds two unsaved projects, never acts on the user's project.
local r = reaper
local root = assert(os.getenv("TUNEX_C2_FIXTURE_DIR"))
local reqDir = assert(os.getenv("TEMP")) .. "/tunex-mcp"
local section = "TuneXMidiGuide.v1"
local report = root .. "/result.txt"
local a, b, audioA, audioB, midiA, duplicateFx, instanceA, instanceB

local function check(value, message)
    if not value then error(message, 2) end
    return value
end

local function write(path, text)
    local out = assert(io.open(path, "wb"))
    out:write(text)
    out:close()
end

local function log(text)
    local out = assert(io.open(report, "ab"))
    out:write(text, "\n")
    out:close()
end

local function read(path)
    local file = io.open(path, "rb")
    if not file then return nil end
    local content = file:read("*a")
    file:close()
    return content
end

local function run(step)
    local ok, err = xpcall(step, debug.traceback)
    if not ok then log("FAIL " .. err) end
end

local function untilReady(description, condition, nextStep, seconds)
    local deadline = r.time_precise() + (seconds or 25)
    local function poll()
        run(function()
            local value = condition()
            if value then
                nextStep(value)
            elseif r.time_precise() < deadline then
                r.defer(poll)
            else
                error("timed out: " .. description)
            end
        end)
    end
    r.defer(poll)
end

local function active()
    return r.EnumProjects(-1, "")
end

local function route(project)
    local address = assert(tostring(project):match("([%x]+)$"))
    return r.GetExtState(section, "route/" .. address:upper())
end

local function track(project)
    local index = r.CountTracks(project)
    r.InsertTrackInProject(project, index, 0)
    local t = assert(r.GetTrack(project, index))
    r.GetSetMediaTrackInfo_String(t, "P_NAME", "Coros", true)
    return t
end

local function audio(project, seconds)
    local t = track(project)
    local item = assert(r.AddMediaItemToTrack(t))
    local take = assert(r.AddTakeToMediaItem(item))
    local source = assert(r.PCM_Source_CreateFromFile(root .. "/test.wav"))
    r.SetMediaItemTake_Source(take, source)
    r.SetMediaItemInfo_Value(item, "D_POSITION", seconds)
    r.SetMediaItemInfo_Value(item, "D_LENGTH", 1.0)
    check(r.TrackFX_AddByName(t, "VST3: TuneX", false, -1) >= 0, "TuneX not scanned")
    return t
end

local function existingInstances()
    local states = {}
    for i = 0, 999 do
        local name = r.EnumerateFiles(reqDir, i)
        if not name then break end
        local id = name:match("^instance_(.+)%.json$")
        if id then states[id] = true end
    end
    return states
end

local function request(instance, command, nextStep)
    local id = r.genGuid():gsub("[{}%-]", "")
    local requestFile = reqDir .. "/request_" .. id .. ".json"
    local result = reqDir .. "/response_" .. id .. ".json"
    local text = ('{"request_id":"%s","target_instance":"%s","command":"%s","panel":"layers"}')
        :format(id, instance, command)
    write(requestFile .. ".tmp", text)
    assert(os.rename(requestFile .. ".tmp", requestFile))
    untilReady("TuneX MCP response for " .. command, function() return read(result) end, function(data)
        os.remove(result)
        check(data:match('"ok"%s*:%s*true'), command .. " failed: " .. data)
        nextStep(data)
    end)
end

local function openTuneX(t, nextStep)
    local old = existingInstances()
    r.TrackFX_Show(t, 0, 3)
    untilReady("TuneX editor via local MCP", function()
        for id in pairs(existingInstances()) do
            if not old[id] then
                local data = read(reqDir .. "/instance_" .. id .. ".json")
                if data and data:match('"project_loaded"%s*:%s*true') then return id end
            end
        end
    end, function(id)
        request(id, "show_rail_panel", function() nextStep(id) end)
    end, 75)
end

local function visiblePresence(instance, label, nextStep)
    local deadline = r.time_precise() + 20
    local function query()
        request(instance, "guide_debug", function(data)
            local shown = data:match('"companion_presence_text"%s*:%s*"([^"]*)"')
            if shown == label then
                check(data:match('"guide_count"%s*:%s*0'), "empty presence created a stored guide")
                log("panel=" .. (shown == "" and "(empty)" or shown) .. " guide_count=0")
                nextStep()
            elseif shown == nil then
                error("guide_debug did not report the real panel label: " .. data)
            else
                check(r.time_precise() < deadline,
                    ("expected panel %q but got %q"):format(label, shown))
                local retry = r.time_precise() + 0.3
                untilReady("next panel sample", function() return r.time_precise() >= retry end, query, 2)
            end
        end)
    end
    query()
end

run(function()
    check(r.GetResourcePath():lower():find("c2-midi-guide", 1, true), "requires isolated C2 profile")
    a = active()
    check(r.CountTracks(a) == 0 and r.CountMediaItems(a) == 0, "A is not a fresh project")
    local count = 48000
    local header = string.pack("<c4I4c4c4I4I2I2I4I4I2I2c4I4", "RIFF", 36 + count * 2,
        "WAVE", "fmt ", 16, 1, 1, 48000, 96000, 2, 16, "data", count * 2)
    local samples = {}
    for i = 1, count do
        samples[i] = string.pack("<i2", math.floor(4000 * math.sin(i * 2 * math.pi * 196 / count)))
    end
    write(root .. "/test.wav", header .. table.concat(samples))
    audioA = audio(a, 0)
    midiA = track(a)
    check(r.TrackFX_AddByName(midiA, "VST3: TuneX MIDI Guide", false, -1) >= 0, "MIDI Guide not scanned")
    duplicateFx = r.TrackFX_AddByName(midiA, "VST3: TuneX MIDI Guide", false, -1)
    log("duplicate MIDI Guide: " .. (duplicateFx >= 0 and "allowed by host" or "rejected by host"))
    openTuneX(audioA, function(id)
        instanceA = id
        untilReady("A route", function() return route(a) ~= "" end, function()
            local aRoute = route(a)
            local guid = r.GetTrackGUID(midiA):upper()
            local key = "presence/" .. aRoute .. "/" .. guid
            untilReady("A source heartbeat", function()
                local value = r.GetExtState(section, key)
                return value ~= "" and value
            end, function(presence)
                local label = assert(presence:match('"label"%s*:%s*"([^"]*)"'))
                check(label:match("^Coros [12]$"), "unexpected provisional name")
                log("A session=" .. aRoute .. " guid=" .. guid .. " provisional=" .. label)
                if duplicateFx >= 0 then
                    r.TrackFX_Delete(midiA, duplicateFx)
                    label = "Coros 1"
                end
                visiblePresence(instanceA, "TuneX MIDI Guide: " .. label, function()
                    r.Main_OnCommand(41929, 0)
                    b = active()
                    check(b ~= a, "B is not a different project")
                    audioB = audio(b, 2)
                    local midiB = track(b)
                    openTuneX(audioB, function(other)
                        instanceB = other
                        untilReady("B route", function() return route(b) ~= "" end, function()
                            check(route(b) ~= aRoute, "A and B share a route")
                            check(r.GetExtState(section, "presence/" .. route(b) .. "/" .. guid) == "",
                                "A heartbeat in B")
                            visiblePresence(instanceB, "", function()
                                check(r.TrackFX_AddByName(midiB, "VST3: TuneX MIDI Guide", false, -1) >= 0,
                                    "B MIDI Guide insert failed")
                                visiblePresence(instanceB, "TuneX MIDI Guide: Coros 1", function()
                                    r.TrackFX_Delete(midiB, 0)
                                    visiblePresence(instanceB, "", function()
                                        r.TrackFX_Show(audioA, 0, 2) -- close A's floating editor if retained
                                        r.SelectProjectInstance(a)
                                        openTuneX(audioA, function(reopenedA)
                                            check(route(a) == aRoute and route(b) ~= aRoute,
                                                "tab swap changed owner")
                                            visiblePresence(reopenedA, "TuneX MIDI Guide: Coros 1", function()
                                                log("PASS C2 host presence")
                                            end)
                                        end)
                                    end)
                                end)
                            end)
                        end)
                    end)
                end)
            end)
        end)
    end)
end)
