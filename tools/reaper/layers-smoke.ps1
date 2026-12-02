# V4 0.2.x (D-422): humo REAPER del artefacto descargado, sin instalarlo.
# Perfil sembrado y aislado, ruta VST solo al artefacto de la nube, fixture de
# 20 pistas copiado al resource path y arranque que escribe smoke-log.txt.
# Cierra solo la instancia que lanza este script.

$ErrorActionPreference = 'Stop'
$repo = 'C:\Users\GumiPC\Desktop\Opencode\tunex-d309'
$root = Join-Path $env:TEMP 'opencode\reaper-layers-smoke'
$profile = Join-Path $root 'profile'
$bundleDir = Join-Path $env:TEMP 'opencode\tunex-nube\extraido'
$fixture = Join-Path $root 'layers-fixture.rpp'
$reaper = 'C:\Program Files\REAPER (x64)\reaper.exe'

if (Test-Path $root) { Remove-Item $root -Recurse -Force }
New-Item -ItemType Directory -Path $profile -Force | Out-Null

. (Join-Path $repo 'tools\reaper\new-reaper-profile.ps1')
$ini = New-ReaperTestProfile -Path $profile -VstPaths @($bundleDir) `
    -AudioMode 4 -ForgetVst 'TuneX','TuneX_MIDI_Guide'

# Only the downloaded artifact: no installed TuneX can win the scan.
Set-ReaperIniValue -Path $ini -Section 'REAPER' -Key 'vstpath64' -Value $bundleDir

Copy-Item (Join-Path $repo 'tools\reaper\layers-fixture.rpp') $fixture -Force
$scripts = Join-Path $profile 'Scripts'
New-Item -ItemType Directory -Path $scripts -Force | Out-Null
Copy-Item (Join-Path $repo 'tools\reaper\layers-smoke.lua') `
    (Join-Path $scripts '__startup.lua') -Force

$process = Start-Process -FilePath $reaper -ArgumentList @(
    '-newinst', '-nosplash', '-cfgfile', ('"' + $ini + '"')
) -PassThru

$log = Join-Path $profile 'smoke-log.txt'
$deadline = (Get-Date).AddSeconds(120)
while ((Get-Date) -lt $deadline) {
    if (Test-Path $log) { break }
    Start-Sleep -Milliseconds 500
}

if (-not $process.HasExited) {
    $process.CloseMainWindow() | Out-Null
    Start-Sleep -Seconds 3
    if (-not $process.HasExited) { $process.Kill() }
}

if (-not (Test-Path $log)) { throw "Sin smoke-log: $log" }
Get-Content $log
