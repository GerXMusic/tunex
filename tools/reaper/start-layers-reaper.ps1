# V3 0.2.x (D-421): arranca una instancia REAPER aislada y sembrada para el
# fixture de Capas. Copia el puente MCP del usuario (solo Scripts, dentro del
# perfil) para poder construir el proyecto desde el agente. No toca el REAPER
# del usuario; la instancia se cierra al terminar.

$ErrorActionPreference = 'Stop'
$repo = 'C:\Users\GumiPC\Desktop\Opencode\tunex-d309'
$root = Join-Path $env:TEMP 'opencode\reaper-layers-fixture'
$profile = Join-Path $root 'profile'
$reaper = 'C:\Program Files\REAPER (x64)\reaper.exe'

if (Test-Path $root) { Remove-Item $root -Recurse -Force }
New-Item -ItemType Directory -Path $profile -Force | Out-Null

. (Join-Path $repo 'tools\reaper\new-reaper-profile.ps1')
$ini = New-ReaperTestProfile -Path $profile -VstPaths @(
    (Join-Path $repo 'build-dml\PitchNetPlugin_artefacts\Release\VST3')
) -AudioMode 4 -ForgetVst 'TuneX','TuneX_MIDI_Guide'

$scripts = Join-Path $profile 'Scripts'
New-Item -ItemType Directory -Path $scripts -Force | Out-Null
Copy-Item (Join-Path $env:APPDATA 'REAPER\Scripts\__startup.lua') $scripts -Force
Copy-Item (Join-Path $env:APPDATA 'REAPER\Scripts\pitchcore_mcp_bridge.lua') `
    $scripts -Force

$process = Start-Process -FilePath $reaper -ArgumentList @(
    '-newinst', '-nosplash', '-cfgfile', ('"' + $ini + '"')
) -PassThru
Start-Sleep -Seconds 6
Set-Content -Path (Join-Path $root 'pid.txt') -Value $process.Id
"pid=$($process.Id) profile=$profile"
