[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$root = Split-Path -Parent $PSScriptRoot
$nsis = (Get-Content -LiteralPath (Join-Path $root 'config\dependencies.json') -Raw | ConvertFrom-Json).nsis
$downloads = Join-Path $root 'build\downloads'
$null = New-Item -ItemType Directory -Path $downloads -Force
$archive = Join-Path $downloads "nsis-$($nsis.version).zip"
if (-not (Test-Path -LiteralPath $archive -PathType Leaf)) {
    $download = "$archive.partial-$PID"
    try {
        & curl.exe -q -fLsS --retry 3 --connect-timeout 15 --max-time 90 --proto '=https' --proto-redir '=https' `
            --output $download $nsis.url
        if ($LASTEXITCODE -ne 0) { throw 'Could not download the pinned NSIS archive.' }
        if ((Get-FileHash -LiteralPath $download -Algorithm SHA256).Hash -ne $nsis.sha256) {
            throw 'NSIS download checksum mismatch.'
        }
        Move-Item -LiteralPath $download -Destination $archive
    } finally {
        [IO.File]::Delete($download)
    }
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $nsis.sha256) {
    throw "Cached NSIS archive checksum mismatch: $archive"
}

# Always extract the verified archive rather than executing a cached binary.
$destination = Join-Path $root "build\dependencies\nsis-$($nsis.version)-$([guid]::NewGuid().ToString('N'))"
Expand-Archive -LiteralPath $archive -DestinationPath $destination
$compiler = Join-Path $destination "nsis-$($nsis.version)\makensis.exe"
if (-not (Test-Path -LiteralPath $compiler -PathType Leaf)) { throw 'Verified NSIS package is missing the compiler.' }
$compiler
