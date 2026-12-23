param([Parameter(Mandatory)][string]$Package)
$ErrorActionPreference = 'Stop'
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$env:QT_PLUGIN_PATH = $Package
$env:QT_QPA_PLATFORM = 'windows'
$env:QT_MEDIA_BACKEND = 'windows'
foreach ($unused in 'D3Dcompiler_47.dll','vccorlib140.dll') {
    if (Test-Path (Join-Path $Package $unused)) { throw "Unexpected modern library $unused" }
}
$exe = Join-Path $Package 'DeltaRobotSoftware.exe'
$process = Start-Process $exe -WorkingDirectory $Package -PassThru
try {
    for ($i = 0; $i -lt 60; $i++) {
        Start-Sleep -Seconds 1
        $process.Refresh()
        if ($process.HasExited) { throw "Early application exit $($process.ExitCode)" }
        if ($process.MainWindowTitle -like '*Delta*' -and $process.Responding) {
            Write-Host $process.MainWindowTitle
            Start-Sleep -Seconds 4
            $process.Refresh()
            if ($process.HasExited -or !$process.Responding) { throw 'Application stopped responding' }
            return
        }
    }
    throw "No responsive Delta X window. Last title $($process.MainWindowTitle)"
} finally {
    if (!$process.HasExited) { Stop-Process -Id $process.Id -Force }
}
