"""One systemd socket activation = one bounded, authenticated receiver lease."""

import hmac
import os
from pathlib import Path
import re
import select
import signal
import socket
import ssl
import subprocess
import sys
import time


def ready(stream):
    # ExecStartPost requests the fixed display unit, whose condition skips
    # pairing and control checks. systemd deletes the marker on service exit.
    if stream:
        Path("/run/npvm/stream").touch(exist_ok=False)
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as notify:
        notify.sendto(b"READY=1", os.environ["NOTIFY_SOCKET"])
    deadline = time.monotonic() + 6
    while time.monotonic() < deadline:
        if subprocess.run(["systemctl", "is-active", "--quiet", "npvm.service"]).returncode == 0:
            return
        time.sleep(0.1)
    raise TimeoutError("systemd activation timed out")


def pair(sender, pin):
    def moonlight(*args):
        return subprocess.run(
            ["xvfb-run", "-a", "timeout", "25", "/opt/npvm/moonlight/AppRun", *args],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=28,
        )

    # Qt can sit on a modal acknowledgement after success. Verify the actual
    # identity and app instead of interpreting the pairing dialog's exit alone.
    if moonlight("pair", sender, "--pin", pin).returncode not in (0, 124):
        raise RuntimeError("Moonlight pairing failed")
    result = moonlight("list", sender)
    if result.returncode or b"TV" not in result.stdout.splitlines():
        raise RuntimeError("Moonlight could not list the TV app")


def line(conn, seconds, limit):
    """Absolute deadline, including peers that trickle partial commands."""
    deadline = time.monotonic() + seconds
    data = bytearray()
    while len(data) < limit:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("lease expired")
        conn.settimeout(remaining)
        value = conn.recv(1)
        if not value:
            raise EOFError
        if value == b"\n":
            conn.settimeout(4)
            return bytes(data)
        data.extend(value)
    raise ValueError("oversized request")


def stream(conn):
    # An administrative stop of the lease must also unwind through the
    # Moonlight-first cleanup below. Otherwise ExecStopPost stops Xorg first
    # and xinit reports a failed session even though the seat was released.
    def terminate(signum, frame):
        raise SystemExit(0)

    pid = int(subprocess.check_output(
        ["systemctl", "show", "npvm-display.service", "-p", "MainPID", "--value"]
    ))
    if pid <= 1:
        raise RuntimeError("Display failed to start")
    # Watch the actual xinit process, even if the PID is later reused.
    with os.fdopen(os.pidfd_open(pid), "rb", buffering=0) as display:
        try:
            signal.signal(signal.SIGTERM, terminate)
            conn.sendall(b"OK\n")
            while True:
                command = line(conn, 25, 8)
                if command == b"STOP":
                    break
                if command != b"KEEP" or select.select([display], [], [], 0)[0]:
                    raise RuntimeError("Display or lease ended")
                conn.sendall(b"OK\n")
        finally:
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            # Let Moonlight and Xorg release the seat first. An ExecStop on
            # tty8 itself can hang up the X server before xinit collects it.
            if not select.select([display], [], [], 0)[0]:
                subprocess.run(["pkill", "-TERM", "-P", str(pid), "-x", "moonlight"])
                select.select([display], [], [], 5)
    conn.sendall(b"OK\n")


def handle(conn, sender, token):
    request = re.fullmatch(rb"NPVM/1 ([a-f0-9]{64}) (OPEN|CHECK|PAIR ([0-9]{4}))", line(conn, 4, 96))
    if not request or not hmac.compare_digest(request[1], token):
        raise PermissionError("Authentication failed")
    opening = request[2] == b"OPEN"
    ready(opening)
    if opening:
        try:
            stream(conn)
        except (EOFError, ConnectionError, TimeoutError, ssl.SSLEOFError) as exc:
            # A lost authenticated peer ends its lease. stream's finally and
            # ExecStopPost still release the seat; the listener remains healthy.
            print("Receiver lease lost:", type(exc).__name__, file=sys.stderr)
    else:
        if request[3]:
            pair(sender, request[3].decode("ascii"))
        conn.sendall(b"OK\n")


def main():
    if os.environ.get("LISTEN_FDS") != "1" or os.environ.get("LISTEN_PID") != str(os.getpid()):
        raise RuntimeError("Run through npvm.socket")
    sender = os.environ["SENDER"]
    creds = Path(os.environ["CREDENTIALS_DIRECTORY"])
    with socket.socket(fileno=3) as listener:
        listener.settimeout(3)
        client, peer = listener.accept()
    with client:
        if peer[0] != sender:
            raise PermissionError("Unexpected sender")
        client.settimeout(4)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(creds / "cert", creds / "key")
        with context.wrap_socket(client, server_side=True) as conn:
            handle(conn, sender, (creds / "token").read_bytes().strip())


if __name__ == "__main__":
    try:
        main()
    except (OSError, EOFError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
        # No raw commands, credentials, pairing output or subprocess arguments.
        print("Receiver session ended:", type(exc).__name__, file=sys.stderr)
        sys.exit(1)
