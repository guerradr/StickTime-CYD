"""Capture one game frame from the CYD over serial and save it as a PNG.

The firmware's serial command 'd' makes the next frame skip the display and send its
RGB565 bands after a "FRAME <w> <h> <bytes>" line (115200 baud: about 13 s for 320x240).

    python tools\\frame_dump.py --port COM5 --out frame.png
"""
import argparse
import struct
import sys
import time

import serial
from PIL import Image


def read_line(ser, deadline):
    buf = bytearray()
    while time.time() < deadline:
        c = ser.read(1)
        if not c:
            continue
        if c == b"\n":
            return bytes(buf)
        if c != b"\r":
            buf += c
    raise TimeoutError("no answer from the board")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM5")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--out", default="frame.png")
    ap.add_argument("--timeout", type=float, default=60.0)
    ap.add_argument("--delay", type=float, default=0.0, help="seconds to wait before asking")
    ap.add_argument("--cmd", default="", help="extra command to send first (e.g. e, t, p)")
    a = ap.parse_args()

    with serial.Serial(a.port, a.baud, timeout=0.2) as ser:
        if a.delay:
            time.sleep(a.delay)
        ser.reset_input_buffer()
        if a.cmd:
            ser.write(a.cmd.encode())
            time.sleep(1.5)
            ser.reset_input_buffer()
        ser.write(b"d")
        ser.flush()
        deadline = time.time() + a.timeout

        # skip the log lines until the frame header
        while True:
            line = read_line(ser, deadline)
            if line.startswith(b"FRAME "):
                _, w, h, n = line.split()
                w, h, n = int(w), int(h), int(n)
                break
            print(line.decode("utf-8", "replace"))

        data = bytearray()
        while len(data) < n:
            chunk = ser.read(n - len(data))
            if chunk:
                data += chunk
            elif time.time() > deadline:
                raise TimeoutError(f"frame truncated at {len(data)}/{n} bytes")

    packed = struct.unpack("<%dH" % (w * h), data)
    rgb = bytearray(w * h * 3)
    for i, v in enumerate(packed):
        r = (v >> 11) & 0x1F
        g = (v >> 5) & 0x3F
        b = v & 0x1F
        rgb[i * 3 + 0] = (r * 255 + 15) // 31
        rgb[i * 3 + 1] = (g * 255 + 31) // 63
        rgb[i * 3 + 2] = (b * 255 + 15) // 31
    Image.frombytes("RGB", (w, h), bytes(rgb)).save(a.out)
    print(f"{a.out}: {w}x{h} ({n} bytes)")


if __name__ == "__main__":
    sys.exit(main())
