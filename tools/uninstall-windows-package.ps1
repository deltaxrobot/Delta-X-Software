$ErrorActionPreference = 'Stop'

function Assert-NotLinked([string]$path) {
    $item = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
    if ($null -ne $item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Uninstall will not follow a link or junction: $path"
    }
}

function Get-OwnedPath([string]$relative) {
    $path = $root
    foreach ($part in $relative.Replace('\', '/').Split('/')) {
        if ($part -notmatch '^[A-Za-z0-9][A-Za-z0-9_. -]*$' -or $part.EndsWith('.') -or
            $part.EndsWith(' ') -or $part -match '^(?i:con|prn|aux|nul|com[0-9]|lpt[0-9])(?:\.|$)') {
            throw "Unsafe package path: $relative"
        }
        $path = Join-Path $path $part
        Assert-NotLinked $path
    }
    $path
}

function Get-Digest([string]$path) {
    $inputFile = [IO.File]::OpenRead($path)
    try {
        $hasher = [Security.Cryptography.SHA256]::Create()
        try { [BitConverter]::ToString($hasher.ComputeHash($inputFile)).Replace('-', '') }
        finally { $hasher.Dispose() }
    } finally { $inputFile.Dispose() }
}

try {
    $root = [IO.Path]::GetFullPath($env:DELTAX_UNINSTALL_ROOT)
    for ($dir = [IO.DirectoryInfo]::new($root); $null -ne $dir; $dir = $dir.Parent) {
        Assert-NotLinked $dir.FullName
    }
    $lockPath = Join-Path $root '.deltax-update.lock'
    Assert-NotLinked $lockPath
    $lock = [IO.FileStream]::new($lockPath, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite,
        [IO.FileShare]::None, 4096, [IO.FileOptions]::DeleteOnClose)
    try {
        $exe = Get-OwnedPath 'DeltaRobotSoftware.exe'
        $cli = Get-OwnedPath 'delta-x-cli.exe'
        if (Get-Process -Name DeltaRobotSoftware,delta-x-cli -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $exe -or $_.Path -eq $cli }) {
            throw 'Close Delta X Software before removing it.'
        }
        $manifest = Get-OwnedPath 'SHA256SUMS.txt'
        $entries = @{}
        $owned = [System.Collections.Generic.List[string]]::new()
        $dirs = @{}
        foreach ($line in [IO.File]::ReadLines($manifest)) {
            if ($line -notmatch '^([a-fA-F0-9]{64})  (.+)$') { throw 'Invalid package manifest.' }
            $digest = $Matches[1]
            $path = Get-OwnedPath $Matches[2]
            if ($entries.ContainsKey($path) -or $path -eq $manifest -or
                [IO.Path]::GetFileName($path) -match '^(settings\.ini|token\.txt|mylog\.txt|coordinates\.txt|customUI\.ini)$') {
                throw 'Unexpected package entry.'
            }
            $entries[$path] = $true
            if ([IO.File]::Exists($path) -and (Get-Digest $path) -eq $digest) {
                $owned.Add($path)
                for ($dir = [IO.Path]::GetDirectoryName($path); $dir -ne $root; $dir = [IO.Path]::GetDirectoryName($dir)) {
                    $dirs[$dir] = $true
                }
            }
        }
        if (-not $entries.ContainsKey($exe) -or -not $entries.ContainsKey($cli)) {
            throw 'Missing application entries in the package manifest.'
        }
        foreach ($path in $owned) { [IO.File]::Delete($path) }
        [IO.File]::Delete($manifest)
        foreach ($dir in ($dirs.Keys | Sort-Object Length -Descending)) {
            if (-not [IO.Directory]::EnumerateFileSystemEntries($dir).GetEnumerator().MoveNext()) {
                [IO.Directory]::Delete($dir)
            }
        }
    } finally {
        $lock.Dispose()
    }
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
