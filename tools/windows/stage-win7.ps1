[CmdletBinding()]
param([Parameter(Mandatory)][string]$Package)
$ErrorActionPreference = 'Stop'
$Package = (Resolve-Path $Package).Path
$kit = Join-Path $env:RUNNER_TEMP 'qt-win7'
$archive = "$kit.7z"
Invoke-WebRequest 'https://github.com/crystalidea/qt6windows7/releases/download/v6.8.5/qt6_x64_to_run_on_windows7.7z' -OutFile $archive
if ((Get-FileHash $archive).Hash -ne '75859ae001abfa5ac2aa402ed5716cd9ac89b1010ffd79e8315d578551e5f6e9') {
    throw 'Unexpected Qt backport archive'
}
7z x $archive "-o$kit" -y
if ($LASTEXITCODE) { throw 'Qt extraction failed' }
# Keep the native media backend. The FFmpeg runtime and DirectX 12 plugins
# from the modern SDK have different minimum OS requirements. Use the OS
# shader compiler if available. The C++/CX runtime is unused by the desktop app.
foreach ($pattern in 'multimedia\ffmpeg*.dll','avcodec-*.dll','avformat-*.dll','avutil-*.dll',
         'swresample-*.dll','swscale-*.dll','dxcompiler.dll','dxil.dll','D3Dcompiler_47.dll',
         'vccorlib140.dll','generic\qtuiotouchplugin.dll') {
    Get-ChildItem (Join-Path $Package $pattern) -File -ErrorAction SilentlyContinue | Remove-Item
}
foreach ($dll in Get-ChildItem $Package -File -Filter '*.dll' -Recurse) {
    $path = [IO.Path]::GetRelativePath($Package, $dll.FullName)
    $source = Join-Path $kit $path
    if ((Test-Path $source) -and ($dll.Name -like 'Qt6*' -or $path.Contains('\'))) {
        Copy-Item -LiteralPath $source -Destination $dll.FullName -Force
        Write-Host "Using backport for $path"
    }
}
foreach ($name in 'Qt6Core.dll','Qt6Gui.dll','Qt6Widgets.dll','Qt6Multimedia.dll',
         'Qt6Network.dll','platforms\qwindows.dll','multimedia\windowsmediaplugin.dll') {
    if ((Get-FileHash (Join-Path $kit $name)).Hash -ne (Get-FileHash (Join-Path $Package $name)).Hash) {
        throw "Missing Windows 7 runtime $name"
    }
}
Copy-Item "$PSScriptRoot\..\..\docs\windows7.md" "$Package\WINDOWS7.md"
$metadataPath = Join-Path $Package 'BUILD-METADATA.json'
$metadata = Get-Content -Raw $metadataPath | ConvertFrom-Json
$metadata.msvcRuntimes = @($metadata.msvcRuntimes | Where-Object { Test-Path (Join-Path $Package $_) })
$metadata | ConvertTo-Json -Depth 4 | Set-Content $metadataPath -Encoding utf8
$hashes = Get-ChildItem $Package -Recurse -File | Where-Object Name -ne 'SHA256SUMS.txt' |
    Sort-Object FullName | ForEach-Object {
        $relative = [IO.Path]::GetRelativePath($Package, $_.FullName)
        "$((Get-FileHash $_.FullName).Hash.ToLowerInvariant())  $relative"
    }
Set-Content "$Package\SHA256SUMS.txt" -Value $hashes -Encoding ascii
