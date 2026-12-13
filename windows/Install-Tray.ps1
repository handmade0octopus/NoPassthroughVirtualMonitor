# Developer install. The installed tray, setup commands and shortcuts are native.
param([switch]$Remove, [string]$PreviousDirectory)
$ErrorActionPreference = 'Stop'
$bin = Join-Path $env:LOCALAPPDATA 'NoPassthroughVirtualMonitor\bin'
$exe = Join-Path $bin 'NP Virtual Monitor.exe'
$oldExe = Join-Path $bin 'TV Monitor.exe'
$shell = New-Object -ComObject WScript.Shell
if (Get-Process 'NP Virtual Monitor','TV Monitor' -ErrorAction SilentlyContinue) { throw 'Exit the tray before installing.' }
$legacy = @()
$startAtSignIn = !(Test-Path -LiteralPath $exe) -and !(Test-Path -LiteralPath $oldExe)
$links = foreach ($location in 'Startup','DesktopDirectory','Programs') {
    $dir = [Environment]::GetFolderPath($location)
    $argsText = if ($location -eq 'DesktopDirectory') { '' } else { '--tray' }
    $old = Join-Path $dir 'TV Monitor.lnk'
    if (Test-Path -LiteralPath $old) {
        $prior = $shell.CreateShortcut($old)
        if ($prior.Arguments -eq $argsText -and ($prior.TargetPath -eq $oldExe -or
            ($PreviousDirectory -and $prior.TargetPath -eq (Join-Path $PreviousDirectory 'TV Monitor.exe')))) {
            $legacy += $old
            if ($location -eq 'Startup') { $startAtSignIn = $true }
        }
    }
    $file = Join-Path $dir 'NP Virtual Monitor.lnk'
    $link = $shell.CreateShortcut($file)
    if (Test-Path -LiteralPath $file) {
        if ($link.Arguments -ne $argsText -or ($link.TargetPath -ne $exe -and
            (!$PreviousDirectory -or $link.TargetPath -ne (Join-Path $PreviousDirectory 'NP Virtual Monitor.exe')))) {
            throw "The existing shortcut points to another application: $file"
        }
        if ($location -eq 'Startup') { $startAtSignIn = $true }
    }
    $link.Arguments = $argsText
    $link
}
if ($Remove) {
    if (Test-Path -LiteralPath $exe) {
        & $exe --release-audio | Out-Null
        if ($LASTEXITCODE) { throw 'Could not restore playback. Check Sound settings.' }
    }
    foreach ($link in $links) {
        if (Test-Path -LiteralPath $link.FullName) { Remove-Item -LiteralPath $link.FullName }
    }
    foreach ($old in $legacy) { Remove-Item -LiteralPath $old }
    return
}
& "$PSScriptRoot\Build-Tray.ps1"
$null = New-Item -ItemType Directory -Path $bin -Force
Copy-Item -LiteralPath "$PSScriptRoot\..\build\NP Virtual Monitor.exe" -Destination "$exe.new"
Copy-Item -LiteralPath "$PSScriptRoot\..\LICENSE" -Destination "$bin\LICENSE.txt"
Copy-Item -LiteralPath "$PSScriptRoot\..\SETUP.md" -Destination "$bin\SETUP.txt"
Move-Item -LiteralPath "$exe.new" -Destination $exe -Force
foreach ($link in $links) {
    if ($link.FullName -eq $links[0].FullName -and !$startAtSignIn) { continue }
    $link.TargetPath = $exe
    $link.WorkingDirectory = $bin
    $link.IconLocation = "$exe,0"
    $link.Description = if ($link.Arguments) { 'Start NP Virtual Monitor disconnected' } else { 'Toggle NP Virtual Monitor' }
    $link.Save()
}
foreach ($old in $legacy) { Remove-Item -LiteralPath $old }
if (Test-Path -LiteralPath $oldExe) {
    foreach ($file in 'Stream.ps1','Settings.ps1','TVAudio.cs','Receiver.cs','Stats.cs',
                      'Allow-TVStream.ps1','Import-Receiver.ps1','Test-Receiver.ps1','TV Monitor.exe') {
        $path = Join-Path $bin $file
        if (Test-Path -LiteralPath $path -PathType Leaf) { Remove-Item -LiteralPath $path }
    }
}
Start-Process -FilePath $exe -ArgumentList '--tray'
