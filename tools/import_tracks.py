"""Write the removed built-in tracks as custom-track files (LittleFS image), so they can be
flown again without keeping their tables in the Lua heap: a custom track is read only when it
is selected.

Format (see StickTime's tracks/README.md):
    line 1: name
    line 2: "<format 1> <seed> <id> <trees*9> <x z type yaw height ...>"

Usage: python tools/import_tracks.py
Writes data/SCRIPTS/TOOLS/StickTimeTracks/c2.txt ... c6.txt (c1 is the MultiGP track).
"""
import os
import re
import subprocess

GIT = ["git", "-C", "vendor/sticktime", "show", "HEAD:src/sticktime.lua"]
OUT = "data/SCRIPTS/TOOLS/StickTimeTracks"

TRACKS = [
    ("Dive Tower", 2),
    ("Slalom", 3),
    ("Hoop Forest", 4),
    ("Grand Prix", 5),
    ("Pro Track", 6),
]


def match_brace(text, i):
    depth = 0
    for k in range(i, len(text)):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return k
    raise ValueError("unbalanced")


src = subprocess.run(GIT, capture_output=True, text=True, encoding="utf-8").stdout
os.makedirs(OUT, exist_ok=True)

for name, slot in TRACKS:
    start = src.find('  { "%s",' % name)
    if start < 0:
        raise SystemExit("not found: " + name)
    # the entry: { "Name", id, { gates...}, ... }
    i = src.find("{", src.find('"%s"' % name, start) + len(name) + 2)
    gate_end = match_brace(src, i)
    gates = src[i + 1:gate_end]
    numbers = [v for v in re.split(r"[, \\s]+", gates) if v]
    # the id is the second field of the entry
    head = src[start:src.find("{", start + 3)]
    ident = [v.strip().rstrip(",") for v in head.split(",") if v.strip()][1]
    line2 = "1 0 %s 9 %s" % (ident, " ".join(numbers))
    path = os.path.join(OUT, "c%d.txt" % slot)
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write(name + "\n" + line2 + "\n")
    print("%s -> %s (%d gates)" % (name, path, len(numbers) // 5))
