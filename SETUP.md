# NP Virtual Monitor — provisioning and operation

No Passthrough Virtual Monitor by [sorek.uk](https://sorek.uk/).

**Just ran NP Virtual Monitor Setup?** If your Linux receiver is ready, go to
[Windows sender](#2-windows-sender), step 3. To reopen this guide, right-click
the tray icon and choose **About NP Virtual Monitor → Setup guide**.

**Already paired?** See [updates and rollback](#updates-and-rollback) or
[diagnostics](#diagnostics). No new setup code is needed for an upgrade.

Use your own reserved LAN addresses in place of sender `192.0.2.10` and
receiver `192.0.2.20` below. Windows setup commands use Command Prompt (`cmd.exe`).
PowerShell is only used by the optional source build scripts.

## 1. Linux HDMI receiver

Tested on Debian 13 amd64, systemd 257, Python 3.13 and Moonlight Qt 6.2.0.
The host must own its GPU, HDMI audio and a free local seat. This setup
temporarily switches the console to tty8, uses Xorg :8 and returns to tty1.
It does not rebind GPUs, change boot modules or manage any VMs.

As root, install the required tools and the right GPU drivers. Example for
AMD Mesa on Debian:

```sh
apt install python3 openssl procps kbd util-linux libpam-systemd \
  xserver-xorg-core xserver-xorg-input-libinput xinit xauth x11-xserver-utils \
  matchbox-window-manager xvfb edid-decode alsa-utils mesa-va-drivers mesa-vulkan-drivers
```

Obtain the official [Moonlight Qt AppImage](https://github.com/moonlight-stream/moonlight-qt/releases).
Extract it **as a regular user** using `--appimage-extract` in an empty
directory. Install the complete `squashfs-root` tree, including symlinks, as
root-owned `/opt/npvm/moonlight` with executable `AppRun`. Keep the bundled
libraries and launcher together. The display script expects the extracted
launcher, not a desktop Flatpak or an AppImage needing FUSE.

Extract the receiver release archive with `tar -xzf npvm-receiver-<version>.tar.gz`
or copy the source `receiver/` directory to Linux with LF line endings. Do
not use `/opt/npvm` as staging. From the `receiver/` directory, as root:

```sh
bash install.sh 192.0.2.20 192.0.2.10 47992
ls -l /dev/snd/by-path/
aplay -l
ls /sys/class/drm/*HDMI*/status
```

The installer creates the `npvm` service account, `/var/lib/npvm` private
profile and a root-only `/etc/npvm` directory. It installs two static services
and enables **only** `npvm.socket`. If a host firewall is present, allow
inbound TCP 47992 from the sender only. The port is configurable.

Edit `/etc/npvm/display.conf` as root:

| Setting | How to choose |
|---|---|
| `AUDIO_CONTROL` | Required. The stable `/dev/snd/by-path/…` symlink to the HDMI `controlC*` node. Card numbers can change at boot. |
| `AUDIO_PCM` | Required. Device number on that card from `aplay -l`. Verify it belongs to the connected HDMI port. |
| `AUDIO_SWITCH` | Optional. `amixer -c CARD scontrols` lists controls. Set e.g. `IEC958,0` only for the correct digital output. |
| `HDMI_OUTPUT` | XRandR connector name. Empty selects the only connected HDMI output. Multiple HDMI outputs require an explicit choice. |
| `CTA97_EDID` | Optional path or glob for this connector's DRM EDID. Use only when Xorg omits 4K60 and `edid-decode` shows VIC 97. Must match one file. |
| `LIBVA_DRIVER_NAME`, `VK_DRIVER_FILES` | Optional overrides for the installed GPU stack. See `display.example.conf`. |

The file uses systemd `EnvironmentFile` syntax. It is not a shell script.
The Xorg input file `/etc/X11/npvm.conf` is local to this session. A broken
input device should be filtered by device and axis there, not globally.

## 2. Windows sender

Tested with Windows 11 x64, Parsec
Virtual Display Adapter 0.45, portable Sunshine 2026.914.233613 and NVENC.

1. Install the signed Parsec virtual display driver and, for separate audio,
   [VB-CABLE](https://vb-audio.com/Cable/) (tested Pack 46, driver 3.5.2.0).
   Rename the stereo **CABLE Input** playback endpoint to **TV** if using
   the example. Use its full Windows friendly name in settings. The recording
   endpoint and multichannel playback endpoint are not needed.
2. Extract [Sunshine's portable Windows release](https://github.com/LizardByte/Sunshine/releases)
   to `%LOCALAPPDATA%\NoPassthroughVirtualMonitor\host` so it contains
   `sunshine.exe`. Use a dedicated copy. A second Sunshine process cannot own
   the same listening ports.
3. Run `NP-Virtual-Monitor-Setup-<version>-x64.exe` as the interactive user. Enter the
   receiver's IPv4 address and control port, or fill these in later. Choose
   whether to start at sign-in and create a desktop toggle. On the final page
   leave **Start NP Virtual Monitor disconnected** checked. The installer also adds a
   Start menu shortcut. If you installed it earlier, complete steps 1–2 first.

   Open Command Prompt as the same user. Define the following variables
   for the remaining commands:

   ```bat
   set "root=%LOCALAPPDATA%\NoPassthroughVirtualMonitor"
   set "app=%root%\bin\NP Virtual Monitor.exe"
   "%app%" --status
   ```

   Check for `Tray: running` and `TV stream: off`. Start **NP Virtual Monitor** from
   the Start menu if stopped. For a new profile, Setup creates `settings.json`
   and seeds missing `sunshine.conf` and `apps.json` files in `host\config`.
   If that folder already had a configuration, compare it with
   `%root%\bin\templates` before continuing. The templates require encryption,
   disable UPnP, keep the management UI local and define the `TV` app.

   **Building from source instead?** See [source install](#source-install)
   below for the equivalent of this step.
4. Obtain the Sunshine **device ID** of the new virtual screen. First run
   `"%app%" --local`. In Windows Display settings ensure that this is a separate
   extended, non-primary 4K60 display. A cloned or primary display is rejected.
   While it is attached, start Sunshine once, bound to loopback, from a
   separate Command Prompt window:

   ```bat
   cd /d "%LOCALAPPDATA%\NoPassthroughVirtualMonitor\host"
   sunshine.exe bind_address=127.0.0.1
   ```

   Finish Sunshine's first-run admin setup locally if prompted. After it lists
   the available displays, stop it with **Ctrl+C**. In the original window:

   ```bat
   "%app%" --discover
   "%app%" --off
   ```

   `--discover` reads the manual Sunshine log and reports the ID only for one
   non-primary 4K Parsec screen. Press **Ctrl+C** in the result dialog to copy
   its text. Check the playback name in **Settings → System → Sound**.
5. Run `notepad "%root%\settings.json"`. Set `DisplayId` to that GUID, including
   braces, `ReceiverAddress` and `ReceiverPort` to the listener, and
   `AudioEndpoint` to the exact dedicated playback name or `""` for video only.
   Point `HostDirectory` to the directory containing `sunshine.exe` if different.
   Keep `FirewallPrefix` unique and stable; removing rules uses the same prefix.
6. In an **administrator** Command Prompt as that same user, run:

   ```bat
   "%LOCALAPPDATA%\NoPassthroughVirtualMonitor\bin\NP Virtual Monitor.exe" --firewall
   ```

   This allows only the configured receiver to reach the portable
   host's TCP 47984, 47989, 48010 and UDP 47998–48000, 48002, 48010.
   Check for broader pre-existing Sunshine rules. Return to the regular
   Command Prompt window for enrollment.

## 3. Enroll the control channel, then pair the media client

These are two independent identities:

1. On the receiver, as root, use `/opt/npvm/setup-code` in a **private**
   terminal. Transfer the single line to the secure prompt in
   `"%app%" --enroll`. It contains a pinned certificate digest
   and a reusable secret. Do not pass it as a CLI argument or save it in a
   transcript. Windows encrypts it as `receiver.dpapi` for the current user.
2. While disconnected, run `"%app%" --check`. It should report
   authenticated control without starting Xorg.
3. For a **new** Moonlight profile, run `"%app%" --pair`. The tray starts
   Sunshine in PIN mode and sends the temporary PIN over the authenticated
   control channel. Linux runs Moonlight under Xvfb and verifies that it can
   list the `TV` app. Allow up to a minute; the Qt success dialog can linger.
   Check `type "%root%\session.log"` for confirmation. An
   existing paired profile only needs control enrollment.
4. Select the HDMI input, run `"%app%" --on`, check `"%app%" --status`,
   then `"%app%" --off`. A command posts to the tray; startup is asynchronous.

## Tray controls

- Left-click or right-click the tray icon to open the menu, then choose
  **Connect TV** or **Disconnect TV**. The desktop shortcut toggles directly.
  Amber means starting or stopping; hover to see **Starting Sunshine** or
  **Waiting for Moonlight**. Choose **Cancel connection** during startup to cancel. Green indicates
  that Sunshine reported the connection. The Start menu shortcut starts the
  tray disconnected. **Start with Windows** controls your Startup shortcut.
- **Live stats** (`--stats`) shows sender frames per second, NVENC encode time
  if available, control RTT, elapsed time, host CPU and memory and total adapter
  upload. Hover over the tray icon for a summary. A dash means no fresh reading.
  The sender cannot measure TV panel delay or receiver-rendered FPS this way.
- With the TV connected, route individual apps in **Settings → System → Sound →
  Volume mixer**. While disconnected, **Hide TV audio when disconnected**
  binds to the configured active playback endpoint. It must be unique and not
  a default. It stays hidden through local-only mode, pairing and host startup.
  It is restored just before requesting a receiver session and hidden again
  after disconnect, even if you exit the tray. Apps may use another output
  while it is disabled. Clear the checkbox before renaming or replacing the
  device. To recover manually, enable it in **Sound → All sound devices**.

## Source install

For a fresh profile without the installer, put MSYS2 UCRT64 `g++` and
`windres` on PATH. Run in Windows PowerShell 5.1 from the source project root after steps 1–2 on
Windows. These commands assume a new, dedicated Sunshine directory.

```powershell
$root = "$env:LOCALAPPDATA\NoPassthroughVirtualMonitor"
$hostDir = "$root\host"
$tools = "$root\bin"
$app = "$tools\NP Virtual Monitor.exe"
New-Item -ItemType Directory -Path "$hostDir\config" -Force | Out-Null
Copy-Item .\windows\sunshine.conf,.\windows\apps.json "$hostDir\config\"
Copy-Item .\windows\settings.example.json "$root\settings.json"
.\windows\Install-Tray.ps1
& $app --status | Out-String
```

Open Command Prompt, set `root` and `app` as in step 3 and continue at step 4 of
[Windows sender](#2-windows-sender).

## Diagnostics

| Symptom | Check |
|---|---|
| Tray missing | `--tray` starts it without connecting. Desktop shortcut toggles. `--exit` disconnects and quits. |
| Version or setup help | Choose **About NP Virtual Monitor** in the tray menu or run `"%app%" --about`. |
| Slow start | `type "%root%\session.log"` gives elapsed milliseconds from the start of the Windows worker. Look for Sunshine capture verification, receiver startup and the media connection. |
| Authentication fails | Test while idle. Confirm the sender's routed IPv4 matches `/etc/npvm/peer.conf`, the port matches, and the certificate/token were enrolled by this Windows user. |
| Wrong or missing display | Check `session.log` for capture verification. The tray reads the host's private output pipe; it does not write verbose frame logs to disk. Repeat the manual discovery step after driver changes. Never bypass capture checks. |
| Client starts but no image | Verify the `TV` app, pairing, firewall scope, active HDMI input, Xorg log and hardware HEVC decoder. |
| 60 fps stream looks like 30 Hz | Compare the actual XRandR `*` mode with Moonlight's stream mode and the sink EDID. |
| Silent TV | Check the app assignment, `Dedicated playback confirmed` in `session.log`, HDMI PCM `hw_params`, digital switch, then the TV's volume. |

Linux diagnostics, as root. Use the XRandR command only during a session:

```sh
systemctl status npvm.socket npvm.service npvm-display.service --no-pager
journalctl -b -u npvm.service -u npvm-display.service --no-pager -n 40
runuser -u npvm -- env DISPLAY=:8 XAUTHORITY=/var/lib/npvm/.Xauthority xrandr --current
journalctl -b _UID="$(id -u npvm)" -o cat --no-pager |
  grep -E 'Video stream is|Renderer .*chosen|Frame pacing:|Audio stream has|^Frames dropped|^Average decoding time:' | tail -12
```

PAM may put the graphics process in a session scope; the UID-filtered journal
then contains media diagnostics missing from `journalctl -u`. Keep raw logs
private. A static desktop may have a low rendered frame count; use sustained
motion for a frame-rate test.

## Updates and rollback

- On Windows, exit the tray, then run the new installer as the
  same user. This also upgrades a source installation. Settings, enrollment,
  host configuration and pairing stay in place. To roll back to the old app
  name, clear audio hiding, exit, uninstall the current tray and run the prior
  installer. For source builds, back up `bin` privately before running
  `.\windows\Install-Tray.ps1` again.
- Disconnect before running `bash install.sh RECEIVER_IPV4 SENDER_IPV4 [PORT]`
  again. It preserves the credential, Moonlight profile, device settings and
  local Xorg file. Reinstall the previous source to roll back. If addresses
  change, update both configurations and reapply the Windows firewall rules.
- To revoke the wake credential, disconnect, stop the socket, replace
  `/etc/npvm/token` as root with `openssl rand -hex 32` under umask `077`,
  restart the socket, and import the new setup code. To revoke media access
  separately, remove that paired client in Sunshine.
- To retire: clear audio hiding, restore app audio assignments and exit the
  tray. Run `"%LOCALAPPDATA%\NoPassthroughVirtualMonitor\bin\NP Virtual Monitor.exe" --remove-firewall`
  elevated. Then uninstall **NP Virtual Monitor** in **Settings → Apps → Installed apps**.
  For a source installation, run `.\windows\Install-Tray.ps1 -Remove` to
  remove the shortcuts. As root on Linux run
  `systemctl disable --now npvm.socket` and
  `systemctl stop npvm.service npvm-display.service`. This leaves private
  state and separately installed software available for recovery. No GPU
  rebinding or hypervisor reboot is part of removal.
