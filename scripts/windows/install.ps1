param([Parameter(Mandatory)][string]$Source)
$ErrorActionPreference = 'Stop'
$app = Join-Path $env:LOCALAPPDATA 'Programs\Workbench2'
$exe = Join-Path $Source 'workbench.exe'
$bin = Join-Path $app 'bin'
$previous = [Environment]::GetEnvironmentVariable('WORKBENCH2_EXE', 'User')
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing build at $exe" }
$config = if ($env:WORKBENCH_CONFIG) { $env:WORKBENCH_CONFIG } else {
    Join-Path $env:APPDATA 'workbench2\config.json'
}
$programs = [Environment]::GetFolderPath('Programs')
$link = Join-Path $programs 'Workbench.lnk'
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($link)

# The legacy Windows build ran from the checkout as workbench\build\wb.exe.
function Test-LegacyShortcut($item) {
    return $item.TargetPath -match '[\\/]workbench[\\/]build[\\/]wb\.exe$'
}
if ((Test-Path -LiteralPath $link) -and $shortcut.TargetPath -ne $exe -and
    $shortcut.TargetPath -ne (Join-Path $app 'workbench.exe') -and
    $shortcut.TargetPath -ne $previous -and !(Test-LegacyShortcut $shortcut)) {
    throw "A different app owns $link. Rename its shortcut and retry."
}
if (!(Test-Path -LiteralPath $config)) {
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($config))) | Out-Null
    [IO.File]::Copy((Join-Path $Source 'config.example.json'), $config)
}
# Keep the checkout and its DLLs off PATH. The native launcher preserves UNC
# working directories and Unicode arguments, including calls from WSL.
[IO.Directory]::CreateDirectory($bin) | Out-Null
[IO.File]::Copy((Join-Path $Source 'workbench2.exe'), (Join-Path $bin 'workbench2.exe'), $true)
$legacy = Join-Path $bin 'workbench2.cmd'
if ((Test-Path -LiteralPath $legacy) -and [IO.File]::ReadAllText($legacy).Trim() -eq '@"%WORKBENCH2_EXE%" %*') {
    Remove-Item -LiteralPath $legacy
}
# Preserve references such as %USERPROFILE% in the existing user PATH.
$key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Environment')
try {
    $userPath = $key.GetValue('Path', '', [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    if (($userPath -split ';') -notcontains $bin) {
        $updated = if ($userPath) { $userPath.TrimEnd(';') + ';' + $bin } else { $bin }
        $kind = if ($userPath) { $key.GetValueKind('Path') } else { [Microsoft.Win32.RegistryValueKind]::ExpandString }
        $key.SetValue('Path', $updated, $kind)
    }
} finally {
    $key.Dispose()
}
# This also broadcasts the environment change to Explorer.
[Environment]::SetEnvironmentVariable('WORKBENCH2_EXE', $exe, 'User')
$shortcut.TargetPath = $exe
$shortcut.WorkingDirectory = $env:USERPROFILE
$shortcut.Arguments = ''
$shortcut.Description = 'Workbench'
$shortcut.IconLocation = "$exe,0"
$shortcut.Save()
# Scope Explorer integration to this user. Leave the default folder verb alone.
foreach ($target in 'Directory', 'Directory\Background') {
    $arg = if ($target -eq 'Directory') { '%1' } else { '%V' }
    $path = "Software\Classes\$target\shell\Workbench2"
    $verb = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($path)
    try {
        $verb.SetValue('', 'Open in Workbench')
        $verb.SetValue('Icon', ('"{0}",0' -f $exe))
        $command = $verb.CreateSubKey('command')
        try { $command.SetValue('', ('"{0}" "{1}"' -f $exe, $arg)) }
        finally { $command.Dispose() }
    } finally { $verb.Dispose() }
}
foreach ($folder in @([Environment]::GetFolderPath('DesktopDirectory'), (Join-Path $programs 'Workbench'))) {
    $old = Join-Path $folder 'Workbench.lnk'
    if ((Test-Path -LiteralPath $old) -and (Test-LegacyShortcut ($shell.CreateShortcut($old)))) {
        Remove-Item -LiteralPath $old
    }
}
Write-Host "Installed Workbench at $exe"
Write-Host "Settings in $config"
