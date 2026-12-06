<#
Crea un perfil aislado de REAPER para las pruebas, sembrado desde la
instalacion del usuario (%APPDATA%\REAPER): licencia, ajustes, tema, atajos y
cache de plugins. Asi la instancia de prueba arranca registrada (nunca en
evaluacion) y se comporta como el REAPER del usuario, pero:

  - escribe solo dentro del perfil (el resource path es la carpeta del .ini);
  - enlaza (junction) las subcarpetas de recursos del usuario: Effects (JSFX),
    ColorThemes, Data, presets, FXChains, KeyMaps, OSC, sentidos de nombre MIDI,
    MouseMaps, LangPack, ReaImGui y plantillas; sin ellas el proyecto pierde sus
    JS y el tema;
  - NO enlaza Scripts por defecto: con Scripts llega tambien __startup.lua, y
    GridBox / adaptive grid piden js_ReaScriptAPI, abren un modal y bloquean el
    resto del arranque (incluido el puente MCP). El lanzador siembra una carpeta
    Scripts real con solo el puente. -LinkScripts lo enlaza si un arnes lo
    necesita;
  - NO enlaza UserPlugins (ReaPack, SWS, drivers csurf) ni reaper-extstate.ini:
    ReaPack sin su estado abre «Manage repositories» encima del proyecto y no
    hace falta para nada (REAPER ejecuta Scripts\__startup.lua nativamente);
  - NO enlaza mcp_bridge: cada instancia escucha en su propio
    <resource>\mcp_bridge y publica su identidad en el registro compartido
    (%APPDATA%\REAPER\mcp_bridge\registry). Enlazarlo hacia el del usuario
    hace que dos REAPER compitan por los mismos .req/.resp (D-445);
  - quita las superficies de control (csurf_*) para no pelear por el puerto;
  - aplica los overrides de la prueba (rutas VST3, audio dummy).

Uso desde un arnes:

    . "$repo\tools\reaper\new-reaper-profile.ps1"
    $ini = New-ReaperTestProfile -Path $profile -VstPaths $paths -AudioMode 4 `
        -ForgetVst 'TuneX','TuneX_MIDI_Guide'
    Start-Process reaper.exe -ArgumentList @('-newinst','-nosplash','-cfgfile', ('"'+$ini+'"'))
#>

function Set-ReaperIniValue {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Path,
        [Parameter(Mandatory)][string]$Section,
        [Parameter(Mandatory)][string]$Key,
        [Parameter(Mandatory)][string]$Value
    )
    $lines = @(if (Test-Path -LiteralPath $Path) { Get-Content -LiteralPath $Path -Encoding ascii })
    $out = New-Object System.Collections.Generic.List[string]
    $inSection = $false
    $sectionSeen = $false
    $keyDone = $false
    $keyPattern = '^\s*' + [regex]::Escape($Key) + '\s*='
    foreach ($line in $lines) {
        if ($line -match '^\s*\[(.+)\]\s*$') {
            if ($inSection -and -not $keyDone) { $out.Add("$Key=$Value"); $keyDone = $true }
            $inSection = ($matches[1] -ieq $Section)
            if ($inSection) { $sectionSeen = $true }
            $out.Add($line)
            continue
        }
        if ($inSection -and $line -match $keyPattern) {
            if (-not $keyDone) { $out.Add("$Key=$Value"); $keyDone = $true }
            continue
        }
        $out.Add($line)
    }
    if ($inSection -and -not $keyDone) { $out.Add("$Key=$Value"); $keyDone = $true }
    if (-not $sectionSeen) { $out.Add("[$Section]"); $out.Add("$Key=$Value") }
    Set-Content -LiteralPath $Path -Value $out -Encoding ascii
}

function Remove-ReaperIniKeys {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Path,
        [Parameter(Mandatory)][string[]]$Key
    )
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $pattern = '^\s*(' + (($Key | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')\s*='
    $lines = @(Get-Content -LiteralPath $Path -Encoding ascii | Where-Object { $_ -notmatch $pattern })
    Set-Content -LiteralPath $Path -Value $lines -Encoding ascii
}

function New-ReaperTestProfile {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$Path,
        [string[]]$VstPaths,
        [int]$AudioMode = 4,
        [int]$DummySampleRate = 48000,
        [int]$DummyBlockSize = 256,
        [string[]]$ForgetVst = @('TuneX', 'TuneX_MIDI_Guide'),
        [switch]$LinkScripts
    )

    $source = Join-Path $env:APPDATA 'REAPER'
    $license = Join-Path $source 'reaper-license.rk'
    if (-not (Test-Path -LiteralPath $license)) {
        throw "No hay licencia en '$license': el perfil abriria REAPER en evaluacion."
    }
    if (-not (Test-Path -LiteralPath (Join-Path $source 'reaper.ini'))) {
        throw "No hay reaper.ini del usuario en '$source'."
    }

    New-Item -ItemType Directory -Path $Path -Force | Out-Null

    $skip = @('reaper-wndpos.ini', 'reaper-extstate.ini')
    Get-ChildItem -LiteralPath $source -File -Force |
        Where-Object {
            $_.Name -eq 'reaper.ini' -or
            $_.Name -eq 'reaper-license.rk' -or
            $_.Name -eq 'reaper-install-rev.txt' -or
            $_.Name -like 'reaper-*.ini'
        } |
        Where-Object { $skip -notcontains $_.Name } |
        Copy-Item -Destination $Path -Force

    if (-not (Test-Path -LiteralPath (Join-Path $Path 'reaper-license.rk'))) {
        throw "La licencia no se copio al perfil '$Path'."
    }

    # JSFX, temas, iconos, presets y plantillas viven en subcarpetas del resource
    # path. Sin ellas el proyecto pierde sus JS (p. ej. JS: DC Filter) y el tema.
    # Se enlazan (junction) para no copiar cientos de MB por prueba.
    $linked = @('Effects', 'ColorThemes', 'Data', 'presets', 'FXChains', 'KeyMaps',
        'OSC', 'MIDINoteNames', 'MouseMaps', 'LangPack', 'ReaImGui',
        'ProjectTemplates', 'TrackTemplates', 'AutomationItems', 'Cursors')
    if ($LinkScripts) {
        # Solo para arneses que necesiten los scripts del usuario. OJO: enlazar
        # Scripts arrastra tambien __startup.lua: GridBox y otros scripts piden
        # js_ReaScriptAPI, abren un modal y bloquean el resto del arranque (por
        # eso el puente no llegaba a cargar). Por defecto NO se enlaza; el
        # lanzador siembra solo el puente en una carpeta Scripts real.
        $linked = @('Scripts') + $linked
    }
    foreach ($name in $linked) {
        $target = Join-Path $source $name
        if (-not (Test-Path -LiteralPath $target)) { continue }
        $link = Join-Path $Path $name
        if (Test-Path -LiteralPath $link) { Remove-Item -LiteralPath $link -Recurse -Force }
        New-Item -ItemType Junction -Path $link -Target $target | Out-Null
    }

    $ini = Join-Path $Path 'reaper.ini'

    # El perfil de prueba nunca comparte puerto ni dispositivo con la instancia del usuario.
    Remove-ReaperIniKeys -Path $ini -Key @('csurf_cnt', 'csurf_0', 'csurf_1', 'csurf_2', 'csurf_3')
    Set-ReaperIniValue -Path $ini -Section 'REAPER' -Key 'splash' -Value '0'
    if ($VstPaths) {
        # Conservar las rutas VST del usuario (plugins de terceros, JS, etc.) y
        # añadir al final las del artefacto de prueba. Sustituirlas dejaba el
        # proyecto con "Project Load Warning" por plugins no encontrados.
        $existing = ''
        if (Test-Path -LiteralPath $ini) {
            $line = Get-Content -LiteralPath $ini -Encoding ascii |
                Where-Object { $_ -match '^\s*vstpath64\s*=' } |
                Select-Object -First 1
            if ($line) { $existing = ($line -split '=', 2)[1] }
        }
        $paths = (@($VstPaths) + ($existing -split ';')) |
            Where-Object { $_ } | Select-Object -Unique
        Set-ReaperIniValue -Path $ini -Section 'REAPER' -Key 'vstpath64' -Value ($paths -join ';')
    }
    Set-ReaperIniValue -Path $ini -Section 'audioconfig' -Key 'mode' -Value $AudioMode
    if ($AudioMode -eq 4) {
        Set-ReaperIniValue -Path $ini -Section 'audioconfig' -Key 'dummy_srate' -Value $DummySampleRate
        Set-ReaperIniValue -Path $ini -Section 'audioconfig' -Key 'dummy_blocksize' -Value $DummyBlockSize
    }

    $cache = Join-Path $Path 'reaper-vstplugins64.ini'
    if ((Test-Path -LiteralPath $cache) -and $ForgetVst) {
        $pattern = '^(' + (($ForgetVst | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')\.vst3='
        $kept = @((Get-Content -LiteralPath $cache -Encoding ascii) | Where-Object { $_ -notmatch $pattern })
        Set-Content -LiteralPath $cache -Value $kept -Encoding ascii
    }

    return $ini
}
