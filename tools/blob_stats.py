"""Inspect a Lua 5.3.6 bytecode dump (the format data\\sticktime.luac uses).

Reports what the M0 loader design needs to know: how much of the blob is instruction
code, whether each function's code array is 4-byte aligned inside the blob (the
code-in-flash loader can only point at aligned arrays), and how much is strings and
numbers.

Usage: python tools\\blob_stats.py [path]
"""
import struct
import sys
from collections import Counter

PATH = sys.argv[1] if len(sys.argv) > 1 else "data/sticktime.luac"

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


stats = {
    "functions": 0,
    "instructions": 0,
    "code_bytes": 0,
    "aligned_code_bytes": 0,
    "strings": 0,
    "string_bytes": 0,
    "numbers": 0,
    "constants": 0,
    "upvalues": 0,
    "max_stack": 0,
    "biggest_function": (0, None),
}
misaligned = []
types = Counter()


def read_function(cur, depth, offset, name):
    stats["functions"] += 1
    source = cur.string()
    line_defined = cur.int32()
    last_line = cur.int32()
    numparams = cur.byte()
    is_vararg = cur.byte()
    maxstack = cur.byte()
    stats["max_stack"] = max(stats["max_stack"], maxstack)

    n = cur.int32()
    code_start = cur.pos
    code = cur.take(n * 4)
    stats["instructions"] += n
    stats["code_bytes"] += len(code)
    if code_start % 4 == 0:
        stats["aligned_code_bytes"] += len(code)
    else:
        misaligned.append((name, code_start % 4, len(code)))
    if len(code) > stats["biggest_function"][0]:
        stats["biggest_function"] = (len(code), name)

    for _ in range(cur.int32()):
        tag = cur.byte()
        types[tag] += 1
        stats["constants"] += 1
        if tag == TBOOLEAN:
            cur.byte()
        elif tag == TNUMFLT:
            cur.take(4)
            stats["numbers"] += 1
        elif tag == TNUMINT:
            cur.take(4)
            stats["numbers"] += 1
        elif tag in (TSHRSTR, TLNGSTR):
            s = cur.string()
            stats["strings"] += 1
            stats["string_bytes"] += len(s)
        elif tag != TNIL:
            raise ValueError(f"unknown constant tag {tag:#x} at {cur.pos}")

    for _ in range(cur.int32()):
        cur.byte()
        cur.byte()
        stats["upvalues"] += 1

    for i in range(cur.int32()):
        read_function(cur, depth + 1, cur.pos, f"{name}.{i}")

    # debug section (stripped -> all counts zero)
    n = cur.int32()  # lineinfo: this Lua variant stores one 32-bit int per instruction
    cur.take(n * 4)
    n = cur.int32()  # locvars: name, startpc, endpc
    for _ in range(n):
        cur.string()
        cur.int32()
        cur.int32()
    n = cur.int32()  # upvalue names
    for _ in range(n):
        cur.string()


raw = open(PATH, "rb").read()
cur = Cursor(raw)
assert cur.take(4) == SIG, "not a Lua dump"
version, fmt = cur.byte(), cur.byte()
assert cur.take(6) == LUAC_DATA, "bad LUAC_DATA"
sizes = [cur.byte() for _ in range(5)]
int_size, size_t_size, instr_size, intg_size, num_size = sizes
assert (int_size, size_t_size, instr_size, intg_size, num_size) == (4, 4, 4, 4, 4), sizes
cur.take(intg_size)  # LUAC_INT
cur.take(num_size)   # LUAC_NUM

header = cur.pos
main_upvalues = cur.byte()   # EdgeTX extension: luaU_dump writes this before the chunk
read_function(cur, 0, cur.pos, "main")

print(f"{PATH}: {len(raw)} bytes, header {header} B, parsed {cur.pos} B"
      f"{'' if cur.pos == len(raw) else '  <-- trailing bytes!'}")
print(f"main upvalues        {main_upvalues} (EdgeTX dump extension byte)")
print(f"functions            {stats['functions']}")
print(f"instructions         {stats['instructions']}")
print(f"code bytes           {stats['code_bytes']}  "
      f"({100 * stats['code_bytes'] / len(raw):.1f}% of blob)")
print(f"  aligned arrays     {stats['aligned_code_bytes']} B")
print(f"  misaligned arrays  {stats['code_bytes'] - stats['aligned_code_bytes']} B"
      f" in {len(misaligned)} functions")
print(f"constants            {stats['constants']} ({dict(types)})")
print(f"  strings            {stats['strings']} / {stats['string_bytes']} B")
print(f"  numbers            {stats['numbers']}")
print(f"upvalues             {stats['upvalues']}")
print(f"max stack slots      {stats['max_stack']}")
big_bytes, big_name = stats["biggest_function"]
print(f"biggest function     {big_name}: {big_bytes} B of code")

if misaligned:
    print("\nfirst misaligned functions (name, start%4, bytes):")
    for row in misaligned[:10]:
        print("  ", row)
