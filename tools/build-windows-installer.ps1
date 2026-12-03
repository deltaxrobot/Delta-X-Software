[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$PackageDirectory,
    [Parameter(Mandatory)][string]$NsisCompiler,
    [Parameter(Mandatory)][string]$OutputFile
)

$ErrorActionPreference = 'Stop'
$PackageDirectory = (Resolve-Path -LiteralPath $PackageDirectory).Path
$NsisCompiler = (Resolve-Path -LiteralPath $NsisCompiler).Path
$OutputFile = [IO.Path]::GetFullPath($OutputFile)
if ([IO.Path]::GetExtension($OutputFile) -ne '.exe' -or (Test-Path -LiteralPath $OutputFile) -or
    $OutputFile.StartsWith($PackageDirectory.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Choose a new EXE output path outside the package directory.'
}
& (Join-Path $PSScriptRoot 'verify-release.ps1') -PackageDirectory $PackageDirectory
$metadata = Get-Content -LiteralPath (Join-Path $PackageDirectory 'BUILD-METADATA.json') -Raw | ConvertFrom-Json
if ($metadata.application -ne 'Delta X Software' -or $metadata.version -notmatch '^\d+\.\d+\.\d+$' -or
    $metadata.sourceDirty -ne $false -or $metadata.industrialCameraPluginIncluded -ne $false) {
    throw 'The installer requires a clean public Windows package without the vendor camera plugin.'
}
$helper = Join-Path $PSScriptRoot 'uninstall-windows-package.ps1'
$bootstrap = '$ProgressPreference="SilentlyContinue"; & ([scriptblock]::Create([IO.File]::ReadAllText($env:DELTAX_UNINSTALL_SCRIPT)))'
$command = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($bootstrap))
$stage = "$OutputFile.partial.exe"
$null = New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutputFile)
if (Test-Path -LiteralPath $stage) { throw "Installer staging file already exists: $stage" }
try {
    & $NsisCompiler /WX "/DAPP_VERSION=$($metadata.version)" "/DPAYLOAD=$PackageDirectory" "/DSETUP_EXE=$stage" `
        "/DUNINSTALL_SCRIPT=$helper" "/DUNINSTALL_COMMAND=$command" (Join-Path $PSScriptRoot 'windows\DeltaXSetup.nsi')
    if ($LASTEXITCODE -ne 0) { throw "Installer compilation failed: $LASTEXITCODE" }
    Move-Item -LiteralPath $stage -Destination $OutputFile
} finally {
    [IO.File]::Delete($stage)
}
Write-Output "Built per-user installer: $OutputFile"
