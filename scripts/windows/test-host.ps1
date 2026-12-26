# Run against the extracted GUI executable. Pass a writable WSL UNC folder
# to also exercise transfers in both directions. Only use fresh test data.
param([Parameter(Mandatory)][string]$Exe, [string]$WslFolder)
$ErrorActionPreference = 'Stop'
$name = 'Workbench test ' + [Guid]::NewGuid().ToString()
$local = Join-Path ([IO.Path]::GetTempPath()) $name
$remote = if ($WslFolder) { Join-Path $WslFolder $name } else { Join-Path $local 'other' }
$source = Join-Path $local 'source'
$back = Join-Path $local 'return'
$file = 'A & B ' + [char]0x03BB + [char]0x6771 + [char]::ConvertFromUtf32(0x1F431) + '.txt'
$start = [Diagnostics.ProcessStartInfo]::new()
$start.FileName = (Resolve-Path -LiteralPath $Exe).Path
$start.Arguments = '--script -'
$start.UseShellExecute = $false
$start.RedirectStandardInput = $true
$start.RedirectStandardOutput = $true
$start.StandardOutputEncoding = [Text.Encoding]::UTF8
$start.EnvironmentVariables['WORKBENCH_CONFIG'] = Join-Path $local 'config.json'
$start.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
function Read-WorkbenchState([string[]]$Actions) {
    $bytes = [Text.Encoding]::UTF8.GetBytes(($Actions -join "`n") + "`nwait`nstate`n")
    $app.StandardInput.BaseStream.Write($bytes, 0, $bytes.Length)
    $app.StandardInput.BaseStream.Flush()
    $line = $app.StandardOutput.ReadLineAsync()
    if (!$line.Wait(75000) -or !$line.Result) { throw 'No Workbench response' }
    $state = $line.Result | ConvertFrom-Json
    if ($state.error) { throw $state.error }
    foreach ($pane in $state.panes) { if ($pane.error) { throw $pane.error } }
    return $state
}
try {
    foreach ($dir in $source,$back,$remote) { [IO.Directory]::CreateDirectory($dir) | Out-Null }
    [IO.File]::WriteAllText((Join-Path $source $file), 'round trip')
    $app = [Diagnostics.Process]::Start($start)
    $state = Read-WorkbenchState @("cd $source",'focus 2',"cd $remote",'focus 1','wait','context')
    if (!($state.choices -like 'Open with*')) { throw 'Missing app picker' }
    if ($state.choices -contains 'Open in WSL') { throw 'Wrong menu on local files' }
    $state = Read-WorkbenchState @('key Escape','down 70 65','motion 820 66','up 820 66','wait','focus 2','context')
    foreach ($item in 'Open','Terminal','Editor','Compress') {
        if ($state.choices -notcontains $item) { throw "Missing menu action $item" }
    }
    if ($state.choices -contains 'Open in WSL' -or ($WslFolder -and $state.choices -notcontains 'Copy Linux path')) {
        throw 'Unexpected WSL menu actions'
    }
    [IO.File]::WriteAllText((Join-Path $remote 'changed.txt'), 'outside edit')
    $state = Read-WorkbenchState @('key Escape','wait 5000')
    if ($state.panes[1].rows -ne 2 -or $state.panes[1].cursor -ne $file) { throw 'Refresh or selection failed' }
    $null = Read-WorkbenchState @('copy','focus 1',"cd $back",'wait','paste')
    if ([IO.File]::ReadAllText((Join-Path $back $file)) -ne 'round trip') { throw 'Transfer failed' }
    [IO.File]::WriteAllText((Join-Path $local 'config.json'), '{"quickActions":[]}')
    $state = Read-WorkbenchState @('wait 1000',"select $file",'context')
    if ($state.choices -notcontains 'Open' -or ($state.choices -match '^(Terminal|Editor|Compress|Decompress)$')) {
        throw 'Empty quickActions did not hide the default icons'
    }
    $state = Read-WorkbenchState @('key Escape','preview on','wait',"select $file")
    if ($state.preview -ne 'text') { throw 'Unicode filename preview failed' }
    $state = Read-WorkbenchState @('compress','wait',"select $file.zip")
    if ($state.preview -ne 'archive') { throw 'Unicode ZIP preview failed' }
    $null = Read-WorkbenchState @('decompress')
    $extracted = Join-Path (Join-Path $back "$file.zip.extracted") $file
    if ([IO.File]::ReadAllText($extracted) -ne 'round trip') { throw 'Unicode ZIP round trip failed' }
    Write-Host 'Host integration checks passed'
} finally {
    if ($app -and !$app.HasExited) {
        $app.StandardInput.Close()
        if (!$app.WaitForExit(5000)) { $app.Kill() }
    }
    foreach ($dir in $remote,$local) {
        if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force }
    }
}
