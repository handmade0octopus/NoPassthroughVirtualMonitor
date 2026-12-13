# Compile only. Neither building nor packaging touches the installed tray.
$ErrorActionPreference = 'Stop'
$build = Join-Path (Split-Path $PSScriptRoot) 'build'
$null = New-Item -Path $build -ItemType Directory -Force
Push-Location -LiteralPath $PSScriptRoot
try {
    & windres.exe -i TVMonitor.rc -O coff -o "$build\TVMonitor.o"
    if ($LASTEXITCODE) { throw 'Tray resource build failed.' }
    & g++.exe -std=c++17 -Os -Wall -Wextra -Werror -static -s -municode -mwindows `
        TVMonitor.cpp Preferences.cpp Stats.cpp Telemetry.cpp Stream.cpp Receiver.cpp Profile.cpp Firewall.cpp `
        "$build\TVMonitor.o" -lcfgmgr32 -lgdi32 -lole32 -loleaut32 -luuid -lruntimeobject -lshlwapi `
        -lcrypt32 -lsecur32 -lws2_32 -lbcrypt -liphlpapi -lpsapi -o "$build\NP Virtual Monitor.exe"
    if ($LASTEXITCODE) { throw 'Tray build failed.' }
} finally {
    Pop-Location
}
