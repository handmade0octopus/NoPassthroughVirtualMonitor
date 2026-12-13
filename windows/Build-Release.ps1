# Windows PowerShell 5.1, MSYS2 UCRT64, Inno Setup 6.7.3 and Windows tar.exe.
param([string]$ISCC)
$ErrorActionPreference = 'Stop'
if (!$ISCC) {
    $ISCC = @((Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source,
              "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
              "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") |
        Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
}
if (!$ISCC) { throw 'Install Inno Setup 6.7.3 or pass -ISCC with the path to ISCC.exe.' }
$ISCC = (Resolve-Path -LiteralPath $ISCC).Path
& "$PSScriptRoot\Build-Tray.ps1"
Push-Location -LiteralPath (Split-Path $PSScriptRoot)
try {
    $version = (Get-Item -LiteralPath 'build\NP Virtual Monitor.exe').VersionInfo.ProductVersion
    if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Missing tray version resource.' }
    $setup = "NP-Virtual-Monitor-Setup-$version-x64.exe"
    $archive = "npvm-receiver-$version.tar.gz"
    $files = @('receiver/control.py','receiver/display','receiver/display.example.conf',
               'receiver/install.sh','receiver/npvm-display.service','receiver/npvm.service',
               'receiver/npvm.socket.in','receiver/setup-code')
    foreach ($file in $files) {
        if ((Get-Content -LiteralPath $file -Raw).Contains("`r")) { throw "Expected LF endings in $file." }
    }
    & $ISCC /Q 'windows\Setup.iss'
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath "dist\$setup")) { throw 'Windows installer build failed.' }
    & "$env:SystemRoot\System32\tar.exe" --format ustar --uid 0 --gid 0 --uname root --gname root `
        --no-xattrs --no-acls --no-fflags -czf "dist\$archive" LICENSE SETUP.md PROTOCOL.md @files
    if ($LASTEXITCODE) { throw 'Receiver packaging failed.' }
    $checksums = foreach ($file in $setup, $archive) {
        (Get-FileHash -Algorithm SHA256 -LiteralPath "dist\$file").Hash.ToLowerInvariant() + "  $file"
    }
    ($checksums -join "`n") + "`n" | Set-Content -LiteralPath 'dist\SHA256SUMS' -NoNewline -Encoding ASCII
    $checksums
} finally {
    Pop-Location
}
