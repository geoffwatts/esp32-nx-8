#!/usr/bin/env python3
"""
Capture and decode NetworX keypad-bus traffic through the device's console.

The console keeps a trace in a RAM ring; this drives it end to end -- turn the
trace on, wait while somebody presses keys on the physical keypad, pull the
ring, and decode what came back -- so a capture session is one command instead
of a dozen round trips.

Frames are decoded the way PROTOCOL.md describes them: bit 7 of the type byte
means one extra header byte follows, and the payload length is recovered by
searching for the offset at which the trailing Fletcher-16 checks out. That
search matters for message types whose length nobody has documented -- 0x70,
the programming feedback, among them.

    tools/buscap.py --host 10.2.0.226 --pass ... --seconds 120 --secrets

--secrets lifts the trace redaction that normally blanks user code bytes. It is
off unless asked for, it is turned back off when this exits, and the codes it
reveals land in a RAM ring that anyone who can reach the console can read.
Use it for a deliberate capture and reboot afterwards if that matters to you.
"""

import argparse
import re
import socket
import sys
import time

# "<gap> <uptime>: <addr> <type> ..." -- the firmware also splices notes such as
# "(keypad c0)" and "POLL for us" into the middle of the byte list, so the
# parenthesised parts are stripped and the rest is filtered to hex tokens.
LINE_RE = re.compile(r"\d+:\s+([0-9a-f]{3})\b(.*)$")
NOTE_RE = re.compile(r"\([^)]*\)")
TOKEN_RE = re.compile(r"^(?:[0-9a-f]{2}|\.\.)$")


def fletcher16(data):
    """Fletcher-16 as the panel computes it, low byte first."""
    s1 = s2 = 0
    for b in data:
        if 255 - s1 < b:
            s1 = (s1 + 1) & 0xFF
        s1 = (s1 + b) & 0xFF
        if s1 == 255:
            s1 = 0
        if 255 - s2 < s1:
            s2 = (s2 + 1) & 0xFF
        s2 = (s2 + s1) & 0xFF
        if s2 == 255:
            s2 = 0
    return s1, s2


class Console:
    def __init__(self, host, port=2323, timeout=3.0):
        self.sock = socket.create_connection((host, port), 5)
        self.sock.settimeout(timeout)
        time.sleep(0.8)
        self._drain()

    def _drain(self):
        out = b""
        while True:
            try:
                chunk = self.sock.recv(65536)
                if not chunk:
                    break
                out += chunk
            except Exception:
                break
        return out.decode(errors="replace")

    def cmd(self, line, settle=1.5):
        self.sock.sendall(line.encode() + b"\n")
        time.sleep(settle)
        return self._drain()

    def close(self):
        try:
            self.sock.close()
        except Exception:
            pass


def parse_frames(text):
    """Pull (address, [bytes], redacted, raw) out of trace lines."""
    frames = []
    for line in text.splitlines():
        m = LINE_RE.search(line)
        if not m:
            continue
        addr = int(m.group(1), 16) & 0xFF
        rest = NOTE_RE.sub(" ", m.group(2))
        tokens = [t for t in rest.split() if TOKEN_RE.match(t)]
        redacted = ".." in tokens
        body = [int(t, 16) for t in tokens if t != ".."]
        frames.append((addr, body, redacted, line.strip()))
    return frames


def describe(addr, body, redacted):
    """Decode one frame, recovering its length from the checksum."""
    if not body:
        return "  (no payload captured)"

    msg_type = body[0]
    base = msg_type & 0x7F
    hdr = 3 if msg_type & 0x80 else 2
    full = [addr] + body

    lines = [f"  type 0x{msg_type:02x} (base 0x{base:02x}, "
             f"{'long form, source 0x%02x' % full[2] if hdr == 3 else 'short form'})"]

    if redacted:
        lines.append("  payload partly redacted -- rerun with --secrets to see it")
        return "\n".join(lines)

    for n in range(hdr, len(full) - 1):
        if fletcher16(full[:n]) == (full[n], full[n + 1]):
            payload = full[hdr:n]
            lines.append(f"  CRC valid over {n} bytes")
            lines.append(f"  payload ({len(payload)}): "
                         + (" ".join(f"{b:02x}" for b in payload) or "(none)"))
            if base == 0x50 and len(payload) >= 4:
                digits = "".join(f"{v & 0xF}{v >> 4}" for v in payload[2:4])
                fn = {0x00: "disarm", 0x01: "enter installer programming"}.get(
                    payload[0], f"unknown function 0x{payload[0]:02x}")
                lines.append(f"  -> {fn}, code {digits}")
            elif base == 0x51 and payload:
                btn = {0x00: "Stay", 0x01: "Chime", 0x02: "Away/Exit",
                       0x04: "Cancel"}.get(payload[0], "unmapped")
                lines.append(f"  -> button index 0x{payload[0]:02x} ({btn})")
            break
    else:
        lines.append("  NO valid CRC at any length -- truncated capture or a "
                     "framing error")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--port", type=int, default=2323)
    ap.add_argument("--password", "--pass", dest="password")
    ap.add_argument("--seconds", type=int, default=60,
                    help="how long to leave the trace running")
    ap.add_argument("--mode", default="keys", choices=["keys", "all"])
    ap.add_argument("--secrets", action="store_true",
                    help="reveal user code bytes (needs --password)")
    ap.add_argument("--lines", type=int, default=400)
    args = ap.parse_args()

    con = Console(args.host, args.port)
    try:
        if args.secrets:
            if not args.password:
                sys.exit("--secrets needs --password")
            if "authenticated" not in con.cmd(f"login {args.password}"):
                sys.exit("login failed")
            con.cmd("secrets on")
            print("secrets ON -- codes will appear in clear")

        reply = con.cmd(f"trace {args.mode}")
        for line in reply.splitlines():
            if line.startswith("trace"):
                print(line.strip())
                break
        print(f"tracing for {args.seconds}s -- press keys on the keypad now")
        time.sleep(args.seconds)
        con.cmd("trace off")

        text = con.cmd(f"log {args.lines}", settle=3.0)
    finally:
        # Never leave the device more revealing than we found it.
        try:
            con.cmd("secrets off")
            con.cmd("trace off")
        except Exception:
            pass
        con.close()

    frames = parse_frames(text)
    if not frames:
        print("no frames captured")
        return

    print(f"\n{len(frames)} frames\n" + "=" * 60)
    for addr, body, redacted, raw in frames:
        print(f"\n{raw}")
        print(describe(addr, body, redacted))


if __name__ == "__main__":
    main()
