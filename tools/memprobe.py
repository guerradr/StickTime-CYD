#!/usr/bin/env python3
"""Memory and work per frame of a StickTime edition, measured on the PC.

Runs the built game on Lua 5.3 (through the Python package "lupa") inside a mock EdgeTX
environment, the way the StickTime repo's own test/harness.lua does. The lcd calls are counted,
not drawn. Numbers are for a 64-bit Lua: a 32-bit Lua (EdgeTX, ESP32) needs roughly 40-50 % less.

    pip install lupa
    python memprobe.py <path to StickTime.lua> [W H frames-per-track frame-ms edition]

    edition: color (default) or bw   (bw: test/build/sticktime_bw_test.lua, 128 64)

To get the built files, run "python build.py" in a clone of https://github.com/juricabi/sticktime.
"""
import sys

import lupa.lua53 as lua53

LUA = r'''
local path, W, H, NF, FMS, KIND = arg[1], tonumber(arg[2]), tonumber(arg[3]), tonumber(arg[4]), tonumber(arg[5]), arg[6]
local COLOR = KIND == "color"
LCD_W, LCD_H = W, H
local floor = math.floor
local flags = COLOR and { INVERS = 0x01, VCENTER = 0x02, CENTER = 0x04, RIGHT = 0x08, SHADOWED = 0x80, BLINK = 0x1000,
  PREC1 = 0x20, PREC2 = 0x30, SOLID = 0xff, DOTTED = 0x55, BOLD = 0x100, TINSIZE = 0x200, SMLSIZE = 0x300,
  MIDSIZE = 0x400, DBLSIZE = 0x500, XXLSIZE = 0x600 } or {
  BLINK = 0x01, INVERS = 0x02, BOLD = 0x40, LEFT = 0, RIGHT = 0x04, CENTER = 0x20, PREC1 = 0x20, PREC2 = 0x30,
  FORCE = 0x02, ERASE = 0x04, ROUND = 0x08, TINSIZE = 0x100, SMLSIZE = 0x200, MIDSIZE = 0x300, DBLSIZE = 0x400,
  XXLSIZE = 0x500, SOLID = 0xff, DOTTED = 0x55 }
for k, v in pairs(flags) do _G[k] = v end
EVT_VIRTUAL_ENTER, EVT_VIRTUAL_EXIT, EVT_VIRTUAL_NEXT, EVT_VIRTUAL_PREV = 514, 513, 7680, 7424
EVT_VIRTUAL_INC, EVT_VIRTUAL_DEC, EVT_VIRTUAL_MENU = 7680, 7424, 518
EVT_VIRTUAL_NEXT_REPT, EVT_VIRTUAL_PREV_REPT, EVT_VIRTUAL_INC_REPT, EVT_VIRTUAL_DEC_REPT = 4222, 4223, 4222, 4223
EVT_VIRTUAL_NEXT_PAGE, EVT_VIRTUAL_PREV_PAGE = 516, 515
EVT_ENTER_BREAK, EVT_EXIT_BREAK = 514, 513
EVT_TOUCH_FIRST, EVT_TOUCH_BREAK, EVT_TOUCH_SLIDE, EVT_TOUCH_TAP = 4097, 4098, 4099, 4100
PLAY_NOW, PLAY_BACKGROUND = 0x10, 0x20

local clock, sticks = 0, { ail = 0, ele = 0, thr = -1024, rud = 0 }
function getTime() return floor(clock / 10) end
local function clamp(v) if v > 1024 then return 1024 elseif v < -1024 then return -1024 end return floor(v + 0.5) end
function getValue(id)
  local v = id == 1 and sticks.ail or id == 2 and sticks.ele or id == 3 and sticks.thr or id == 4 and sticks.rud or 0
  return clamp(v)
end
function getFieldInfo(n) local ids = { ail = 1, ele = 2, thr = 3, rud = 4 } return ids[n] and { id = ids[n], name = n } or nil end
function getStickMode() return 2 end
local tones = 0
function playTone() tones = tones + 1 end
function playHaptic() end
local SD = {}
io = {
  open = function(p, m) if m == "r" and not SD[p] then return nil end return { p = p, m = m, d = (m == "r") and SD[p] or "", pos = 1 } end,
  read = function(f, n) local s = string.sub(f.d, f.pos, f.pos + n - 1) f.pos = f.pos + #s return s end,
  write = function(f, ...) for _, s in ipairs({ ... }) do f.d = f.d .. tostring(s) end end,
  close = function(f) if f.m ~= "r" then SD[f.p] = f.d end end,
}
local calls, lines, tris, texts = 0, 0, 0, 0
lcd = {
  clear = function() calls = calls + 1 end,
  drawLine = function() calls, lines = calls + 1, lines + 1 end,
  drawFilledRectangle = function() calls = calls + 1 end,
  drawRectangle = function() calls = calls + 1 end,
  drawFilledTriangle = function() calls, tris = calls + 1, tris + 1 end,
  drawText = function() calls, texts = calls + 1, texts + 1 end,
  drawNumber = function() calls, texts = calls + 1, texts + 1 end,
  sizeText = function(s, f) return #s * 9, (f and f >= 0x500) and 25 or 15 end,
  RGB = function(r, g, b) if g then return (((floor(r) * 0 + 1) * 0x10000) + 0x8000) end return 0x18000 end,
}
STICKTIME_TEST = {}
debug.setmetatable("", nil)          -- EdgeTX gives strings no metatable

local function live() collectgarbage("collect") collectgarbage("collect") return collectgarbage("count") end
local function report(tag, kb) print(string.format("%-36s %8.1f KB", tag, kb)) end

print(_VERSION .. "; screen " .. W .. "x" .. H .. "; edition " .. KIND)
local base = live()
local chunk, err = loadfile(path)
assert(chunk, err)
local script = chunk()
local dumpKB = #string.dump(chunk, true) / 1024
script.init()
report("after chunk() + init() (unstripped code)", live() - base)
report("stripped bytecode size (the file)", dumpKB)
local T = STICKTIME_TEST
-- everything that costs memory: 3 AI pilots, ghost, battery, minimap, stick view, sky, detail
for _, kv in ipairs({ { "ai", 3 }, { "ghost", 1 }, { "batt", 1 }, { "map", 1 }, { "sticks", 1 }, { "sky", 1 },
                      { "detail", 1 }, { "colors", 1 }, { "wind", 2 }, { "wash", 2 }, { "vib", 1 } }) do
  T.set(kv[1], kv[2])
end
local peak, totalInstr, totalFrames, maxInstr, perTrack = 0, 0, 0, 0, {}
local ntracks = T.info()
for t = 1, ntracks do
  T.track(t)
  T.start(1)                                     -- a race with the AI pilots
  local instr = 0
  for i = 1, NF do
    clock = clock + FMS
    sticks.ail = math.sin(i * 0.07) * 600        -- wobble the sticks: every code path runs
    sticks.ele = math.cos(i * 0.05) * 500 - 150
    sticks.rud = math.sin(i * 0.03) * 400
    sticks.thr = math.sin(i * 0.11) * 300
    local c0 = instr
    debug.sethook(function() instr = instr + 10000 end, "", 10000)
    script.run(0)
    debug.sethook()
    local m = collectgarbage("count")
    if m > peak then peak = m end
  end
  local per = instr / NF
  perTrack[#perTrack + 1] = string.format("%d:%.0fk", t, per / 1000)
  totalInstr, totalFrames, maxInstr = totalInstr + instr, totalFrames + NF, math.max(maxInstr, per)
end
report("peak while playing (no forced GC)", peak - base)
report("live after play (full GC)", live() - base)
print(string.format("VM instr/frame: avg %.0f, busiest track %.0f  [%s]", totalInstr / totalFrames, maxInstr, table.concat(perTrack, " ")))
print(string.format("lcd calls/frame %.0f (lines %.0f, tris %.0f, texts %.0f)  tones %d",
  calls / totalFrames, lines / totalFrames, tris / totalFrames, texts / totalFrames, tones))
'''


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    path = sys.argv[1].replace("\\", "/")
    w, h = sys.argv[2] if len(sys.argv) > 2 else "320", sys.argv[3] if len(sys.argv) > 3 else "240"
    nf = sys.argv[4] if len(sys.argv) > 4 else "900"
    fms = sys.argv[5] if len(sys.argv) > 5 else "20"
    kind = sys.argv[6] if len(sys.argv) > 6 else "color"
    lua = lua53.LuaRuntime(unpack_returned_tuples=True)
    lua.execute("arg = {[0]='memprobe', [1]=%r, [2]=%r, [3]=%r, [4]=%r, [5]=%r, [6]=%r}" % (path, w, h, nf, fms, kind))
    lua.execute(LUA)


if __name__ == "__main__":
    main()
