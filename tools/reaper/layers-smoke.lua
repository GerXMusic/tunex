-- V4 0.2.x (D-422): humo de REAPER con el artefacto descargado (sin instalar).
-- Construye 20 pistas, pone la toma en A/B e instancia TuneX en ambas; el log
-- dice si el VST3 carga desde el artefacto. El visto bueno visual/escucha es V5.

local resource = reaper.GetResourcePath()
local log = io.open(resource .. "/smoke-log.txt", "w")
local function note(text)
  if log then log:write(text .. "\n"); log:flush() end
end

local ok, err = pcall(function()
  local source = "C:\\Users\\GumiPC\\Desktop\\Opencode\\Renders\\Clase A\\1-Original.wav"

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
  end
  note("tracks=" .. tostring(reaper.CountTracks(0)))

  for i = 0, 1 do
    local track = reaper.GetTrack(0, i)
    reaper.SetOnlyTrackSelected(track)
    reaper.InsertMedia(source, 0)
    local fx = reaper.TrackFX_AddByName(track, "TuneX", false, 1)
    local fxName, params = "", -1
    if fx >= 0 then
      local _, n = reaper.TrackFX_GetFXName(track, fx, "")
      fxName = n or ""
      params = reaper.TrackFX_GetNumParams(track, fx)
    end
    note(string.format("track%d fx=%d name=%s params=%d", i + 1, fx, fxName, params))
  end
end)

if ok then
  note("OK")
else
  note("ERROR " .. tostring(err))
end
if log then log:close() end
reaper.Main_OnCommand(40004, 0) -- File: Quit
