# NPVM/1 — authenticated receiver wake and lease

Sunshine does not send a start command to an idle Moonlight client.
`NPVM/1` is a small **separate control connection** from the sender to an
already powered Linux receiver. It authorizes one fixed HDMI session or a
headless pairing action. Moonlight still initiates the actual media connection
back to Sunshine, with its own pairing, encryption and input transport.

## Transport and identity

- TCP over IPv4, configurable port (default `47992`), TLS 1.2 on the Windows
  client, TLS 1.2 minimum on Linux. No plaintext mode or SSH fallback.
- The receiver generates a self-signed certificate, private key and random
  32-byte token at installation. `/opt/npvm/setup-code` formats the SHA-256
  of the leaf certificate's DER bytes and the token as two lowercase hex
  strings separated by `:`. Provision this **privately**. The code is reusable
  until rotation, not a short-lived pairing PIN.
- The native client validates the exact certificate hash on its own Schannel
  connection before sending the token. Pinning is the trust decision; it does not enroll
  a system CA. A changed certificate requires a new trusted import.
- The socket binds one configured address. systemd restricts peer IPs where
  cgroup filtering is available; Python independently compares `getpeername`
  to the configured sender before TLS. It compares the token in constant time.
  No client supplies a hostname, path, unit name or executable. This assumes
  a private LAN and one trusted sender; it is not an Internet relay.

## Wire format

Commands and replies are case-sensitive ASCII, single-space separated,
terminated by **LF only**. The first line must be fewer than 96 bytes before
LF. `<token>` is exactly 64 lowercase hexadecimal characters. Only one
initial command is allowed per connection.

| Initial request | Result |
|---|---|
| `NPVM/1 <token> CHECK` | Reply `OK\n`, then close. No virtual display or media session. |
| `NPVM/1 <token> PAIR <pin>` | Four decimal PIN digits. Run headless pairing, then verify `moonlight list` includes `TV`. Reply `OK\n` only after verification, then close. |
| `NPVM/1 <token> OPEN` | Start the fixed display service. Reply `OK\n` when its main process exists. Continue on the same TLS connection. |

After `OPEN`, send `KEEP\n` approximately every two seconds. Each complete
heartbeat earns `OK\n` if the original display process is still alive. Send
`STOP\n` to close normally; the receiver asks Moonlight to exit, waits up to
five seconds for Xorg's parent, acknowledges and ends the lease. No other
commands are valid. **`OPEN` acknowledgement does not mean video is ready.**
The tray goes green only after Sunshine reports `CLIENT CONNECTED`.

Handshake and first-command deadlines are four seconds each. The heartbeat
deadline is 25 seconds per complete line, including partial reads. Unknown
commands, bad authentication, overlong input, timeout, EOF or failed display
monitoring end the connection without a success response. Never echo a request
or log a token. Closing a lease releases the seat even if Windows has crashed.

A local media error still triggers `STOP` if the last control exchange completed.
After an incomplete or failed exchange, Windows closes the connection instead;
a late `OK` must never be mistaken for a stop acknowledgement. On Linux a
transport loss or timeout **after authenticated `OPEN`** is logged and releases
the seat normally. An administrative `SIGTERM` during the lease also unwinds
through Moonlight-first cleanup before systemd stops the display unit.
Failed authentication and invalid requests remain errors.

## Lifecycle and fault containment

```text
Windows tray                   systemd / control.py                 HDMI
create and heartbeat VDD
launch and verify Sunshine
pin cert, verify audio route
send OPEN ──────────────────► npvm.socket → npvm.service
                               authenticate; create stream marker
                               READY=1 → ExecStartPost ──────────► npvm-display.service
                        ◄──── OK (xinit PID observed)               vt8, Xorg, Moonlight
Sunshine CLIENT CONNECTED ◄══════════ media connection initiated by Moonlight
KEEP / OK every ~2 s ◄──────► bounded lease and PID monitor
STOP ───────────────────────► quit Moonlight, wait, OK ─────────► return to tty1
interrupt Sunshine              ExecStopPost stops display unit
release VDD                     /run/npvm removed; socket still listening
```

`Accept=no` means one service owns one lease. A second connection may queue
and time out while the first is active; it cannot take over the screen.
`npvm.service` runs as `npvm`, receives the listening socket as fd 3 and
receives private material via systemd `LoadCredential`. Its unprivileged
process sends `READY=1` only after authentication. The fixed display service
has `ConditionPathExists=/run/npvm/stream`, so `CHECK` and `PAIR` skip HDMI.
systemd removes the runtime directory on exit. No network listener parses
commands as root.

The two heartbeats are independent: the C++ worker maintains the local
display driver slot about every 70 ms, and the native session thread renews the
remote lease. The sender must keep the display attached until Sunshine has
finished cleanup. The receiver uses a Linux pidfd for `xinit`, so a reused PID
cannot keep a dead lease looking healthy.
