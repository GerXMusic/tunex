<#
.SYNOPSIS
    Unica puerta para abrir una instancia REAPER DE PRUEBA (D-445).

.DESCRIPTION
    Crea un perfil aislado y sembrado (new-reaper-profile.ps1), copia el
    proyecto con sus medios, comprueba ANTES de arrancar que todos los FILE del
    .rpp existen (asi no aparece «Replace missing file»), arranca REAPER con
    audio dummy, espera a que el proceso cargue el TuneX del artefacto, verifica
    su SHA y espera el PING del puente MCP en el perfil. Devuelve un JSON con
    el instance_id para dirigir el MCP y, salvo -KeepOpen, cierra la instancia
    al terminar (tambien si falla).

    No enlaza UserPlugins (ReaPack/SWS): sin ellos no hay «Manage repositories»
    ni drivers de superficie. El fixture por defecto (editor-fixture.rpp) no
    lleva Melodyne ni SynthV, asi que no hay dialogos de terceros.

.PARAMETER BundleDir
    Carpeta VST3 del artefacto a probar (contiene TuneX.vst3).

.PARAMETER Project
    Proyecto .rpp a abrir. Si se omite se usa tools\reaper\editor-fixture.rpp.

.PARAMETER MediaSource
    Archivos/carpetas de medios a copiar en <Root>\Media cuando el proyecto los
    referencia por ruta relativa. Por defecto: Renders\Clase A\1-Original.wav.

.PARAMETER KeepOpen
    Deja la instancia abierta al terminar el script (para una pasada visual).
    Sin este switch la instancia se cierra siempre.

.EXAMPLE
    powershell -File tools\reaper\start-reaper-test.ps1 `
        -BundleDir "$env:TEMP\opencode\tunex-nube\extraido\VST3" -KeepOpen
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$BundleDir,
    [string]$Project,
    [string]$Root = "$env:TEMP\opencode\reaper-test",
    [string[]]$MediaSource = @(),
    [string]$ExpectSha = '',
    [string]$ExpectGuideSha = '',
    [string]$Require = 'TuneX,TuneXMidiGuide',
    [switch]$KeepOpen,
    [switch]$Mac,
    [int]$TimeoutSeconds = 150
)

$ErrorActionPreference = 'Stop'

# --- ruta macOS: delega en el arnes POSIX, que siembra el perfil desde
# ~/Library/Application Support/REAPER, aisla TuneX con TUNEX_CONFIG_DIR y
# comprueba los dos modulos con vmmap/lsof. Ver start-reaper-test-macos.sh.
if ($Mac -or ($PSVersionTable.PSVersion.Major -ge 6 -and $IsMacOS)) {
    $script = Join-Path $PSScriptRoot 'start-reaper-test-macos.sh'
    if (-not (Test-Path -LiteralPath $script)) {
        throw "No encuentro el arnes macOS: $script"
    }
    $cliArgs = @('--bundle-dir', $BundleDir)
    if ($Project) { $cliArgs += @('--project', $Project) }
    if ($PSBoundParameters.ContainsKey('Root')) { $cliArgs += @('--root', $Root) }
    foreach ($item in $MediaSource) { $cliArgs += @('--media', $item) }
    if ($ExpectSha) { $cliArgs += @('--expect-sha', $ExpectSha) }
    if ($ExpectGuideSha) { $cliArgs += @('--expect-guide-sha', $ExpectGuideSha) }
    if ($Require) { $cliArgs += @('--require', $Require) }
    if ($KeepOpen) { $cliArgs += '--keep-open' }
    $cliArgs += @('--timeout', [string]$TimeoutSeconds)
    & bash $script @cliArgs
    exit $LASTEXITCODE
}
$workspace = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))  # Desktop\Opencode
$reaper = 'C:\Program Files\REAPER (x64)\reaper.exe'
$fixture = Join-Path $PSScriptRoot 'editor-fixture.rpp'
$profile = Join-Path $Root 'profile'

if (-not (Test-Path -LiteralPath $BundleDir)) {
    throw "BundleDir no existe: $BundleDir"
}
$BundleDir = (Resolve-Path -LiteralPath $BundleDir).Path
if (-not (Test-Path -LiteralPath $reaper)) {
    throw "No encuentro REAPER en $reaper"
}

if ($Project) {
    $Project = (Resolve-Path -LiteralPath $Project).Path
} else {
    $Project = $fixture
}

if (Test-Path -LiteralPath $Root) { Remove-Item -LiteralPath $Root -Recurse -Force }
New-Item -ItemType Directory -Path $Root -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $Root 'Media') -Force | Out-Null

# --- copia del proyecto y de los medios, sin tocar el original -----------------
$projectCopy = Join-Path $Root (Split-Path -Leaf $Project)
$sourceHash = (Get-FileHash -LiteralPath $Project -Algorithm SHA256).Hash
Copy-Item -LiteralPath $Project -Destination $projectCopy -Force

if ($MediaSource.Count -eq 0) {
    $MediaSource = @(Join-Path $workspace 'Renders\Clase A\1-Original.wav')
}
$mediaDest = Join-Path $Root 'Media'
foreach ($item in $MediaSource) {
    if (-not (Test-Path -LiteralPath $item)) { continue }
    if (Test-Path -LiteralPath $item -PathType Container) {
        Copy-Item (Join-Path $item '*') $mediaDest -Recurse -Force
    } else {
        Copy-Item -LiteralPath $item -Destination $mediaDest -Force
    }
}

# --- preflight: todo FILE del .rpp tiene que existir antes de abrir nada ------
$projectDir = Split-Path -Parent $projectCopy
$missing = New-Object System.Collections.Generic.List[string]
foreach ($line in Get-Content -LiteralPath $projectCopy -Encoding utf8) {
    if ($line -match '^\s*FILE\s+"([^"]+)"') {
        $ref = $matches[1]
        $candidate = if ([System.IO.Path]::IsPathRooted($ref)) { $ref } else { Join-Path $projectDir $ref }
        if (-not (Test-Path -LiteralPath $candidate)) { $missing.Add($candidate) }
    }
}
if ($missing.Count -gt 0) {
    $detail = $missing -join "`n  "
    throw ("Medios ausentes; no arranco para no dejar el dialogo 'Replace missing file':`n  " + $detail)
}

# --- perfil sembrado ----------------------------------------------------------
. (Join-Path $PSScriptRoot 'new-reaper-profile.ps1')
$ini = New-ReaperTestProfile -Path $profile -VstPaths @($BundleDir) `
    -AudioMode 4 -ForgetVst 'TuneX','TuneX_MIDI_Guide'
Set-ReaperIniValue -Path $ini -Section 'REAPER' -Key 'vstpath64' -Value $BundleDir

$bridgeDir = Join-Path $profile 'mcp_bridge'
New-Item -ItemType Directory -Path $bridgeDir -Force | Out-Null

# Scripts propio del perfil, con SOLO el puente. No se copia __startup.lua: los
# scripts del usuario (GridBox, ReaPack UE...) abren modales por extensiones que
# el perfil no carga y bloquean el arranque antes del puente.
$profileScripts = Join-Path $profile 'Scripts'
New-Item -ItemType Directory -Path $profileScripts -Force | Out-Null
$bridgeSource = Join-Path $env:APPDATA 'REAPER\Scripts\pitchcore_mcp_bridge.lua'
if (-not (Test-Path -LiteralPath $bridgeSource)) {
    $bridgeSource = Join-Path $workspace 'Pitchcore\tools\pitchcore_mcp_bridge.lua'
}
if (-not (Test-Path -LiteralPath $bridgeSource)) {
    throw ("No encuentro el puente. Instalalo con: " +
        "python Pitchcore\tools\reaper_mcp.py --install-bridge")
}
$bridgeScript = Join-Path $profileScripts 'pitchcore_mcp_bridge.lua'
Copy-Item -LiteralPath $bridgeSource -Destination $bridgeScript -Force
Remove-Item -LiteralPath (Join-Path $profileScripts '__startup.lua') -Force -ErrorAction SilentlyContinue

# --- arranque -----------------------------------------------------------------
$proc = Start-Process -FilePath $reaper -ArgumentList @(
    '-newinst', '-nosplash', '-cfgfile', ('"' + $ini + '"'),
    ('"' + $projectCopy + '"'), ('"' + $bridgeScript + '"')
) -PassThru

$result = [ordered]@{
    Pid          = $proc.Id
    Ini          = $ini
    ProjectCopy  = $projectCopy
    SourceSha256 = $sourceHash
    ModulePath   = ''
    ModuleSha256 = ''
    ExpectSha    = $ExpectSha
    InstanceId   = ''
    BridgePing   = $false
}

function Get-TestModule {
    param($Process)
    try {
        # OJO: Process.Modules cachea la lista en el objeto. El objeto de
        # Start-Process se enumeraria antes de cargar TuneX y quedaria vacio
        # para siempre; hay que pedir un Process nuevo en cada intento.
        $fresh = Get-Process -Id $Process.Id -ErrorAction Stop
        return ($fresh.Modules | Where-Object { $_.FileName -like '*TuneX.vst3' } | Select-Object -First 1)
    } catch { return $null }
}

function Invoke-TestBridgePing {
    param([string]$BridgeDir, [int]$TimeoutMs = 20000)
    $token = (Get-Date).Ticks.ToString('D19')
    $req = Join-Path $BridgeDir "p$token.req"
    $resp = Join-Path $BridgeDir "p$token.resp"
    [System.IO.File]::WriteAllText($req, "PING `n", (New-Object System.Text.UTF8Encoding($false)))
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 120
        if (Test-Path -LiteralPath $resp) {
            $text = Get-Content -LiteralPath $resp -Raw -Encoding utf8
            Remove-Item -LiteralPath $resp -Force -ErrorAction SilentlyContinue
            if ($text -and $text.TrimStart().StartsWith('OK')) { return $true }
        }
    }
    Remove-Item -LiteralPath $req -Force -ErrorAction SilentlyContinue
    return $false
}

function Close-TestInstance {
    param($Process)
    if (-not $Process) { return }
    try {
        if ($Process.HasExited) { return }
        [void]$Process.CloseMainWindow()
        if (-not $Process.WaitForExit(8000)) {
            Stop-Process -Id $Process.Id -Force -ErrorAction SilentlyContinue
            [void]$Process.WaitForExit(5000)
        }
    } catch { }
}

$ok = $false
try {
    # 1) modulo TuneX cargado + SHA esperado
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    $module = $null
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 700
        if ($proc.HasExited) { throw "REAPER salio antes de cargar TuneX (exit $($proc.ExitCode))." }
        $module = Get-TestModule -Process $proc
        if ($module) { break }
    }
    if (-not $module) { throw "TuneX no aparecio en el proceso en $TimeoutSeconds s." }
    $result.ModulePath = $module.FileName
    $result.ModuleSha256 = (Get-FileHash -LiteralPath $module.FileName -Algorithm SHA256).Hash
    if (-not $ExpectSha) {
        $inner = Join-Path $BundleDir 'TuneX.vst3\Contents\x86_64-win\TuneX.vst3'
        if (Test-Path -LiteralPath $inner) {
            $ExpectSha = (Get-FileHash -LiteralPath $inner -Algorithm SHA256).Hash
            $result.ExpectSha = $ExpectSha
        }
    }
    if ($ExpectSha -and ($result.ModuleSha256 -ne $ExpectSha)) {
        $loaded = $result.ModuleSha256
        throw ("REAPER cargo OTRO TuneX (SHA $loaded); se esperaba $ExpectSha. " + "El bundle no es el que se esta probando; aborto.")
    }

    # 2) PID para que el MCP pueda cerrar esta instancia si hiciera falta
    $owner = @{ pid = $proc.Id } | ConvertTo-Json -Compress
    Set-Content -LiteralPath (Join-Path $bridgeDir 'owner.json') -Value $owner -Encoding ascii

    # 3) el puente MCP tiene que responder en ESTE perfil
    if (-not (Invoke-TestBridgePing -BridgeDir $bridgeDir -TimeoutMs 25000)) {
        throw "El puente MCP no respondio en $bridgeDir (revisa Scripts\\__startup.lua)."
    }
    $result.BridgePing = $true

    # 4) id con el que el MCP dirige esta instancia
    $registry = Join-Path $env:APPDATA 'REAPER\mcp_bridge\registry'
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline -and -not $result.InstanceId) {
        Start-Sleep -Milliseconds 200
        foreach ($file in Get-ChildItem -LiteralPath $registry -Filter *.json -ErrorAction SilentlyContinue) {
            try {
                $entry = Get-Content -LiteralPath $file.FullName -Raw -Encoding utf8 | ConvertFrom-Json
                if ($entry.resource_path -and ($entry.resource_path.TrimEnd('\') -ieq $profile.TrimEnd('\'))) {
                    $result.InstanceId = $entry.id
                    break
                }
            } catch { }
        }
    }
    if (-not $result.InstanceId) {
        throw "El puente responde pero no publico su identidad en $registry."
    }

    $ok = $true
} finally {
    if ($ok -and -not $KeepOpen) {
        Close-TestInstance -Process $proc
    } elseif (-not $ok) {
        Close-TestInstance -Process $proc
    }
    $result | ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $Root 'launch.json') -Encoding utf8
    if (-not $KeepOpen -and $result.InstanceId) {
        $registryFile = Join-Path $env:APPDATA "REAPER\mcp_bridge\registry\$($result.InstanceId).json"
        Remove-Item -LiteralPath $registryFile -Force -ErrorAction SilentlyContinue
    }
}

Get-Content -LiteralPath (Join-Path $Root 'launch.json')
