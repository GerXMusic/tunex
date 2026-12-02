<#
Crea un perfil aislado de REAPER para las pruebas, sembrado desde la
instalacion del usuario (%APPDATA%\REAPER): licencia, ajustes, tema, atajos y
cache de plugins. Asi la instancia de prueba arranca registrada (nunca en
evaluacion) y se comporta como el REAPER del usuario, pero:

  - escribe solo dentro del perfil (el resource path es la carpeta del .ini);
  - no copia Scripts\ ni reaper-extstate.ini (el puente MCP y el estado de
    ReaLauncher son del usuario y chocarian con la instancia abierta);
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
        [string[]]$ForgetVst = @('TuneX', 'TuneX_MIDI_Guide')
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

    $ini = Join-Path $Path 'reaper.ini'

    # El perfil de prueba nunca comparte puerto ni dispositivo con la instancia del usuario.
    Remove-ReaperIniKeys -Path $ini -Key @('csurf_cnt', 'csurf_0', 'csurf_1', 'csurf_2', 'csurf_3')
    Set-ReaperIniValue -Path $ini -Section 'REAPER' -Key 'splash' -Value '0'
    if ($VstPaths) {
        $paths = (($VstPaths | Where-Object { $_ } | Select-Object -Unique) -join ';')
        Set-ReaperIniValue -Path $ini -Section 'REAPER' -Key 'vstpath64' -Value $paths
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
