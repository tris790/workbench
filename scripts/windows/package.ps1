# Run from a freshly extracted package. Stage a complete runtime before
# switching so updates never leave an old DLL beside a new executable.
$ErrorActionPreference = 'Stop'
$root = Join-Path $env:LOCALAPPDATA 'Programs\Workbench2'
$live = Join-Path $root 'runtime'
$stage = Join-Path $root ([Guid]::NewGuid().ToString())
$backup = "$stage.previous"
$manifest = Join-Path $PSScriptRoot 'SHA256SUMS'
$updating = Test-Path -LiteralPath $live
if ($updating -and !(Test-Path -LiteralPath (Join-Path $live 'SHA256SUMS') -PathType Leaf)) {
    throw "Unrecognized installation folder at $live"
}
try {
    [IO.Directory]::CreateDirectory($stage) | Out-Null
    foreach ($line in [IO.File]::ReadAllLines($manifest)) {
        if ($line -notmatch '^([a-f0-9]{64})  (.+)$') { throw "Invalid package manifest" }
        $hash = $Matches[1]
        $name = $Matches[2]
        if ($name -match '[:\\]|^/|(^|/)\.\.(/|$)') { throw "Invalid package filename" }
        $dest = Join-Path $stage $name
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest)) | Out-Null
        [IO.File]::Copy((Join-Path $PSScriptRoot $name), $dest)
        if ((Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash -ne $hash) {
            throw "Damaged package file $name"
        }
    }
    foreach ($file in 'workbench.exe','workbench2.exe','config.example.json','SDL3.dll','SDL3_ttf.dll') {
        if (!(Test-Path -LiteralPath (Join-Path $stage $file) -PathType Leaf)) { throw "Missing $file" }
    }
    [IO.File]::Copy($manifest, (Join-Path $stage 'SHA256SUMS'))
    if ($updating) { [IO.Directory]::Move($live, $backup) }
    try {
        [IO.Directory]::Move($stage, $live)
        & (Join-Path $PSScriptRoot 'install.ps1') -Source $live
    } catch {
        if (Test-Path -LiteralPath $live) { [IO.Directory]::Move($live, $stage) }
        if ($updating) { [IO.Directory]::Move($backup, $live) }
        throw
    }
    if ($updating) {
        # Remove only files listed by the previous installer. Keep user files.
        $oldManifest = Join-Path $backup 'SHA256SUMS'
        foreach ($line in [IO.File]::ReadAllLines($oldManifest)) {
            if ($line -match '^([a-f0-9]{64})  (.+)$') {
                $hash = $Matches[1]
                $name = $Matches[2]
                if ($name -notmatch '[:\\]|^/|(^|/)\.\.(/|$)') {
                    $old = Join-Path $backup $name
                    if ([IO.File]::Exists($old) -and (Get-FileHash -LiteralPath $old -Algorithm SHA256).Hash -eq $hash) {
                        [IO.File]::Delete($old)
                    }
                }
            }
        }
        [IO.File]::Delete($oldManifest)
        Get-ChildItem -LiteralPath $backup -Directory -Recurse | Sort-Object FullName -Descending |
            ForEach-Object { if (!$_.GetFileSystemInfos().Length) { $_.Delete() } }
        if (!(Get-ChildItem -LiteralPath $backup -Force)) { [IO.Directory]::Delete($backup) }
        else { Write-Warning "Kept extra files at $backup" }
    }
} finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
