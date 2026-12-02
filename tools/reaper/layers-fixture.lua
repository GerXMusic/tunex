-- V3 0.2.x (D-421): fixture for the Layers drawer.
-- Builds 20 tracks: A/B with the take, two homonymous "Doble" names, the
-- harmony tracks and filler, and saves the project in the test profile.
-- It runs once from __startup.lua in an isolated seeded profile and quits.

local function build()
  if reaper.GetExtState("tunex_layers_fixture", "done") == "1" then
    return
  end

  local log = io.open(reaper.GetResourcePath() .. "/fixture-log.txt", "w")
  local function note(text)
    if log then log:write(text .. "\n"); log:flush() end
  end

  local ok, err = pcall(function()
  local source = "C:\\Users\\GumiPC\\Desktop\\Opencode\\Renders\\Clase A\\1-Original.wav"
  local out = reaper.GetResourcePath() .. "/layers-fixture.rpp"

  note("remove tracks")
  while reaper.CountTracks(0) > 0 do
    reaper.DeleteTrack(reaper.GetTrack(0, 0))
  end

  local names = {
    "Voz A", "Voz B", "Doble", "Doble",
    "Armonia 1", "Armonia 2", "Armonia 3", "Armonia 4",
    "Pista 5", "Pista 6", "Pista 7", "Pista 8", "Pista 9", "Pista 10",
    "Pista 11", "Pista 12", "Pista 13", "Pista 14", "Pista 15", "Pista 16"
  }

  for i, name in ipairs(names) do
    reaper.InsertTrackAtIndex(i - 1, true)
    local track = reaper.GetTrack(0, i - 1)
    reaper.GetSetMediaTrackInfo_String(track, "P_NAME", name, true)

    if i <= 2 then
      reaper.SetOnlyTrackSelected(track)
      note("insert media " .. i)
      reaper.InsertMedia(source, 0)
      local item = reaper.GetTrackMediaItem(track, 0)
      if item then
        reaper.SetMediaItemInfo_Value(item, "D_POSITION", 0.0)
        reaper.SetMediaItemInfo_Value(item, "D_LENGTH", 8.0)
      end
      note("add fx " .. i)
      reaper.TrackFX_AddByName(track, "TuneX", false, 1)
    end
  end

  reaper.SetOnlyTrackSelected(reaper.GetTrack(0, 0))
  note("save " .. out)
  reaper.Main_SaveProjectEx(0, out, 0)
  end)

  if ok then
    note("OK")
    reaper.SetExtState("tunex_layers_fixture", "done", "1", false)
  else
    note("ERROR " .. tostring(err))
  end
  if log then log:close() end
  reaper.Main_OnCommand(40004, 0) -- File: Quit
end

build()
