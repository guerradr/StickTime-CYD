"""Read the CYD's serial log for a few seconds and save it.

Usage: python tools\capture_serial.py [--port COM5] [--seconds 10] [--reset]
"""
import argparse
import time

import serial

p = argparse.ArgumentParser()
p.add_argument("--port", default="COM5")
p.add_argument("--baud", type=int, default=115200)
p.add_argument("--seconds", type=float, default=10.0)
p.add_argument("--out", default="")
p.add_argument("--reset", action="store_true", help="pulse DTR/RTS to reboot the board first")
a = p.parse_args()

with serial.Serial(a.port, a.baud, timeout=0.2) as ser:
    if a.reset:
        ser.dtr = False
        ser.rts = True
        time.sleep(0.15)
        ser.rts = False
        time.sleep(0.05)
    ser.reset_input_buffer()
    end = time.time() + a.seconds
    chunks = []
    while time.time() < end:
        data = ser.read(4096)
        if data:
            text = data.decode("utf-8", errors="replace")
            chunks.append(text)
            print(text, end="", flush=True)
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            f.write("".join(chunks))
