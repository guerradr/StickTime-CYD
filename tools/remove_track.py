"""Remove one built-in track from the game source (memory reduction for the CYD).

The TRACKS table entries are `{ "Name", id, { ... } },` blocks; this finds the block by
name and removes it up to its `} },` end. Run, then rebuild the game and the blobs:

    python tools/remove_track.py "Grand Prix"
    python vendor/sticktime/build.py
    .\\tools\\build_luac.ps1
    python tools/build_game.py
"""
import sys

name = sys.argv[1]
path = "vendor/sticktime/src/sticktime.lua"
src = open(path, encoding="utf-8").read()

needle = '  { "%s",' % name
i = src.find(needle)
if i < 0:
    raise SystemExit("track not found: " + name)
end = src.find("} },", i)
if end < 0:
    raise SystemExit("end of the entry not found")
end += len("} },")
block = src[i:end]
if len(block) > 4000:
    raise SystemExit("refusing: block looks too large")
open(path, "w", encoding="utf-8", newline="").write(src[:i] + src[end:])
print("removed %s (%d bytes)" % (name, len(block)))
