"""Build the CYD's flash pieces of the StickTime game from its bytecode dump.

PC step of the M0 loader (runbook section 5, step 6): the instruction arrays are moved
out of the dump into data\\sticktime-code.bin, concatenated in the order the loader
asks for them (the top-level function, then each child subtree depth first). Every
array is 4-byte aligned in the blob because n*4 bytes always advances a multiple of 4,
which is exactly why the arrays in the original dump are mostly misaligned.

The loader (src\\lua_loader.c) reads the dump as usual but points each Proto's code at
this blob instead of copying it into RAM. Lua only ever reads instruction words.

Usage:
  python tools\\build_game.py [--dump data\\sticktime.luac] [--out data\\sticktime-code.bin]
Run after tools\\build_luac.ps1.
"""
import argparse
import os
import struct
import sys

SIG = b"\x1bLua"
LUAC_DATA = bytes([0x19, 0x93, 0x0D, 0x0A, 0x1A, 0x0A])
TNIL, TBOOLEAN, TNUMFLT, TNUMINT = 0x00, 0x01, 0x03, 0x13
TSHRSTR, TLNGSTR = 0x04, 0x14


class Cursor:
    def __init__(self, data):
        self.data = data
        self.pos = 0

    def take(self, n):
        if self.pos + n > len(self.data):
            raise EOFError(f"truncated at {self.pos}, wanted {n} bytes")
        chunk = self.data[self.pos:self.pos + n]
        self.pos += n
        return chunk

    def byte(self):
        return self.take(1)[0]

    def int32(self):
        return struct.unpack("<i", self.take(4))[0]

    def uint32(self):
        return struct.unpack("<I", self.take(4))[0]

    def string(self):
        n = self.byte()
        if n == 0xFF:
            n = self.uint32()
        return b"" if n == 0 else self.take(n - 1)


stats = {"functions": 0, "instructions": 0}


def read_function(cur, out):
    """Walk one function; append its code bytes to out in loader order."""
    cur.string()                      # source (NULL when stripped)
    cur.int32()                       # linedefined
    cur.int32()                       # lastlinedefined
    cur.byte()                        # numparams
    cur.byte()                        # is_vararg
    cur.byte()                        # maxstacksize

    n = cur.int32()
    code = cur.take(n * 4)
    assert len(code) == n * 4
    out.extend(code)
    stats["functions"] += 1
    stats["instructions"] += n

    for _ in range(cur.int32()):      # constants
        tag = cur.byte()
        if tag == TBOOLEAN:
            cur.byte()
        elif tag in (TNUMFLT, TNUMINT):
            cur.take(4)
        elif tag in (TSHRSTR, TLNGSTR):
            cur.string()
        elif tag != TNIL:
            raise ValueError(f"unknown constant tag {tag:#x} at {cur.pos}")

    for _ in range(cur.int32()):      # upvalue descriptors
        cur.byte()
        cur.byte()

    for _ in range(cur.int32()):      # nested functions, depth first
        read_function(cur, out)

    n = cur.int32()                   # lineinfo: 32-bit int per instruction in this Lua
    cur.take(n * 4)
    n = cur.int32()                   # locvars
    for _ in range(n):
        cur.string()
        cur.int32()
        cur.int32()
    n = cur.int32()                   # upvalue names
    for _ in range(n):
        cur.string()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dump", default="data/sticktime.luac")
    ap.add_argument("--out", default="data/sticktime-code.bin")
    a = ap.parse_args()

    raw = open(a.dump, "rb").read()
    cur = Cursor(raw)
    assert cur.take(4) == SIG, "not a Lua dump"
    cur.byte()                        # version
    cur.byte()                        # format
    assert cur.take(6) == LUAC_DATA, "bad LUAC_DATA"
    sizes = [cur.byte() for _ in range(5)]
    assert sizes == [4, 4, 4, 4, 4], f"unexpected sizes {sizes}"
    cur.take(4 + 4)                   # LUAC_INT, LUAC_NUM
    cur.byte()                        # EdgeTX extension: main chunk's upvalue count

    code = bytearray()
    read_function(cur, code)
    if cur.pos != len(raw):
        raise SystemExit(f"{a.dump}: parsed {cur.pos} of {len(raw)} bytes")

    assert len(code) % 4 == 0
    with open(a.out, "wb") as f:
        f.write(code)

    print(f"{a.dump}: {stats['functions']} functions, {stats['instructions']} instructions")
    print(f"{a.out}: {len(code)} bytes of aligned instruction arrays")
    print(f"dump: {len(raw)} bytes; RAM saved: {len(code)} B (minus Proto overhead)")
    # PlatformIO does not track the .bin as a dependency of the .S: rewrite the size line
    # in the .S so the embed object rebuilds.
    try:
        with open("src/sticktime_code.S") as f:
            lines = f.readlines()
        for i, line in enumerate(lines):
            if "code blob:" in line:
                lines[i] = f"/* code blob: {len(code)} bytes */" + chr(10)
        with open("src/sticktime_code.S", "w") as f:
            f.writelines(lines)
    except OSError:
        pass


if __name__ == "__main__":
    sys.exit(main())
