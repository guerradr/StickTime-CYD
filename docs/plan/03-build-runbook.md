# StickTime on the CYD - build runbook

Written 2026-12-04. The hand-over document for starting the build: read this together with
`01-research-findings.md` and `02-port-plan.md`. All decisions are made (see section 1).

## 1. What is decided

| # | Question | Decision |
| --- | --- | --- |
| 1 | Which game | The **colour edition** only; the B&W edition is not a substitute |
| 2 | How to fly | A **FrSky S.Bus receiver** wired to the board, powered from it, bound to the owner's radio |
| 3 | Bluetooth | Optional stretch goal; add only if milestone M0 shows 120 KB or more free with the game running. If not: the wire is the result (accepted) |
| 4 | Host code base | **StickTime Pi** (`juricabi/sticktime-pi`) ported to the ESP32; the firmware is GPL-2.0 |
| 5 | Compiler on the PC | **Zig** (single download) to build the special `luac` |

The board: dual-USB CYD (ESP32-WROOM-32, ST7789 320x240, XPT2046 touch, SD, speaker).
Screen layout: 320x240 landscape. The `cyd2usb` environment of
`ESP32_Telemetry_Multitool` is the proven starting point for pins, BGR order and colour inversion.

## 2. Project layout

```
C:\Users\adigu\Documents\StickTime\
  platformio.ini          the build environments
  README.md, LICENSE      GPL-2.0 + credits
  src\
    main.cpp              frame loop, tasks, settings
    etx_host.cpp/.h       Lua state + EdgeTX API + io      (port of sticktime-pi etx.c)
    lcd_recorder.cpp/.h   display list + band rasteriser   (port of sticktime-pi lcd.c/lcd_rec)
    fonts.cpp/.h          pre-rasterised Roboto bitmaps
    lua_loader.cpp/.h     the custom bytecode loader
    lua_alloc.cpp/.h      pooled allocator for Lua
    sbus.cpp/.h           the S.Bus receiver driver
  lib\lua53\              Lua 5.3.6 C sources (from sticktime-pi, plus luac.c on the PC side)
  data\sticktime.luac     the game bytecode blob (built by tools\build_game.py)
  tools\
    build_game.py         PC: clone/build the game, compile the blob, embed it
    gen_fonts.py          PC: rasterise the fonts (run once when fonts change)
    frame_dump.py         PC: capture one frame over serial as a PNG (verification)
  vendor\                 clones of sticktime, sticktime-pi (see section 3)
  docs\                   this folder's documents
```

## 3. One-time setup (PowerShell)

Python 3.12, git and PlatformIO Core 6.2.0 are already installed. New: Zig.

```powershell
cd C:\Users\adigu\Documents\StickTime

# the game, at the commit every measurement was made on
git clone https://github.com/juricabi/sticktime vendor\sticktime
git -C vendor\sticktime checkout 648e0b9

# the host to port
git clone https://github.com/juricabi/sticktime-pi vendor\sticktime-pi
git -C vendor\sticktime-pi checkout b78dd72

# build the game file from its single source
python vendor\sticktime\build.py
# -> vendor\sticktime\sdcard\SCRIPTS\TOOLS\StickTime.lua   (246,495 bytes, with test hooks)

# Zig (the C compiler for the bytecode step): download zig-x86_64-windows from
# https://ziglang.org/download/ and unpack it, e.g. to C:\tools\zig-x86_64-windows

# folders used by the later steps
New-Item -ItemType Directory -Force tools, data, docs, src, lib\lua53 | Out-Null
```

### 3.1 Build the special `luac`

The standard `luac` writes numbers in the wrong format for this game. Build Lua 5.3.6 as a
**32-bit** program with EdgeTX's number settings, so its bytecode matches the ESP32's exactly
(int 4, size_t 4, instruction 4, integer 4, float 4 bytes).

`vendor\sticktime-pi\host\third_party\lua` has the Lua 5.3.6 sources (minus `luac.c`); take
`luac.c` from the official Lua 5.3.6 source (https://github.com/lua/lua/tree/v5.3.6).

```powershell
$lua   = "vendor\sticktime-pi\host\third_party\lua"
$files = ("lapi.c lcode.c lctype.c ldebug.c ldo.c ldump.c lfunc.c lgc.c llex.c lmem.c " +
          "lobject.c lopcodes.c lparser.c lstate.c lstring.c ltable.c ltm.c lundump.c " +
          "lvm.c lzio.c lauxlib.c lbaselib.c lbitlib.c lcorolib.c ldblib.c liolib.c " +
          "lmathlib.c loslib.c lstrlib.c ltablib.c lutf8lib.c loadlib.c linit.c luac.c").Split(' ') |
         ForEach-Object { "$lua\$_" }
C:\tools\zig-x86_64-windows\zig.exe cc -target i386-windows-gnu -O2 -std=gnu99 `
    -DLUA_32BITS -DLUA_FLOORN2I=1 -DLUA_COMPAT_5_2 `
    -o tools\luac-etx.exe @files
```

Check it works and shows 32-bit sizes:

```powershell
tools\luac-etx.exe -v
# then compile the game:
tools\luac-etx.exe -s -o data\sticktime.luac vendor\sticktime\sdcard\SCRIPTS\TOOLS\StickTime.lua
Format-Hex data\sticktime.luac | Select-Object -First 2
# expected start: 1b 4c 75 61 53 00 19 93 0d 0a 1a 0a 04 04 04 04 04
# ("\x1bLua" 0x53 0x00 magic, then size bytes all 04)
```

Notes:

- `-target i386-windows-gnu` matters: a 64-bit build would write an incompatible size field.
- The flags are the same ones `sticktime\tools\build_etxlua.sh` uses for radios, and the same
  ones the firmware must use when it compiles the Lua sources for the ESP32.
- The blob is about 120-140 KB. Later, `tools\build_game.py` wraps these steps so that a game
  update is: change version -> run the script -> rebuild the firmware.
- For development keep an unstripped blob too (`luac -o data\sticktime-dbg.luac ...`): it has
  line numbers for error messages, at the cost of about 200 KB of RAM.

## 4. `platformio.ini`

```ini
[env:cyd2usb]
platform = espressif32@^6.9.0        ; Arduino core 2.x, as in the owner's other project
board = esp32dev
framework = arduino
monitor_speed = 115200
board_build.filesystem = littlefs
board_build.embed_files = data/sticktime.luac   ; reachable as _binary_data_sticktime_luac_start
build_flags =
    -D USER_SETUP_LOADED
    -D ST7789_DRIVER
    -D TFT_WIDTH=240
    -D TFT_HEIGHT=320
    -D TFT_RGB_ORDER=TFT_BGR
    -D TFT_MISO=12
    -D TFT_MOSI=13
    -D TFT_SCLK=14
    -D TFT_CS=15
    -D TFT_DC=2
    -D TFT_RST=-1
    -D TFT_BL=21
    -D TFT_BACKLIGHT_ON=HIGH
    -D USE_HSPI_PORT
    -D SPI_FREQUENCY=40000000
    -I lib/lua53
    -DLUA_32BITS -DLUA_FLOORN2I=1 -DLUA_COMPAT_5_2
lib_deps =
    bodmer/TFT_eSPI
    https://github.com/PaulStoffregen/XPT2046_Touchscreen.git
```

No WiFi, no Bluetooth in the default build. If Bluetooth is ever added (see the M0 rule), it
gets its own environment so the plain build stays lean.

## 5. Milestone M0 - prove the RAM budget before any display work

This is the decision point of the whole project. Build up in this order:

1. **Display smoke test** (half a day): TFT_eSPI init, fill the screen, draw colour bars,
   verify the ST7789 inversion setting and touch corners. Everything about the panel is already
   solved in `ESP32_Telemetry_Multitool` (`platformio.ini` env `cyd2usb`, `docs/CYD_PORT.md`):
   BGR order, per-batch inversion, XPT2046 raw range about 200-3900.
2. **Lua runs on the board**: add the sources from `vendor\sticktime-pi\host\third_party\lua`
   to `lib\lua53\`, compile with the flags above, `luaL_newstate` with the pooled allocator,
   run `luaL_dostring("print(1+1)")`.
3. **Speed check**: a 20-line Lua loop, time it. Expect roughly 30-80 ns per VM instruction
   from flash; try moving `lvm.c`/`lapi.c` into IRAM if it is slower. Needed for the frame
   budget: the busiest views are about 40,000 instructions per frame (findings section 4.1).
4. **The pooled allocator** (`lua_newstate(alloc, ud)`): one large arena from the ESP32 heap
   (start with 220 KB), segregated free lists for 8/16/24/32/48/64/96/128-byte blocks, the
   system heap for anything bigger. About 4 bytes overhead per block instead of the default
   heap's 8-16, and Lua makes many thousands of small allocations.
5. **The EdgeTX host without drawing**: port `etx.c` - the globals, `getValue` from the S.Bus
   ring buffer, `getTime`, `playTone` to a queue, `io` on LittleFS (later SD), events. The lcd
   functions are stubs that only count calls.
6. **The custom loader** (`lua_loader.cpp`): parse `data\sticktime.luac` (the dump format is
   the standard 5.3.6 one: header, then per function source string, two ints, three bytes,
   code, constants, upvalues, nested functions, debug counts). Two modes:
   - *copying*: allocate everything in RAM (the baseline measurement);
   - *code-in-flash*: point each function's instruction array into the blob in flash instead
     of copying it. The VM only reads it, but `luaF_freeproto` would free it at state close:
     either never close the state, or skip freeing code pointers that lie inside the blob.
   Watch out: inside the blob the instruction arrays are **not guaranteed 4-byte aligned**
   (earlier sections of the dump shift them by 1-3 bytes). Either repack the blob on the PC
   into an aligned container (`tools\build_game.py` is the right place), or copy the misaligned
   ones to RAM. Decide by measuring how many that is.
7. **Run the real game headless** with its own test hooks (the shipped colour file has
   `STICKTIME_TEST`, the same hooks the browser emulator uses). A small driver chunk in the
   Lua state, run once per second, logs to serial:

```lua
-- M0 probe: fly every track headless, report memory and frame time
local T = STICKTIME_TEST
T.set("ai", 3) T.set("batt", 1) T.set("map", 1) T.set("sticks", 1) T.set("sky", 1)
for t = 1, (T.info()) do
  T.track(t) T.start(1)                 -- a race with the AI pilots
  for i = 1, 3000 do host.sticks(        -- wobble the sticks (a host callback)
      math.sin(i*0.07)*600, -150 + math.cos(i*0.05)*500, math.sin(i*0.11)*300,
      math.sin(i*0.03)*400) end
end
```

   Log every second: `collectgarbage("count")`, `ESP.getFreeHeap()`, the largest free block
   (`heap_caps_get_largest_free_block`), and microseconds per `run()`. Run all eight tracks and
   both loader modes. Also watch the task's stack high-water mark.
8. **Decide** with the lowest free memory seen:

   | Lowest free memory while the game runs | Decision |
   | --- | --- |
   | 120 KB or more | Continue; Bluetooth may be added later |
   | 70-120 KB | Continue; S.Bus only |
   | less than 70 KB | Reduce the game's build (leave out scenery, sky detail, minimap, stick view; the build script's variant system can do this) and measure again |
   | still less than 70 KB | Stop and report; the colour edition does not fit this board with the techniques known now |

   Numbers to expect (estimates, from the findings): the game's Lua memory about 210-270 KB
   with the copying loader, about 60-120 KB less with code-in-flash.

Use `tools\memprobe.py` (in this folder) on the PC any time to re-check a measurement cheaply.

## 6. Milestones M1-M5 (after the gate)

- **M1 - the drawing host.** Port `lcd.c` (RGB565, the same call semantics; `web/src/engine.js`
  `colorLcd()` is the readable spec) and the fonts. Pre-rasterise Roboto Regular and Bold at
  10, 13, 19, 25 px on the PC (`tools\gen_fonts.py`) with the emulator's metrics (ascent
  `round(px*0.93)`, line height `round(px*1.17)`); blit from flash, no glyph cache in RAM.
  Verify by dumping a frame over serial (`tools\frame_dump.py`) and comparing with the browser
  emulator at 320x240 (screen class "sml"): the menu, every track, the Bando.
- **M2 - the display pipeline.** `lcd.c`'s record-and-replay already splits a frame into bands.
  Allocate two band buffers in DMA-capable memory, replay the display list into them, push over
  SPI with DMA (40 MHz; try 80 MHz later). Target 25 fps on the Bando. Set `STICKTIME_DT` to the
  real frame interval in ms; start with `STICKTIME_LAT` 0.
- **M3 - sticks.** S.Bus on GPIO 22 (`Serial2.begin(100000, SERIAL_8E2, 22, -1)`,
  `Serial2.setRxInvert(true)`, core 2.x has it). Frame: 25 bytes, start 0x0F, 22 bytes of
  16 channels x 11 bits packed LSB-first, flags, end 0x00; channel values 172..1811, centre 992;
  flag bit 3 = failsafe, bit 2 = frame lost (confirm against the real receiver). Map to the
  game's -1024..1024: `round((ch - 992) * 2048 / 1619)`. Channel order AETR by default with a
  mapping screen (ail, ele, thr, rud and inversion), failsafe = sticks frozen + a notice.
  Touch for the menus, BOOT button as EXIT/pause. Test against the owner's receiver.
- **M4 - storage.** Saves, custom tracks and ghosts. If an SD card is present, give the game
  the same layout as a radio (`/SCRIPTS/TOOLS/StickTime.dat`, `StickTimeTracks/c1.txt`,
  `StickTimeGhosts/`), so the card can be managed on a PC; LittleFS as the fallback. Write
  temporary file + rename, as StickTime Pi does. Settings (colour inversion, stick mapping)
  in a config file.
- **M5 - polish.** `playTone` on the CYD speaker (GPIO 26, a square-wave channel, the queue
  comes from `etx.c`); `playHaptic` as a brief LED flash; the game's own "Show FPS" setting for
  measurements; README with wiring, build and update steps; licence texts and credits.

## 7. Hardware wiring

| CYD side | Connects to | Note |
| --- | --- | --- |
| 5 V pin | receiver 5 V | the board is USB powered |
| GND | receiver GND | common ground |
| GPIO 22 | receiver S.Bus signal | 100000 baud, even parity, 2 stop bits, inverted (all done in the ESP32's serial port) |
| micro-USB | PC | flashing (CH340) and serial log; COM5 in the owner's log |
| SD card (optional) | - | saves and tracks; the game runs without it |

The receiver's S.Bus signal is 3.3 V level; no other parts needed. The other free pins stay
free: 27 (in/out), 35 (in only) for a PPM or CRSF experiment later.

## 8. Pitfalls already known

- ST7789 colour inversion varies per batch (a runtime toggle exists in the owner's other
  project) and the panel is BGR - both are already handled by the flags above.
- Touch and display are on **different SPI buses** (25/32/39/33/36 vs 13/12/14/15); the touch
  library needs its own bus object, as in the other project.
- Band buffers must be DMA-capable: `heap_caps_malloc(size, MALLOC_CAP_DMA)`.
- Compile the Lua sources as C, with the exact flags above, and never let the Arduino core's
  `String`/malloc churn run inside the frame loop.
- Run a small Lua GC step every frame (`lua_gc(LUA_GCSTEP)`); between collections the game's
  memory rose about 30 % above its minimum in the PC measurement. Tune `setpause`/`setstepmul`
  at M0 so the peak stays low without costing frame time.
- A Lua watchdog (a count hook, like `etx.c`'s) should stop a stuck script and report it;
  without debug info errors have no line numbers - that is what the unstripped dev blob is for.
- The shipped colour file includes the test hooks (good for M0, a few KB); build a hooks-free
  variant for the release (`build.py`, `VARIANTS["COLOR"]["hooks"] = False`).

## 9. What was measured and where (quick index)

- Game memory and work per frame: `01-research-findings.md` section 4; re-measure any time
  with `tools\memprobe.py`.
- Host contract (the EdgeTX API surface, with file and line references): findings section 3.
- S.Bus and Bluetooth facts: findings section 8.
- Author's own numbers for radios: `vendor\sticktime\README.md` ("How it stays fast on a
  radio", "Memory on B&W radios") once the clones exist.
- The reference host to port: `vendor\sticktime-pi\host\src\etx.c`, `lcd.c`, `font.c`,
  `lcd_rec.h`, plus their tests in `host\tests\`.

## 10. Build notes - as actually built, 2026-12-04

Deviations and measurements from the first real run of sections 3 and 4. The decisions in
section 1 are unchanged.

| Item | Runbook said | What happened |
| --- | --- | --- |
| Zig | any zig-x86_64-windows | 0.17.1 at `C:\tools\zig-x86_64-windows-0.17.1` |
| `-target i386-windows-gnu` | i386 alias | Zig 0.15+ removed `i386`; use **`x86-windows-gnu`** (same 32-bit target, same header) |
| `luac.c` | take from Lua 5.3.6 | plus **`lprefix.h`** from the same tarball, or `luac.c` will not compile |
| Game file size | 246,495 bytes | 246,495 **characters**; on disk it is 251,894 bytes because git checks it out with CRLF (one extra byte per line). Lua and `luac` handle it; only the size in section 3 is a character count |
| Stripped blob | about 120-140 KB | 139,257 bytes |
| Debug blob | about 200 KB more | 307,472 bytes (168 KB more) |
| Platform resolved | espressif32 ^6.9.0 | 6.13.0, Arduino core 3.20017 (2.x) |
| Static RAM / flash | - | 24,048 B of 327,680 (7.3%) / 570,517 B of 1,310,720 (43.5%), blob included |

The compiler step is wrapped in `tools\build_luac.ps1`:

```powershell
.\tools\build_luac.ps1 -ZigPath C:\tools\zig-x86_64-windows-0.17.1\zig.exe
```

It builds `tools\luac-etx.exe`, writes `data\sticktime.luac` and `data\sticktime-dbg.luac`,
and checks the 17-byte dump header (`1b 4c 75 61 53 00 19 93 0d 0a 1a 0a 04 04 04 04 04`).
A `luac-etx -l data\sticktime.luac` listing undumps cleanly: 199 functions, main 2,055
instructions. The embedded symbol `_binary_data_sticktime_luac_start` is exactly 139,257 bytes.

`src\main.cpp` is the M0 probe firmware (steps 1-3): colour bars with a runtime inversion
toggle on serial `i`, XPT2046 on a separate VSPI bus, `luaL_newstate` + `openlibs` + heap
reports, a timed 200k-iteration loop, and a header check of the embedded blob. `pio run -e
cyd2usb` is green as of this note.

## 11. M0 measurements on the board, 2026-12-05

First real numbers from `src\main.cpp` on the dual-USB CYD (ESP32-D0WD-V3, 240 MHz, no PSRAM).

### Memory

| Point | Free heap | Largest free block |
| --- | --- | --- |
| after Arduino init | 331-338 KB | 114,676 B (112 KiB) |
| after `luaL_openlibs` (13 KB Lua heap) | 311 KB | 114,676 B |
| after the game blob is undumped (Lua heap 200 KB) | 97 KB | - |
| lowest seen during load | 70.6 KB | - |

- **One 220 KB arena is impossible.** The largest single allocation that succeeds is 96 KB
  (112 KB fails by 12 bytes); the heap yields 6 x 32 KB pieces before a 32 KB request fails.
  The pooled allocator must be built from several arenas, e.g. 96 + 64 + 32 + 32 KB, not one
  `malloc`.
- **Copying-loader baseline for the whole game: 210,924 B** (Lua heap 16 KB -> 200 KB), with the
  stripped blob. That is the low end of the 210-270 KB estimate, so the custom loader has to
  win the rest from block overhead and code-in-flash.
- 63-67 % "fragmentation" in the report is normal for this chip: DRAM is split into regions and
  static data separates them; it is not a leak.

### Lua speed

| Benchmark | ns / instruction |
| --- | --- |
| `for i=1,1e6 do end` (FORLOOP only) | 426-481 |
| integer add loop | 407-420 |
| float add loop | 373-406 |
| C volatile add/mul loop (calibration) | 55-67 ns/iteration |

- The VM runs at **about 0.4 us per instruction**, 5-13x slower than the 30-80 ns assumed in
  section 5. At the findings' 40,000 instructions per frame that is 16-19 ms of Lua per frame:
  25 fps still fits (40 ms budget) but leaves little for drawing.
- Moving `luaV_execute` to IRAM (verified at 0x40081400, 4,858 B) changed nothing, so code fetch
  is not the limit; `-O2` instead of `-Os` gave about 10 % and costs 15 KB of flash, so it is on.
- Because of this, M2's frame budget must be re-checked with the real game before promising
  25 fps; if it does not fit, the first lever is a reduced game build (section 5, step 8).

### The dump format is not stock Lua 5.3.6

`lib\lua53\ldump.c` was already modified by StickTime Pi / EdgeTX, and the blob follows it:

1. strings are length-prefixed with **one byte** (0 = NULL, 0xFF then a 4-byte size for long
   strings) instead of a 4-byte `size_t`;
2. `luaU_dump` writes **one extra byte** (the main chunk's upvalue count) before the chunk;
3. line info is **4 bytes per instruction** (`int`), not one byte.

`tools\blob_stats.py` parses both blobs and confirms the size exactly (139,257 / 307,472 bytes).
The custom loader in M0 step 6 must speak this format, not the stock one.

### Blob layout (stripped, 139,257 B)

| | |
| --- | --- |
| functions | 200 |
| instructions | 26,615 |
| code bytes | 106,460 B (76 % of the blob) |
| code arrays 4-byte aligned | 36,044 B |
| code arrays misaligned | 70,416 B in 148 functions |
| constants | 3,228 (1,633 strings of 8,385 B, 1,554 numbers) |
| upvalues | 2,639 |
| largest function | 9,040 B of code |

Two thirds of the code arrays are not 4-byte aligned in the dump (the first is at offset 2), so
code-in-flash needs either a repacked blob from `tools\build_game.py` or a RAM copy for the
misaligned ones (which would only save 36 KB).

### The gate: passed, S.Bus only (2026-12-05)

The game now runs headless through the EdgeTX host with all 8 tracks (400 frames each, AI
pilots, the colour edition from flash), and finishes every one:

| | |
| --- | --- |
| Lua heap while playing | 178-196 KB |
| Lowest free heap during the run | 65.1 KB (plus 16.7 KB free in the Lua pool) |
| Frame, Lua + host, no drawing | 19.2 ms average, 44.7 ms worst single (the full GC), 94 ms the first frame of a race |
| Drawing calls per frame | ~142 lines, 7 rectangles, 8 texts (the HUD-heavy views) |

**Decision (section 5, step 8): lowest available ~82 KB -> 70-120 KB -> continue, S.Bus only.
No Bluetooth.** The wire is the result, as accepted.

### M1-M3 progress (2026-12-06)

- **Panel:** BGR order, no inversion, `LOAD_FONT2` for the smoke-test label (verified on the
  real screen).
- **Drawing (M1/M2):** StickTime Pi's `lcd.c` compiled unchanged, plus `lcd_begin_band` and
  `lcd_draw_band`; a frame is recorded and drawn 8 rows at a time into a DMA buffer, pushed
  with `pushImageDMA` at 80 MHz. ~20-25 ms per frame for the display; ~15 ms of that is the
  SPI floor at 80 MHz.
- **Fonts:** `tools\gen_fonts.c` rasterises Roboto through StickTime Pi's own `font.c` into
  flash (`src\font_data.h`, 50 KB); `src\font_cyc.c` serves it through the `font.h` API. One
  face is enough: at 320x240 the game only asks for class 0 (13 px regular), plus bold.
- **Input (M3):** `src\sbus.cpp`: UART2, GPIO 22, 100000 8E2; the S.Bus line idles low, so
  `Serial2.setRxInvert(true)` is required — and it must be called **after** `begin()`, because
  the UART setup rewrites the config register and silently drops an inversion set before it.
  16 channels, AETR, failsafe freezes the sticks, frame-lost counted; BOOT (GPIO 0) sends
  EXIT/pause. Verified on the XM+ at 5 V: ~160 frames/s, 0 errors, channels around 986/992/174/986
  at rest. With no receiver the headless stick wobble drives the game, and the automatic track
  walk stops as soon as real frames arrive.
- **Play mode (M3):** the firmware boots into the game's own menu (no test hooks started race);
  a touch press/release becomes `EVT_TOUCH_TAP` with the EdgeTX touch table, BOOT is EXIT,
  serial `e`/`t` inject ENTER/tap for remote testing, `x` prints the game state. The headless
  test walk is still on `g`, and `p` returns to the menu.
- **Recorded text:** a frame records one command per text run (up to 15 chars) instead of one
  per glyph, and the recorder's buffers (288 shapes + 32 texts, 15 KB) are reserved at boot.
  Without that, realloc growth failed once the heap was fragmented and every menu/HUD glyph
  was silently dropped.
- **Stability:** the pool routes blocks by size class (<=1K, <=2K, <=8K, >8K arenas) so small
  strings do not chop the space big tables need; a full GC every 5 frames; an out-of-memory
  frame is collected and retried once, and if that fails the Lua state is reloaded (the current
  track restarts) instead of stopping. Six tracks ran back to back without a recovery.
- **Frame budget:** ~20-28 ms Lua + ~20-25 ms display ≈ 45-55 ms (~20 fps). The 25 fps target
  needs the display pushed while the next Lua frame runs (M2's remaining piece).

What made it fit, in order of effect:

1. **Code in flash** (`src\lua_loader.c`, `tools\build_game.py`, `src\sticktime_code.S`): the
   106,460 bytes of instruction arrays stay in flash, `Proto.code` points there; `lfunc.c` must
   not free those pointers. Saves ~106 KB of Lua heap.
2. **A dedicated Lua pool** (`src\pool.c`): 96 + 64 + 32 + 4x8 KB arenas (229 KB) taken at boot,
   with blocks that coalesce both ways and small blocks kept out of the big arenas. Without it
   the game OOMs at ~frame 100 with 80 KB free but only 3 KB contiguous.
3. **A full GC every 10 frames** (`etx_gc_collect`): the peak was ~218 KB without it, 181-196 KB
   with it, which is what keeps the biggest block inside the pool. The 44 ms spikes are the
   price; M2 should replace them with a tuned incremental GC.
4. Shrinking the host state (`ETX_PATH_MAX` 200, 8 file slots, 1 KB error buffer): ~15 KB.
5. `-O2` and the Lua probes are still in `src\main.cpp`; the probes are now cheap (the 139 KB
   copying-load probe is disabled, its number is above).

The panel needs **no inversion** and **BGR order**: `tft.invertDisplay(false)` and
`-D TFT_RGB_ORDER=TFT_BGR` (owner checked the bars on 2026-12-06: with TFT_RGB, red came
out blue and cyan/yellow swapped). The smoke test's label uses TFT_eSPI font 2, so
`-D LOAD_FONT2` is in the build flags. Serial `i` toggles the inversion.
The frame budget holds: 19 ms of Lua at 25 fps plus ~37 ms of band drawing and SPI at first
(16 rows per band, synchronous pushes) — M2's DMA and a faster SPI clock are what bring the
display time down.

## 12. M4/M5 as built, 2026-12-06

- **Storage:** LittleFS only. `cfg.sd_root = "/"` because Arduino LittleFS already mounts at
  `/littlefs` (an empty root produced `./SCRIPTS/...`, which LittleFS rejects). Reads, atomic
  writes, `mkdir -p`, custom tracks (`c1.txt` becomes track 4) and ghosts
  (`StickTimeGhosts/c<track>.txt`) are verified; a saved best and the selected track survived a
  reset. The microSD slot is not used: the card and the touch controller share VSPI with
  different pins, and no mount was possible at 4 MHz on VSPI, the display bus or `SD.begin(5)`
  with a card known good on a PC.
- **Tracks:** built-in Meadow, Figure 8 and Bando (structures removed: 585 -> 164 bytes of
  source, which is what made Bando fit) plus 8 custom slots. Tracks are removed with
  `tools\remove_track.py`; its entry boundaries are not all `} },` (it once removed Bando by
  accident).
- **Ghosts:** a Practice-mode feature (`gmode == 2`, Settings -> Ghost On); every practice lap
  is recorded and a faster one replaces the ghost, saved immediately to
  `StickTimeGhosts/c<track>.txt`.
- **Audio (M5):** the `playTone` queue is played on GPIO 26 through LEDC channel 0;
  `playHaptic` flashes the RGB LED (GPIO 4/16/17, active low). `audioTick()` drains the queue
  from the loop.
- **Failsafe (M5):** on loss of S.Bus frames or the receiver's failsafe flag the sticks hold
  their last position and a red "SIGNAL LOST"/"FAILSAFE" banner is drawn after the frame.
- **Release hygiene:** `README.md`, GPL-2.0 `LICENSE`, Roboto OFL notice in `docs/`.

Still open: touch calibration page, a release build without the test hooks and diagnostics
commands, and optionally overlapping the display with the next Lua frame for 30 fps.

### Addendum: PPM input and the 30 fps question (2026-12-06)

- **PPM (GPIO 27, tested 2026-12-07):** `src\ppm.cpp` decodes a trainer/receiver PPM stream
  with a CHANGE interrupt. The decoder measures both signal levels (0.6-2.2 ms pulses, sync gap
  > 2.3 ms), so positive- and negative-shift outputs work, and infers the stick centre from the
  observed endpoints; a 12-channel trainer port that output 687..1716 us pulses centred at
  ~1200 us mapped to S.Bus units correctly (mapped sticks at rest: within ~20 units of centre,
  throttle -1024). The centre is calibrated once from the first full span and then frozen, so a
  stick reaching a new endpoint later cannot shift it under the pilot's thumbs. It is
  selected automatically whenever S.Bus has no fresh frames, and a 120 ms silence is treated as
  signal loss (hold sticks + banner). The first version decoded frames but the game loop and the
  axis page still read `g_sbus` directly, so nothing moved; both now use `input_channels()`
  (`gameFrameStep`, `presentFrame`, `displayTask`, `axisDraw`). Serial `f` prints the edge/frame
  counters, raw pulse widths, the inferred centre and a 30 ms pin sample; `F` resets the centre
  calibration. 3.3 V logic, common ground; use a 1 k/2 k divider for a 5 V trainer output.
- **DSM2 satellite (GPIO 27, 2026-12-07):** `src\dsm.cpp` reads a Spektrum DSM2/DSMX
  satellite as an alternative to PPM. It uses UART1 at 115200 8N1 on GPIO 27 (the same pin as
  PPM), parses the 16-byte packets (seven channel-id/position words), converts the 1024/2048
  positions to S.Bus units and publishes AETR in channels 1-4. `M` selects PPM or DSM2 and
  stores the choice in NVS; the board restarts. Bind uses the Spektrum pulse method (`B` = 3
  pulses for DSM2/22 ms, `N` = 5 for DSM2/11 ms, `X` = 9 for DSMX/11 ms). The CYD watches the
  data line on GPIO 27: unplug/replug makes it fall and rise, and one group is sent 50 ms after
  the rise. This was validated with `N` (DSM2 2048): the LED went solid and the channels read
  correctly. `D` prints the packet counters and mapped sticks.
  A satellite bound through a separate receiver turned out to use the **external** packet
  format (two fades bytes, no system byte) in **1024** mode:
  `03 12 06 08 17 56 10 AA 0A 03 1A 02 00 A9 0D F3`. The first parser assumed internal/2048
  and lost byte alignment, so `errors` climbed and the sticks were garbage. The parser now
  slides one byte at a time until a packet has at least four distinct channel IDs, auto-detects
  1024 versus 2048 from the IDs, and rescales the +/-100% servo range (170..854 / 341..1707)
  to the game's full range. With the transmitter off the satellite sent its failsafe positions
  (172,172,1667,960 -> -1024,-1024,853,-40) for ~1 s and then stopped; `errors=0`, `resync=2`
  (startup alignment), and `frames` only advances while the transmitter is on.
  DSM2 2048/11 ms uses two alternating packets (seven and five live channels). The initial
  2048 parser decoded the unused `0xFFFF` slots as channel ID 15; two of them looked like a
  duplicate, so the mode auto-detect fell back to 1024 and the mapping was wrong. Limiting the
  valid IDs to 0..11 and aligning on the system byte fixed it (`res=2048`, `errors=0`, sticks
  at 1008/996/172/960).
  Betaflight's `spektrum_sat_bind` shows that a satellite can bind without a receiver: it sends
  one group of 3/5/7/8/9 pulses about 60 ms after power-up. The CYD's first bind version
  repeated the group for 5 s; the satellite flashed but probably counted too many pulses, so the
  bind did not complete. The CYD now watches the data line on GPIO 27: unplug/replug makes it
  fall and rise, and 50 ms after the rise it sends exactly one group. No GPIO 35 switch or sense
  wire is needed; without a rising data line it falls back to the repeating train. The receiver
  bind remains a fallback. `C` captures the AIL/ELE/RUD centre trim in NVS (throttle untouched),
  which removed the small channel-4 centre offset caused by the transmitter trim.
- **JR X9303 DSC port (2026-12-07):** the X9303's trainer jack is a DSC slave port, not a live
  PPM output. It only outputs when the trainer menu is set to SLAVE, the transmitter is switched
  off with a charged battery, and the DSC cord is plugged in. With the radio connected directly
  to GPIO 27 the line stayed at 0 V (0 edges in the 30 ms probe), so the satellite route above is
  preferred for the X9303; a DSM2 receiver with PPM output would also work.
- **Overclocking:** the ESP32 is rated at 240 MHz (the build already runs it there); 320 MHz is
  an unofficial PLL hack that the Arduino API refuses and that only speeds the Lua half
  (~20-25 %), leaving the 27 ms display untouched. It cannot reach 30 fps and risks stability,
  so it is not used.
- **Display/Lua overlap:** implemented (single-snapshot ping-pong with a core-0 display task,
  `lcd_draw_band_raw`) and measured. Even the smallest useful snapshot (8.2 KB for 160 shapes
  + 10 texts) shrinks the Lua pool from 229 KB to ~221 KB and the game immediately OOMs; the
  build is tuned to within a few KB. The code stays dormant (`overlapOk = false`) until PSRAM
  or a leaner game exists. Practical ceiling without the RAM mod: ~25 fps.
