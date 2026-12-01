# C4 test: exercise the real button through Windows UI Automation.
param(
    [Parameter(Mandatory = $true)][int]$ReaperProcess,
    [Parameter(Mandatory = $true)][string]$Fixture
)

$ErrorActionPreference = 'Stop'
$report = Join-Path $Fixture 'restored.txt'
if ($Fixture -notmatch '\\c4-midi-guide\\fixture-' -or
    -not (Select-String -LiteralPath $report -Pattern '^READY C4 remove$' -Quiet)) {
    throw 'Se necesita un perfil desechable C4 listo para quitar la guía.'
}
$process = Get-Process -Id $ReaperProcess
$commandLine = (Get-CimInstance Win32_Process -Filter "ProcessId=$ReaperProcess").CommandLine
$profile = Join-Path $Fixture 'restored\reaper.ini'
if ($process.ProcessName -ne 'reaper' -or
    -not $commandLine.Contains($profile) -or -not $commandLine.Contains('-cfgfile')) {
    throw 'El proceso no pertenece al perfil desechable de restauración.'
}

Add-Type -AssemblyName 'UIAutomationClient', 'UIAutomationTypes'
$root = [System.Windows.Automation.AutomationElement]::RootElement
$processProperty = [System.Windows.Automation.AutomationElement]::ProcessIdProperty
$windowCondition = New-Object System.Windows.Automation.PropertyCondition($processProperty, $ReaperProcess)
$windows = $root.FindAll([System.Windows.Automation.TreeScope]::Children, $windowCondition)
$actions = foreach ($window in $windows) {
    foreach ($name in @('Quitar', 'Remove')) {
        $nameProperty = [System.Windows.Automation.AutomationElement]::NameProperty
        $nameCondition = New-Object System.Windows.Automation.PropertyCondition($nameProperty, $name)
        $buttons = $window.FindAll([System.Windows.Automation.TreeScope]::Descendants, $nameCondition)
        foreach ($button in $buttons) {
            $action = $null
            if ($button.Current.IsEnabled -and $button.TryGetCurrentPattern(
                [System.Windows.Automation.InvokePattern]::Pattern, [ref]$action)) {
                $action
            }
        }
    }
}
if (@($actions).Count -ne 1) {
    throw "Se esperaba una sola acción accesible de Quitar; encontradas $(@($actions).Count)."
}
$actions.Invoke()
Set-Content -LiteralPath (Join-Path $Fixture 'removed.signal') -Value 'invoked' -Encoding ascii
