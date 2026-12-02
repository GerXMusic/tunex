# V3 0.2.x (D-421): crea el fixture de Capas en un perfil REAPER sembrado y
# aislado, espera a que el script de arranque guarde el .rpp y cierra SOLO la
# instancia que lanza este script. No toca el REAPER del usuario.

$ErrorActionPreference = 'Stop'
$repo = 'C:\Users\GumiPC\Desktop\Opencode\tunex-d309'
$root = Join-Path $env:TEMP 'opencode\reaper-layers-fixture'
$profile = Join-Path $root 'profile'
$out = Join-Path $root 'layers-fixture.rpp'
$reaper = 'C:\Program Files\REAPER (x64)\reaper.exe'

if (Test-Path $root) { Remove-Item $root -Recurse -Force }
New-Item -ItemType Directory -Path $profile -Force | Out-Null

. (Join-Path $repo 'tools\reaper\new-reaper-profile.ps1')
$ini = New-ReaperTestProfile -Path $profile -VstPaths @(
    (Join-Path $repo 'build-dml\PitchNetPlugin_artefacts\Release\VST3')
) -AudioMode 4 -ForgetVst 'TuneX','TuneX_MIDI_Guide'

$scripts = Join-Path $profile 'Scripts'
New-Item -ItemType Directory -Path $scripts -Force | Out-Null
Copy-Item (Join-Path $repo 'tools\reaper\layers-fixture.lua') `
    (Join-Path $scripts '__startup.lua') -Force

$process = Start-Process -FilePath $reaper -ArgumentList @(
    '-newinst', '-nosplash', '-cfgfile', ('"' + $ini + '"')
) -PassThru

$deadline = (Get-Date).AddSeconds(90)
while ((Get-Date) -lt $deadline) {
    if ((Test-Path $out) -and ((Get-Item $out).Length -gt 1000)) { break }
    Start-Sleep -Milliseconds 500
}

if (-not $process.HasExited) {
    # The startup script quits REAPER after saving; if it did not, close only
    # the instance this script launched.
    $process.CloseMainWindow() | Out-Null
    Start-Sleep -Seconds 3
    if (-not $process.HasExited) { $process.Kill() }
}

if (-not (Test-Path $out)) {
    throw "El fixture no se guardo: $out"
}

$text = Get-Content $out -Raw
$tracks = ([regex]::Matches($text, '<TRACK\n')).Count
$homonyms = ([regex]::Matches($text, 'NAME "Doble"')).Count
"fixture=$out"
"bytes=$((Get-Item $out).Length) tracks=$tracks homonyms=$homonyms"
