# Agent handoff — NP Virtual Monitor

## Purpose and status

This directory is the complete, anonymized source project for sending an
**additional Windows display and independent application audio** to a Linux
HDMI output. Keep the existing physical monitors usable. The client sees an
ordinary extended desktop; normal keyboard and mouse forwarding is supported.
Application-specific launchers, game configuration and hypervisor maintenance
are outside this project.

Read [README.md](README.md) for the user experience, [SETUP.md](SETUP.md) for
provisioning and rollback, and [PROTOCOL.md](PROTOCOL.md) before editing either
side of the control channel. The authenticated wake path is **implemented and
deployed**. Do not start by rebuilding it or re-pairing a working installation.
There is no dependency on a particular checkout location, private SSH alias,
machine name, subnet, TV vendor or hypervisor.

### First five minutes in a new session

1. Inspect the source and working tree before editing. A source change does
   **not** update an installed copy. Never assume the receiver is idle.
2. In Windows PowerShell 5.1, use the following read-only checks. Piping status
   to `Out-String` avoids a GUI dialog. Running the EXE **without arguments
   toggles the display**.

   ```powershell
   $root = "$env:LOCALAPPDATA\NoPassthroughVirtualMonitor"
   $app = "$root\bin\NP Virtual Monitor.exe"
   if (Test-Path $app) { & $app --status | Out-String }
   Get-ChildItem "$root\bin" -ErrorAction SilentlyContinue
   ```

3. The private `settings.json` beside `bin` locates the real host directory,
   receiver address/port, endpoint name, display ID and firewall prefix.
   Existing installations may use a different portable host directory than
   the example. Inspect only the fields needed; keep private values out of
   source, examples, screenshots and reports.
4. When **off**, `& $app --check | Out-String` exercises TLS and authentication
   without creating a screen or starting Sunshine. While streaming the single
   listener is occupied. On Linux check `systemctl status npvm.socket
   npvm.service npvm-display.service --no-pager`. Idle = socket listening,
   both services inactive, tray running, no Parsec monitor.
5. Administration is separate from the product protocol. Use the operator's
   existing access or a local Linux console for installation and diagnostics.
   A setup code is a secret. Never print it in an agent transcript, store it
   in this tree, or put it on a command line. Keep keys, logs, DPAPI blobs,
   local addresses, device IDs, host credentials and paired profiles private.

## Code map and invariants

| Path | Responsibility / constraints |
|---|---|
| `windows/TVMonitor.cpp` | Single-instance Win32 tray, messages, stop event, session thread and Parsec driver IOCTLs. Hold the slot with a separate ~70 ms heartbeat during UI, mode changes and shutdown. Remove only the acquired slot. |
| `windows/TVMonitor.rc`, `resource.h`, `TVMonitor.manifest`, `artwork/` | About dialog, icon and version. Keep About modeless. Release names and installer metadata come from the tray version resource. |
| `windows/Build-Tray.ps1`, `Build-Release.ps1`, `Setup.iss` | Compile-only build, per-user Windows installer and Linux archive. Package only explicit public inputs. Keep the settings, enrollment and portable host intact on upgrade/removal. |
| `windows/Stream.cpp` | Private job for Sunshine. Verify current stdout, pin the certificate, restore and route audio immediately before `OPEN`, watch for `CLIENT CONNECTED`. Close the receiver before interrupting Sunshine. Never persist verbose frame data. |
| `windows/Preferences.cpp` | Per-user Startup link, Core Audio endpoint visibility and per-app policy. Only bind a unique active non-default playback endpoint. IDs are case-sensitive in Sunshine. Internal Windows COM interface layout is version-sensitive. |
| `windows/Stats.cpp`, `Telemetry.cpp` | Modeless stats and hover summary. Sample distinct sent frames, process CPU/RAM, adapter upload, optional NVML latency and control RTT. Never report NVML FPS as stream FPS. |
| `windows/Receiver.cpp`, `receiver/control.py` | Two ends of `NPVM/1`. DPAPI, Schannel, certificate pin, token, bounded requests, headless pairing and heartbeat. Change both sides and the protocol spec together for wire changes. |
| `windows/Profile.cpp`, `*.example.json`, `sunshine.conf`, `apps.json` | Private settings, capture verification and public templates. `TV` is the exact app name expected by the client. The production device ID is passed at launch. |
| `windows/Install-Tray.ps1`, `Firewall.cpp` | Developer installation and scoped administrator firewall rules. The installed app is native C++; no script runtime. No compiled binaries or drivers in source. |
| `receiver/install.sh`, `npvm.socket.in`, `npvm.service` | Local provisioning and systemd activation. PID 1 owns the listening socket; an unprivileged worker authenticates one lease. Only fixed unit actions run with elevated privileges. |
| `receiver/npvm-display.service`, `display`, `display.example.conf` | tty8 / Xorg :8 via PAM and logind, HDMI timing, minimal window manager, ALSA routing and Moonlight. Preserve LF endings. |

### Changes that can quietly break the experience

- **Display isolation:** require exactly one additional, active, non-primary
  Parsec screen (`PSC` / `CDD0`). Never assume `DISPLAYn` is stable. Check
  the configured ID, 4K dimensions, HEVC encoder and **all** reported DXGI
  offsets relative to the desktop's top-left, including negative layouts.
  A mismatched or unparseable Sunshine log must prevent `OPEN`.
- **Audio isolation:** pin `audio_sink` and `virtual_sink` to the same active
  render ID. Set Sunshine's per-process playback preference **before** waking
  Moonlight. Keep `--audio-on-host`. Without these together, Sunshine can
  move the user's system-wide audio defaults. Loopback uses the playback
  device; it does not require an enabled virtual microphone.
- **Seat and teardown:** Xorg needs the controlling VT and a window manager
  for SDL fullscreen. Stop the Moonlight child first; an `ExecStop` attached
  directly to tty8 can hang up Xorg too early. The service manager stops
  the fixed display unit even if the control process dies. The tray's private
  job is the last resort for child cleanup, not the normal shutdown path.
- **Hardware:** never force an unadvertised HDMI modeline. The optional CTA
  VIC 97 workaround requires a unique EDID path and explicit opt-in. A
  running HDMI PCM can still have a muted IEC958 switch. Input quirks belong
  in the local `/etc/X11/npvm.conf`, scoped to the affected device and seat.
- **Trust boundary:** no remote shell, arbitrary service names, arbitrary
  host addresses or general command execution. Keep Sunshine encrypted,
  UPnP off, management PC-only, and both sides limited to the intended peer.
  Never copy a runtime directory into the source tree.

## Build, test, and hand back

Use **Windows PowerShell 5.1** with MSYS2 UCRT64 `g++` and `windres` on PATH. A compile-only
check from the project root, without changing the running installation:

```powershell
.\windows\Build-Tray.ps1
Get-ChildItem .\windows\*.ps1 | ForEach-Object {
  $errors = $null
  $null = [Management.Automation.Language.Parser]::ParseFile($_.FullName, [ref]$null, [ref]$errors)
  if ($errors) { throw $errors }
}
```

On Linux, from `receiver/`, run `bash -n display`, `bash -n install.sh`,
`bash -n setup-code` and `python3 -m py_compile control.py`. The installer
renders and validates the units with `systemd-analyze verify`. When transporting
scripts from Windows, preserve LF; avoid a PowerShell text pipe that inserts
CRLF. `.\windows\Build-Release.ps1` builds the release with Inno Setup 6.7.3.
Exit the tray before upgrading via the installer or `.\windows\Install-Tray.ps1`;
changing the Linux files requires running `install.sh` on the receiver.

For changes to the live path, record the initial state and restore it:

1. Check auth while idle. A wrong fingerprint or token must not activate HDMI.
2. `--local` should add exactly one extended 4K60 monitor; `--off` removes it.
   Check cancellation and duplicate launches if the tray changed.
3. `--on` should add the screen, start the receiver, then turn green. Verify
   the **captured** display, Linux scanout, hardware decoder, stereo sink,
   ALSA PCM and digital switch separately. Compare all six Windows role IDs
   before/during/after with Core Audio `GetDefaultAudioEndpoint` (flows 0,1;
   roles 0,1,2) without printing the IDs. Check that a managed endpoint stays
   hidden during local-only mode, pairing, capture verification and early
   cancellation. An idle exit keeps it hidden; uninstall restores it.
4. `--off` should return to the initial physical displays, no private host,
   both Linux services inactive, tty1 and the listening socket. An unexpected
   control loss must release the seat as well. Check reconnect after lifecycle
   changes. Do not leave a test stream running.

**0.2.0 verification:** the native installer migrated the old shortcuts and the
receiver archive was installed on paired hardware. Both kept their settings and
identities. Verified sign-in on/off across upgrades, desktop toggle, modeless
stats, sender FPS under motion, positive and negative authentication, capture
rejection, cancellation, 4K60, 48 kHz stereo, all six audio defaults and delayed
playback visibility. Forced control shutdown, reconnect and normal disconnect
returned to the idle seat with both services inactive. A separate installer
sandbox covered fresh settings, task
overrides, upgrades and removal. Enrollment round-tripped a synthetic code;
firewall objects were validated without replacing the working rules. Fresh
pairing on a clean machine and non-AMD receivers are separate tests.

**Next useful work:** package the receiver for Debian with configuration
preservation, add a hardware preflight and automate virtual display selection
without ever falling back to a physical monitor. Keep the profile intentionally
narrow until other GPU, HDMI and OS combinations have evidence.
