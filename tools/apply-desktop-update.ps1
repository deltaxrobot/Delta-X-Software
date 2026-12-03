# Runs out of process after the normal desktop shutdown. No elevation.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Safe-Path([string]$base, [string]$relative) {
    $segments = $relative.Replace('\', '/').Split('/')
    $path = $base
    foreach ($part in $segments) {
        if ($part -notmatch '^[A-Za-z0-9][A-Za-z0-9_. -]*$' -or $part.EndsWith('.') -or
            $part.EndsWith(' ') -or $part -match '^(?i:con|prn|aux|nul|com[0-9]|lpt[0-9])(?:\.|$)') {
            throw "Unsafe package path: $relative"
        }
        $path = Join-Path $path $part
        $attributes = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
        if ($null -ne $attributes -and ($attributes.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "The update will not follow a link or junction: $relative"
        }
    }
    return $path
}

function Get-Manifest([string]$base) {
    $entries = @{}
    foreach ($line in [IO.File]::ReadLines((Safe-Path $base 'SHA256SUMS.txt'))) {
        if ($line -notmatch '^([a-fA-F0-9]{64})  (.+)$') { throw 'Invalid package manifest.' }
        $digest = $Matches[1]
        $relative = $Matches[2].Replace('\', '/')
        if ($entries.ContainsKey($relative) -or $relative -eq 'SHA256SUMS.txt') {
            throw "Duplicate or reserved manifest entry: $relative"
        }
        $entries[$relative] = $digest
    }
    foreach ($required in 'DeltaRobotSoftware.exe','VERSION.txt','BUILD-METADATA.json','delta-x-cli.exe') {
        if (-not $entries.ContainsKey($required)) { throw "Package is missing $required." }
    }
    return $entries
}

function Assert-Package([string]$base, [string]$version) {
    $metadata = [IO.File]::ReadAllText((Safe-Path $base 'BUILD-METADATA.json')) | ConvertFrom-Json
    if ($version -notmatch '^\d+\.\d+\.\d+$' -or $metadata.application -ne 'Delta X Software' -or
        $metadata.version -ne $version -or $metadata.sourceDirty -ne $false -or
        $metadata.industrialCameraPluginIncluded -ne $false -or
        [IO.File]::ReadAllText((Safe-Path $base 'VERSION.txt')).Trim() -ne $version) {
        throw 'The installation or update is not the expected official Windows release.'
    }
}

function Get-Digest([string]$path) {
    $inputFile = [IO.File]::OpenRead($path)
    try {
        $algorithm = [Security.Cryptography.SHA256]::Create()
        try { return [BitConverter]::ToString($algorithm.ComputeHash($inputFile)).Replace('-', '') }
        finally { $algorithm.Dispose() }
    } finally { $inputFile.Dispose() }
}

$journal = [Collections.Generic.List[object]]::new()
$lock = $null
$relaunch = $false
$root = $env:DELTAX_UPDATE_ROOT
$archive = $env:DELTAX_UPDATE_ARCHIVE
$oldVersion = $env:DELTAX_UPDATE_FROM
$newVersion = $env:DELTAX_UPDATE_TO
$success = $false
try {
    $process = Get-Process -Id ([int]$env:DELTAX_UPDATE_PID) -ErrorAction SilentlyContinue
    if ($null -ne $process -and -not $process.WaitForExit(120000)) { throw 'The desktop did not exit in time.' }
    $root = [IO.Path]::GetFullPath($root)
    if ($root -notmatch '^[A-Za-z]:\\.+' -or -not [IO.Directory]::Exists($root)) {
        throw 'The installation must be in a writable local folder.'
    }
    for ($parent = [IO.DirectoryInfo]::new($root); $null -ne $parent; $parent = $parent.Parent) {
        if ($parent.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'The installation path contains a link or junction.'
        }
    }
    $exe = Safe-Path $root 'DeltaRobotSoftware.exe'
    if (@(Get-Process -Name DeltaRobotSoftware -ErrorAction SilentlyContinue |
            Where-Object Path -EQ $exe).Count -ne 0) { throw 'Another copy of the desktop is still running.' }
    $relaunch = $true
    $lockPath = Join-Path $root '.deltax-update.lock'
    $lockItem = Get-Item -LiteralPath $lockPath -Force -ErrorAction SilentlyContinue
    if ($null -ne $lockItem -and ($lockItem.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'The installation lock is a link.'
    }
    $lock = [IO.FileStream]::new($lockPath, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite,
        [IO.FileShare]::None, 4096, [IO.FileOptions]::DeleteOnClose)
    if ([version]$newVersion -le [version]$oldVersion) { throw 'Update is not newer than the installed version.' }
    Assert-Package $root $oldVersion
    $previous = Get-Manifest $root
    if ($env:DELTAX_UPDATE_SHA256 -notmatch '^[a-fA-F0-9]{64}$' -or
        (Get-Digest $archive) -ne $env:DELTAX_UPDATE_SHA256) { throw 'Archive checksum does not match GitHub.' }

    $transaction = Join-Path $root ('.deltax-update-' + [guid]::NewGuid().ToString('N'))
    $stage = [IO.Directory]::CreateDirectory((Join-Path $transaction 'stage')).FullName
    $backup = [IO.Directory]::CreateDirectory((Join-Path $transaction 'backup')).FullName
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    $extracted = @{}
    try {
        if ($zip.Entries.Count -gt 4096) { throw 'Package has too many entries.' }
        $total = 0L
        foreach ($entry in $zip.Entries) {
            $relative = $entry.FullName.Replace('\', '/').TrimEnd('/')
            $destination = Safe-Path $stage $relative
            if (-not $entry.Name) { continue }
            $total += $entry.Length
            if ($extracted.ContainsKey($relative) -or $total -gt 2GB -or
                [IO.Path]::GetFileName($relative) -match '^(settings\.ini|token\.txt|mylog\.txt|coordinates\.txt|customUI\.ini)$') {
                throw "Unexpected package entry: $relative"
            }
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($destination))
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $destination, $false)
            $extracted[$relative] = $destination
        }
    } finally { $zip.Dispose() }
    Assert-Package $stage $newVersion
    $next = Get-Manifest $stage
    if ($extracted.Count -ne ($next.Count + 1)) { throw 'Unexpected files outside the release manifest.' }
    foreach ($relative in $next.Keys) {
        if (-not $extracted.ContainsKey($relative) -or (Get-Digest $extracted[$relative]) -ne $next[$relative]) {
            throw "Package file failed verification: $relative"
        }
    }

    # Preflight all destinations before the first mutation. Keep user files,
    # including customized copies of supplied sample programs and documents.
    $paths = @($previous.Keys) + @($next.Keys) | Sort-Object -Unique
    foreach ($relative in (@($paths) + 'SHA256SUMS.txt')) {
        $destination = Safe-Path $root $relative
        if ([IO.Directory]::Exists($destination)) { throw "A folder blocks package file $relative." }
        $exists = [IO.File]::Exists($destination)
        if ($exists -and $relative -ne 'SHA256SUMS.txt' -and
            (-not $previous.ContainsKey($relative) -or (Get-Digest $destination) -ne $previous[$relative])) {
            if ($relative -match '^(docs|gcode|examples|models|script-example)/') { continue }
            if ($next.ContainsKey($relative)) { throw "A locally modified file blocks the update: $relative" }
            continue
        }
        if (-not $exists -and -not $extracted.ContainsKey($relative)) { continue }
        $journal.Add([pscustomobject]@{
            Path = $destination; Backup = (Safe-Path $backup $relative)
            OldMoved = $false; NewMoved = $false; Exists = $exists
            Incoming = $extracted[$relative]
        })
    }
    foreach ($step in $journal) {
        if ($step.Exists) {
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($step.Backup))
            [IO.File]::Move($step.Path, $step.Backup)
            $step.OldMoved = $true
        }
        if ($null -ne $step.Incoming) {
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($step.Path))
            [IO.File]::Move($step.Incoming, $step.Path)
            $step.NewMoved = $true
        }
    }
    $success = $true
    $message = "Delta X Software was updated to $newVersion."
} catch {
    $message = "Update not installed: $($_.Exception.Message)"
    for ($i = $journal.Count - 1; $i -ge 0; $i--) {
        $step = $journal[$i]
        try {
            if ($step.NewMoved) { [IO.File]::Delete($step.Path) }
            if ($step.OldMoved) { [IO.File]::Move($step.Backup, $step.Path) }
        } catch {
            $relaunch = $false
            $message += " Restore from $($step.Backup): $($_.Exception.Message)"
        }
    }
} finally {
    if ($null -ne $lock) { $lock.Dispose() }
}

if ($success) {
    try {
        $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey(
            'Software\Microsoft\Windows\CurrentVersion\Uninstall\DeltaXSoftware', $true)
        if ($null -ne $key) {
            try {
                if ($key.GetValue('InstallLocation') -eq $root) { $key.SetValue('DisplayVersion', $newVersion) }
            } finally { $key.Dispose() }
        }
    } catch {
        # Apps & features is informational and must not block an installed update.
    }
}

try { [IO.File]::WriteAllText($env:DELTAX_UPDATE_RESULT, $message) } catch {}
try { [IO.File]::Delete($archive) } catch {}
if ($relaunch -and [IO.File]::Exists($exe)) {
    Start-Process -FilePath $exe -WorkingDirectory $root
}
if (-not $success) { exit 1 }
