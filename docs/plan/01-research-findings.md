# StickTime on the CYD - research findings

Collected 2026-12-04 in Plan mode. Everything below was read or measured from the sources named;
figures marked "estimate" are derived, not measured. Companion file: `02-port-plan.md`.

## 1. What StickTime is

- Repo: https://github.com/juricabi/sticktime, branch `main`, commit `648e0b9`, game version
  1.11.0, licence GPL-2.0. A 3D FPV quad simulator written as an EdgeTX Lua tool: 8 tracks plus
  8 of your own, race against up to 3 AI pilots, practice with a ghost, freestyle, gate rush.
- One source file, `src/sticktime.lua` (5,966 lines), built by `build.py` into three editions
  through `--#if COLOR / BW / TEST` blocks:
  - Color: `sdcard/SCRIPTS/TOOLS/StickTime.lua`, 246,495 bytes, 5,399 lines (with test hooks).
    This is the file the browser emulator and StickTime Pi run.
  - B&W: `StickTimeBW.lua` + `StickTimeBW/` (shipped as precompiled `game.luac`, 62 KB).
  - Lite: for the smallest radios (not relevant here).
- Runtime: Lua 5.3 with EdgeTX's number settings (`-DLUA_32BITS -DLUA_FLOORN2I=1
  -DLUA_COMPAT_5_2`: 32-bit integers, single-precision floats). The tests also run it on Lua 5.2.
- A 320x240 landscape screen is a supported layout (the PA01 / V12 radio class).
- Script entry: the chunk returns `{ init = init, run = run }` (built file, lines 5275-5399).
  `run(event, touch)` returns non-zero to close. Physics runs in 80 Hz substeps on the
  measured frame time.

## 2. Two existing hosts to reuse

### 2.1 StickTime Pi - a native C host (the model for this port)

- Repo: https://github.com/juricabi/sticktime-pi, commit `b78dd72`, version 0.2.11, GPL-2.0.
  Its README: "StickTime Pi is a native C host that implements the EdgeTX Lua API, a port of
  the color radio drawing in StickTime's browser emulator (engine.js), with Lua 5.3 using
  EdgeTX's number settings. It draws into RGB565 buffers". The game runs unchanged.
- Reusable files in `host/src/`:

  | File | Lines | Job |
  | --- | --- | --- |
  | `etx.c`, `etx.h` | 1,403 | Lua state, EdgeTX globals and functions, `io` on a folder, events, tone queue |
  | `lcd.c`, `lcd.h` | 876 | RGB565 drawing calls, a literal port of `engine.js`; can record calls and replay them in bands (`lcd_rec.h`) |
  | `font.c`, `font.h` | 471 | Roboto text with the emulator's metrics |
  | `nav.c` | 115 | Menus driven by the sticks |
  | `host/build.sh` line 50 | - | the Lua build flags above |
  | `third_party/lua` | - | Lua 5.3.6 sources |

  Not reusable: video (DRM), input (evdev, WiFi joystick), web server, audio, VTX.
- Tests exist for all three reusable parts (`host/tests/test_etx.c`, `test_lcd.c`,
  `test_font.c`) and can serve as a reference for correct behaviour.

### 2.2 Browser emulator (`web/src/engine.js`, 815 lines)

The readable specification of what the firmware provides to the script:
- CPU cost model and screen classes: lines 11-35.
- Flags and named colours: lines 38-62. Events: lines 64-86.
- Font pixel sizes and line heights per screen class: lines 88-98.
- General API (`getTime`, `getValue`, `getFieldInfo`, `getStickMode`, `playTone`,
  `playHaptic`): lines 363-390. EdgeTX-style `io`: lines 399-434.
- The colour `lcd` functions: lines 476-676.

## 3. Host contract the colour game uses

From the built `StickTime.lua`:

| Need | How the game uses it | Lines |
  | --- | --- | --- |
| Screen size | `LCD_W`, `LCD_H` | 24 |
| Lines | `lcd.drawLine(x1, y1, x2, y2, SOLID, color)`; the game clips to the screen itself | 2620-2673 |
| Filled shapes | `lcd.drawFilledTriangle(... , color, opacity)`, `lcd.drawFilledRectangle(x, y, w, h, color, opacity)`, `lcd.drawRectangle` | 25, 27 |
| Text | `lcd.drawText(x, y, s, flags)`, `lcd.drawNumber`, `lcd.sizeText(s, flags)`; flags carry font size, alignment, `INVERS`, `SHADOWED` and the colour | 4333-5120 |
| Colour | `lcd.RGB(r, g, b)` returns a colour flag (RGB565 in the high 16 bits) | 2393 |
| Sticks | `getValue(id)` with ids from `getFieldInfo("ail" / "ele" / "thr" / "rud")`; -1024..1024 | 1080-1093 |
| Stick mode | `getStickMode()` (1..4), default 2 | 4728-4729 |
| Clock | `getTime()` in 10 ms ticks | 5344 |
| Frame timing | optional globals `STICKTIME_DT` (ms), `STICKTIME_LAT` (s), `STICKTIME_LATK`, `STICKTIME_AV` | 1987, 2389, 5362 |
| Feedback | `playTone(freq, ms, pause)`, `playHaptic(ms)` | 754, 1171 |
| Files | `io.open(path, "r"/"w")`, `io.read(f, n)`, `io.write(f, ...)`, `io.close(f)` for the save file, custom tracks, ghosts | 164, 353, 612-669, 796, 818 |
| Events | `EVT_VIRTUAL_ENTER/EXIT/NEXT/PREV/INC/DEC` (+ `_REPT`), `EVT_TOUCH_TAP` | 29-34 |

Opacity is 0 (solid) to 15 (invisible). Colour flags: bit 15 set means "RGB565 in bits 16-31",
otherwise bits 16-31 index EdgeTX's named colours.

Fonts on a 320x240 screen (`engine.js` "sml" class): 13 px (default), 10 px (`SMLSIZE`),
19 px (`MIDSIZE`), 25 px (`DBLSIZE`); bold variants same sizes.

## 4. Measurements

Method: the built colour game was run on a standard Lua 5.3 (64-bit pointers, 16-byte values)
under the repo's own mock environment (as `test/harness.lua`), races on all tracks, full
garbage collection before each reading. Script: `tools/memprobe.py` in this folder.

### 4.1 Work per frame at 320x240

| | 150 frames per track | 900 frames per track |
| --- | --- | --- |
| Lua VM instructions per frame, average | ~25,100 | ~19,700 |
| Lua VM instructions per frame, busiest track (the Bando) | ~40,100 | ~30,500 |
| Drawing calls per frame (lines, triangles, texts) | ~312 (196, 82, 9) | ~207 (123, 48, 9) |

The first seconds of a race are the busiest views (the quad is near the gates and structures
of the start). Design the frame budget for about 40,000 instructions and about 320 drawing calls.

For comparison, the author estimates about 22 ms per frame on a TX16S-class radio
(STM32F429 at 480x272), and 34 ms in the busiest view (README, "How it stays fast on a radio").

### 4.2 Memory of the colour edition (64-bit Lua, KB)

| Part | KB |
| --- | --- |
| Game code, compiled from source (debug info kept) | 447 |
| Game code, stripped bytecode (what a precompiled file costs) | ~250 |
| Closures and upvalues created when the script starts | ~103 |
| Game data after `init()` | ~40 |
| Extra after a flight (ghost recording and race state) | ~53, then flat |
| **Total while playing** | **~668** (peak between collections ~865) |
| Stripped bytecode file size | 142 |

### 4.3 Calibration and estimates for a 32-bit Lua

- The B&W edition measured the same way: 290 KB. The project documents ~108 KB for it on a
  radio's 32-bit Lua (README, "Memory on B&W radios"). Ratio: about 0.37-0.47 depending on
  how much of the difference is debug info.
- **Estimate** for the colour edition on a 32-bit Lua with stripped bytecode: **~210-270 KB**.
- **Estimate** for the part that is instruction code: ~100-170 KB (5,400 lines of dense Lua).
- These are estimates: a 32-bit Lua build was not available on this PC. Milestone M0 of the
  plan measures the real numbers on the board before any display work starts.

### 4.4 What the ESP32 has

- ESP32-WROOM-32 on the CYD: 4 MB flash, 520 KB SRAM of which about 310-320 KB are usable as
  heap in an Arduino sketch with WiFi and Bluetooth off. **No PSRAM.** (Also stated in
  `ESP32_Telemetry_Multitool/docs/CYD_PORT.md`: "4 MB, 320 KB, no PSRAM".)
- A full 320x240 RGB565 framebuffer is 150 KB.
- The ESP32 heap adds roughly 8-16 bytes of overhead per allocation (estimate); Lua makes many
  thousands of small allocations.

**Conclusion:** the colour edition does not fit next to a full framebuffer, and fits only
narrowly - if at all - on its own. The plan therefore renders in bands, keeps the instruction
code in flash, and uses a pooled allocator. The owner has ruled out the B&W edition as a
substitute, so the plan's first milestone measures whether these measures are enough.

## 5. The board (dual-USB CYD, ST7789)

From `ESP32_Telemetry_Multitool/platformio.ini` (env `cyd2usb`, lines 77-113) and its
`docs/CYD_PORT.md`:

| Function | Pins / facts |
| --- | --- |
| Display | ST7789, 240x320 panel used as 320x240 landscape, BGR order, colour inversion varies by batch (runtime setting exists in the other project) |
| Display SPI | MOSI 13, MISO 12, SCK 14, CS 15, DC 2, backlight 21, reset = EN; 40 MHz |
| Touch | XPT2046 resistive (one finger), own SPI bus: CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36 |
| SD card | CS 5, MOSI 23, SCK 18, MISO 19 |
| RGB LED | red 4, green 16, blue 17 (active low) |
| Speaker | GPIO 26 |
| Light sensor | GPIO 34 (input only) |
| Free pins | 22 and 27 (input/output), 35 (input only) |
| Not usable | 1 and 3 (shared with the USB-UART chip) |
| USB | Both ports (micro-USB and USB-C) connect only to the UART chip; the ESP32 has no native USB, so the board is neither a USB device nor a USB host |

Display link: one frame is 1.23 Mbit, about 31 ms at 40 MHz or 15.5 ms at 80 MHz (ST7789 often
accepts 80 MHz; to be tested). The other project measured ~30 ms per full page at 40 MHz.

The SD card is storage only. It cannot hold the Lua heap: working memory must be in SRAM.

## 6. Local copies made during this research (scratch, safe to delete)

- `%LOCALAPPDATA%\Temp\opencode\sticktime-research` - clone of juricabi/sticktime (`build.py`
  was run in it, so `sdcard/` and `test/build/` are regenerated).
- `%LOCALAPPDATA%\Temp\opencode\sticktime-pi-research` - clone of juricabi/sticktime-pi.
- `%LOCALAPPDATA%\Temp\opencode\sticktime-venv` - Python virtual environment with `lupa` 2.8
  (Lua 5.1-5.5 and LuaJIT for Python), used only for the memory measurements.

Tools found on this PC: Python 3.12, Node.js, PlatformIO Core 6.2.0 (`%USERPROFILE%\.platformio`),
git. Not found: any C compiler for the PC (no gcc, clang, MSYS2), no Lua, no WSL distribution.

## 7. Facts checked against the sources

- Built file size and line count: `build.py` output ("StickTime.lua: 246495 bytes, 5399 lines").
- Lua build flags: `sticktime/tools/build_etxlua.sh` line 15 and `sticktime-pi/host/build.sh` line 50.
- Memory figure for the B&W edition: `sticktime/README.md`, section "Memory on B&W radios".
- Author's frame-time estimate: `sticktime/README.md`, section "How it stays fast on a radio".
- CYD pins and RAM: `ESP32_Telemetry_Multitool/platformio.ini` and `docs/CYD_PORT.md`.
- Bluetooth joystick facts: `sticktime-pi/docs/RESEARCH.md` section 3, and the file list of the
  ExpressLRS repositories (checked 2026-12-04, see section 8).
- Bluetooth memory figure: github.com/h2zero/NimBLE-Arduino issue 107, comment by the library
  author.

## 8. Sticks and Bluetooth (added after the owner's answers)

### 8.1 The ExpressLRS Bluetooth joystick is in the TX module, not the Backpack

- The Backpack firmware (github.com/ExpressLRS/Backpack, tree `6883c5f`) contains no Bluetooth or
  joystick code at all. There is no "Backpack Bluetooth joystick".
- The ExpressLRS TX module firmware has it: `src/lib/BLE/devBLE.cpp` (github.com/ExpressLRS/ExpressLRS).
  It is started from the ExpressLRS Lua script on the radio ("BLE Joystick"), only on modules
  with an ESP32. While it runs the radio does not transmit, and its range is about 3 m.
- It is a standard Bluetooth HID joystick with 8 axes and buttons:
  - Advertised names: `ELRS Joystick` (ExpressLRS 4.x) and `ExpressLRS Joystick` (3.x).
  - Pairs without a PIN.
  - Axes: channels 1-8. Which axis carries which channel differs between 3.x and 4.x:
    3.x: X=CH1, Y=CH2, RX=CH3, RY=CH4, Z=CH5, RZ=CH6.
    4.x: X=CH1, Y=CH2, RY=CH3 (throttle), RZ=CH4 (yaw), Z=CH5, RX=CH6.
  - Buttons 1-8 are channels 9-16.
- StickTime Pi already reads this joystick on a Raspberry Pi (through the operating system's
  Bluetooth HID driver).

### 8.2 What Bluetooth would cost on the CYD

- The CYD would have to be the Bluetooth "central": it scans for the joystick, connects and
  reads its reports. That needs a Bluetooth stack on the ESP32.
- Memory figure from the author of NimBLE-Arduino (the light stack for the ESP32): 306 KB free
  before starting Bluetooth, 277 KB after one connection in a simple test, so **39 KB** used.
  In the same thread a user reports about 80 KB in a busier setup. Espressif's default stack
  (Bluedroid) needs more than NimBLE.
- The 306 KB free on a plain ESP32 program agrees with the 300-320 KB assumed in section 4.4.
- Not tested: reading this joystick with an ESP32. Nothing in the protocol is unusual (a
  standard HID report sent as notifications), so it should work.

### 8.3 Wired receivers

| Protocol | Signal | Frames | Notes |
| --- | --- | --- | --- |
| S.Bus (FrSky) | 100000 baud, 8 data bits, even parity, 2 stop bits, inverted | 25 bytes, every 14 ms or faster in high-speed mode | 16 channels with 11 bits each, plus a "signal lost" flag. **Decided: this is the one to use** |
| F.Port (FrSky) | 115200 baud, 8N1, inverted, one wire | F.Port 1: 27 bytes; F.Port 2: 28 bytes every 7 ms | carries the same channel data as S.Bus inside its frames |
| CRSF (ExpressLRS) | 420000 baud, 8N1, not inverted | 16 channels with 11 bits each | comes from ExpressLRS receivers |
| PPM | pulse train on one wire | one frame every 22.5 ms or so | lowest resolution of the four |

S.Bus frame, for the implementation (confirm against the real receiver):

- 25 bytes: start `0x0F`, then 22 bytes holding 16 channels x 11 bits packed LSB-first,
  then a flags byte, then end `0x00`.
- Channel values: 172 at full down, 992 at centre, 1811 at full up.
- Flags: bit 3 (0x08) = failsafe, bit 2 (0x04) = frame lost.
- To the game's -1024..1024: `round((ch - 992) * 2048 / 1619)`.

- The ESP32's serial port can invert its input and use the parity and stop bits S.Bus needs, so
  a wire from the receiver to GPIO 22 is enough. PPM could use GPIO 35 later.
- Each of these needs under 1 KB of memory.
- A receiver powered from the board's 5 V pin, bound to the owner's radio, gives wireless
  sticks without any Bluetooth on the CYD.

### 8.4 Conclusion

Bluetooth is technically possible but most likely too expensive in memory next to the colour
edition (about 40 KB at best against an estimated 90-170 KB left for everything else). The owner
has decided: the S.Bus receiver is the plan, and the wire is an acceptable result. Bluetooth
remains an optional stretch goal, to be added only if the measurement on the real board leaves
120 KB or more free with the game running.
