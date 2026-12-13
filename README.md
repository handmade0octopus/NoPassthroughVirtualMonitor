<img align="right" src="windows/artwork/monitor.png" width="96" alt="">

# NP Virtual Monitor

**No Passthrough Virtual Monitor** · Created by [sorek.uk](https://sorek.uk/).

[Download the Windows installer and Linux receiver](https://github.com/handmade0octopus/NoPassthroughVirtualMonitor/releases/latest) · [Setup guide](SETUP.md)

## Foreword

Does passthrough for your Ryzen iGPU keep failing?

Does your NAS conveniently live right under your TV? Are you tired of setting
up VMs just to show your wife something from your gaming PC or play a game
with your kid?

If that sounds weirdly specific, that's exactly why I built this.

The same idea works at a desk. If you've got a spare monitor plugged into
your Proxmox or Debian server, you can use it as an extra screen for your
Windows PC without spinning up another VM.

## The App

NP Virtual Monitor extends your Windows desktop to a **4K TV or monitor**
connected to a Linux machine over HDMI. Drag a window onto that screen and
keep using your PC's existing monitors and speakers. If the display supports
HDMI audio, you can send just that app's sound to it.

The same tray commands work for either display: **Connect TV** adds the
screen to Windows and **Disconnect TV** removes it.

Linux owns the HDMI port and GPU throughout. It needs neither a desktop at boot
nor a VM. Only a systemd socket listens between sessions. **Connecting,
disconnecting and pairing do not require SSH.** The installed Windows app
is native C++, including enrollment, firewall setup and the connection test.
It does not launch PowerShell or compile helper code.

The tested profile is Windows 11 x64 with NVENC and Debian 13 with AMD VAAPI,
a wired IPv4 LAN and a 4K HDMI display.

## Install

1. **Linux:** extract `npvm-receiver-<version>.tar.gz`. Follow the
   [receiver instructions](SETUP.md#1-linux-hdmi-receiver) to install Moonlight,
   select the HDMI output and enable the wake socket.
2. **Windows:** install the Parsec display driver, portable Sunshine and,
   for independent audio, a dedicated playback device. Run
   `NP-Virtual-Monitor-Setup-<version>-x64.exe` as your usual Windows user.
3. Follow the [sender setup](SETUP.md#2-windows-sender) to select the virtual
   monitor, allow the receiver through the firewall and pair it. The installer
   includes the guide and setup tools. No compiler is required on the sender.

**Already paired?** Exit the tray and run the installer. It migrates the old
shortcuts and keeps the current sign-in choice, settings, credentials and
custom Sunshine location. Start the tray and choose **Connect TV** from its menu.

[Setup and removal](SETUP.md) · [Wake protocol](PROTOCOL.md) · [MIT license](LICENSE)

## What runs where

```text
Windows                                           Linux
NP Virtual Monitor.exe ──── pinned TLS lease ──► systemd socket
     │                                              │ OPEN
     ├─ Parsec VDD: extended 3840×2160               ▼
     │             └────────┐                  Xorg + Matchbox
     └─ dedicated playback ─┴─► Sunshine ◄──── Moonlight connects
                                NVENC   ═════► VAAPI → HDMI display
                                stereo  ═════► ALSA  → HDMI audio
                                input   ◄───── keyboard / mouse
```

- **Our code** manages the Windows display lifetime, capture verification,
  audio routing, tray UI, authenticated wake and cleanup, and on-demand Linux
  graphics session.
- **Existing software** supplies the [Parsec virtual display driver](https://parsec.app/),
  [VB-CABLE](https://vb-audio.com/Cable/), [Sunshine](https://github.com/LizardByte/Sunshine),
  [Moonlight Qt](https://github.com/moonlight-stream/moonlight-qt), hardware
  codecs, Xorg and ALSA. Install these separately.
- **Why a wake protocol?** Moonlight is the client. It must be running before
  it can request a Sunshine stream. After checking the capture and audio,
  Windows sends a small authenticated `OPEN` request. Linux starts Moonlight,
  which then connects back to Sunshine. Media never travels through the wake
  socket. This wakes an application on a running machine, not a powered-off host.

## Everyday operation

1. On your TV or monitor, select the HDMI input connected to the Linux receiver.
   **NP Virtual Monitor** starts grey and disconnected. Left-click or
   right-click the tray icon to open the same menu.
   **Start with Windows** controls sign-in startup.
2. Choose **Connect TV**. Amber means starting or stopping; choose **Cancel
   connection** during startup to cancel. Green means Sunshine reported a
   connected client. The optional desktop shortcut toggles the display directly.
3. Move a window with **Win+Shift+Left/Right** or drag it across the desktop.
   Windows remembers placement and scaling. The display number can change.
4. For sound, start playback and use **Settings → System → Sound → Volume mixer**
   to send that application to the dedicated playback endpoint. Window position
   does not select audio. **Win+Ctrl+V** changes the global output if desired.
5. Open the tray menu and choose **Disconnect TV** or **Exit NP Virtual Monitor**.
   While disconnected, check **Hide TV audio when disconnected** to remove the
   dedicated playback endpoint from active outputs between sessions. Clear the
   checkbox to restore it. Windows may fall back to another output for apps
   assigned to a disabled device.

Choose **Live stats** for session duration, a one-minute sender FPS graph,
NVENC encode time when available, control round-trip time, Sunshine CPU and
memory, and upload on the selected adapter. Hover over the icon for a compact
readout. FPS counts distinct frames reported sent by Sunshine; it can drop on
a still desktop. It is not the HDMI refresh rate or the number rendered by
Moonlight. Control RTT measures a `KEEP` exchange, not input-to-screen latency.
Adapter upload includes traffic from other apps.

**About NP Virtual Monitor** opens the installed version, setup guide and MIT
license. The Start menu shortcut starts the tray disconnected.

The worker selects the virtual screen only. It refuses an existing, shared or
primary Parsec display, or an unverified capture. If the configured playback
device is missing, the sender requests video only. A failed audio route
verification stops startup instead of capturing a different device.

The tray starts a private Sunshine process for each connection. It checks
the selected display, encoder and certificate before restoring managed audio,
then verifies the per-app route immediately before requesting the Linux session.
Moonlight still has to start and connect. The private `session.log` shows
elapsed milliseconds for these steps.

## Current limits and evidence

One sender, one receiver, one HDMI display at a time. The profile requests
3840×2160 at 60 Hz, HEVC, 80 Mb/s, SDR and stereo. The TV or monitor must
support 3840×2160 over HDMI. The receiver prefers 60 Hz and can fall back to
30 Hz even when the stream is 60 fps. It logs the selected timing. This
build assumes a dedicated Linux seat and returns to tty1 after use.

The socket-activated path was tested with a third Windows monitor, HEVC
NVENC, VAAPI, 60 Hz HDMI scanout and 48 kHz stereo. All six Windows playback
and recording role defaults survived connect and disconnect. An earlier
sustained-motion test of the same media path measured 60 fps and approximately
29 ms median / 32 ms p95 from Windows drawing to receiver pixel confirmation.
That measurement includes sampling and the return trip, excludes TV processing
and panel response, and is not a latency guarantee. Software audio checks do
not verify the TV speaker volume.

## Build the release

Use Windows PowerShell 5.1, MSYS2 UCRT64 `g++` and `windres` on PATH, Windows
`tar.exe` and [Inno Setup 6.7.3](https://jrsoftware.org/isinfo.php). From the
project root:

```powershell
.\windows\Build-Release.ps1
```

Pass `-ISCC 'C:\path\to\ISCC.exe'` for a nonstandard compiler location.
`windows/TVMonitor.rc` supplies the version for About, the executable and
both packages. `dist/` contains the Windows installer, the Linux receiver
archive and `SHA256SUMS` for release attachments. Build inputs are explicitly
listed in `windows/Setup.iss` and `windows/Build-Release.ps1`. The build does
not require a configured sender or receiver.

For a compile-only check, run `.\windows\Build-Tray.ps1`. For development
and hardware checks see [AGENTS.md](AGENTS.md).

## License

The project code, documentation and artwork are [MIT licensed](LICENSE).
Separately installed drivers, Sunshine, Moonlight and other dependencies
retain their own licenses.
