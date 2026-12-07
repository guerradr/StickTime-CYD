# StickTime on the CYD (dual-USB, ST7789) - port plan

Status: APPROVED by the owner 2026-12-04 (decisions in section 10; build steps in
`03-build-runbook.md`). Ready to build.
Companion file: `01-research-findings.md` (the facts this plan rests on).

## 1. Goal

Run StickTime (the EdgeTX FPV quad simulator) on a Cheap Yellow Display, dual-USB revision
(ESP32-WROOM-32, 2.8" ST7789 320x240, resistive touch), as a standalone device, in its
**full-colour 3D edition** (decided: the B&W edition is not an acceptable substitute).

Project folder: `C:\Users\adigu\Documents\StickTime` (new, empty). Separate project; nothing is
added to `ESP32_Telemetry_Multitool` (its `cyd2usb` environment is copied as the starting point).

## 2. Approach: run the real game, do not rewrite it

StickTime is one Lua script. The author already runs it unchanged on three hosts (radio firmware,
browser emulator, and StickTime Pi - a native C program). The CYD port is a fourth host:

```
PC (one-time build step)
  src/sticktime.lua --build.py--> StickTime.lua --luac (Lua 5.3, EdgeTX number settings, stripped)
                                --> sticktime.luac  embedded in the ESP32's flash

ESP32 firmware
  +----------------------------------------------------------------+
  | StickTime.lua running on Lua 5.3.6                             |
  |   (int32/float32 like EdgeTX, pooled allocator, code in flash) |
  +----------------------- EdgeTX API (C) -------------------------+
  | getValue/getTime/getStickMode/playTone/io  |  lcd.* draw calls |
  | ported from StickTime Pi etx.c        |   ported from lcd.c   |
  |                                        v                       |
  |                               display list (a few KB/frame)     |
  |                                        v                       |
  |                     band rasteriser -> RGB565 bands (2 x ~10 KB)|
  |                                        v                       |
  |                        DMA SPI -> ST7789 320x240 (landscape)    |
  +----------------------------------------------------------------+
     ^ touch (menus)      ^ sticks (see section 5)                    ^ SD / LittleFS
                                                                    (saves, tracks, ghosts)
```

## 3. What makes this port hard: RAM

| Item | Size |
| --- | --- |
| ESP32-WROOM-32 heap, Arduino, WiFi/BT off (no PSRAM on the CYD) | ~300-320 KB total |
| One full 320x240 RGB565 framebuffer | 150 KB (almost half of it) |
| StickTime colour edition, Lua heap, 32-bit Lua (estimated) | ~210-270 KB |
| of which: the game's code (bytecode loaded into RAM) | ~130-180 KB |

Consequences, which drive the design:

1. **No full framebuffer.** The drawing calls are recorded for one frame (~200-320 calls, a few KB)
   and replayed into horizontal bands that go straight to the panel.
2. **Bytecode is compiled on the PC and stripped** (no debug info: 447 KB -> 250 KB in the
   64-bit measurement). Compiling on the board is impossible (needs more RAM than the chip has).
3. **Instruction code stays in flash.** A small custom loader points each function's instruction
   array into the bytecode blob in flash instead of copying it to RAM. The Lua VM only ever reads
   that array, so this should save an estimated 60-120 KB of RAM. This technique has not been
   tested yet; milestone M0 proves it. Prototypes, constants, strings, closures and data still
   live in RAM.
4. **Pooled Lua allocator.** The ESP32 heap spends roughly 8-16 bytes per allocation; Lua makes
   many thousands of small allocations. A simple pool allocator for small blocks removes most of
   that (EdgeTX does the same on radios).
5. **Garbage collection is run a little every frame**, so that memory in use stays close to the
   minimum (in the measurement, memory between collections rose about 30 % above the minimum).
6. **Ghost recording is off by default** (a setting the game already has); it is the largest
   optional user of memory while flying.

Expected result if all of this works: the game uses roughly 150-210 KB and 90-170 KB remain for
everything else (host buffers, task stacks, touch, storage). These are estimates.

## 4. Building blocks and where they come from

| Piece | Source | Licence | Note |
| --- | --- | --- | --- |
| The game | juricabi/sticktime `main` (648e0b9, v1.11.0), `build.py` | GPL-2.0 | used unchanged |
| EdgeTX API in C | juricabi/sticktime-pi `host/src/etx.c`, `etx.h` | GPL-2.0 | port: file IO and threads become ESP32 calls |
| RGB565 drawing | sticktime-pi `host/src/lcd.c`, `lcd.h`, `lcd_rec.h` | GPL-2.0 | already has record-and-replay-in-bands |
| Fonts | sticktime-pi `host/src/font.c` + `fonts/Roboto-*.ttf` | GPL-2.0 / OFL | pre-rasterised on the PC into bitmaps (no TTF engine on the board) |
| Lua VM | Lua 5.3.6, flags `-DLUA_32BITS -DLUA_FLOORN2I=1 -DLUA_COMPAT_5_2` | MIT | same build flags as sticktime-pi `host/build.sh` |
| Display, touch | TFT_eSPI + XPT2046_Touchscreen, as in `ESP32_Telemetry_Multitool` env `cyd2usb` | - | pins, BGR order and colour inversion already solved there |

The firmware as a whole is GPL-2.0 (it contains ported StickTime Pi code and runs the GPL-2.0
game). Credit juricabi in the README and keep the licence texts. (Decided: yes.)

## 5. Sticks: how the quad is flown

Decided: a **FrSky S.Bus receiver** wired to the board, powered from it and bound to the
owner's radio. The serial signal goes to GPIO 22; the ESP32's serial port does the inversion
and the even-parity/2-stop-bit format S.Bus needs, so no extra parts. The Bluetooth option
stays as an optional stretch goal, only if M0 shows the room.

## 6. Host contract to implement (complete list)

The colour game uses only this EdgeTX surface (details and line references in the findings file):

- Screen: `LCD_W`, `LCD_H` = 320, 240.
- Drawing: `lcd.clear`, `lcd.drawLine(x1,y1,x2,y2,SOLID,color)`,
  `lcd.drawFilledRectangle(x,y,w,h,color,opacity)`, `lcd.drawRectangle`,
  `lcd.drawFilledTriangle(x1,y1,x2,y2,x3,y3,color,opacity)`, `lcd.drawText(x,y,text,flags)`,
  `lcd.drawNumber`, `lcd.sizeText(text,flags)`, `lcd.RGB(r,g,b)`.
- Text flags: font size (`SMLSIZE`, `MIDSIZE`, `DBLSIZE`, default), `RIGHT`, `CENTER`, `INVERS`,
  `SHADOWED`. Fonts for a 320x240 screen: 13 px, 10 px, 19 px, 25 px.
- Input: `getValue(id)` for the four sticks (-1024..1024), `getFieldInfo("ail"/"ele"/"thr"/"rud")`,
  `getStickMode()`, key events (ENTER, EXIT, NEXT, PREV, INC, DEC, touch TAP).
- Time: `getTime()` in 10 ms ticks. Optional `STICKTIME_DT` (frame interval in ms) makes the
  simulation step evenly.
- Feedback: `playTone(freq, ms, pause)`, `playHaptic(ms)`.
- Files (EdgeTX style): `io.open(path, "r"/"w")`, `io.read(f, n)`, `io.write(f, ...)`, `io.close(f)`.
- Entry: the script returns `{ init = init, run = run }`; `run(event, touch)` returns non-zero to quit.

## 7. Milestones

| # | Milestone | Done when |
| --- | --- | --- |
| M0 | Project + RAM gate | New PlatformIO project with env `cyd2usb` builds; display shows a test pattern; Lua 5.3.6 runs on the board; the real game is loaded from the stripped blob and run headless for every track while logging the lowest free memory, Lua memory and time per frame. **Decision point** (below). |
| M1 | EdgeTX API on the board | `etx.c`/`lcd.c` ported; a frame of every track and of the menu can be dumped over serial as an image and matches the browser emulator. |
| M2 | Display pipeline | Recorded calls are replayed in bands to the ST7789 over DMA; measured frame rate at 40 MHz and 80 MHz SPI; target 25 fps or more on the busiest track (the Bando). |
| M3 | Input | Touch navigates the menus; BOOT button pauses; sticks from the S.Bus receiver on GPIO 22 with channel order, inversion and calibration in a settings screen, tested against the owner's receiver. Bluetooth only if M0 allowed it. |
| M4 | Storage | Saves, custom tracks and ghosts on SD or LittleFS; settings (colour inversion, stick mapping) survive a power cycle. |
| M5 | Polish | Tones on the CYD speaker, FPS display, README with wiring and build steps, licence files. |

M0 decision point, from the lowest free memory while the game runs:

| Lowest free memory | Decision |
| --- | --- |
| 120 KB or more | Colour edition, and Bluetooth may be added |
| 70-120 KB | Colour edition; wired receiver only |
| less than 70 KB | Try a reduced build of the colour game: leave out parts of it at build time (scenery, sky detail, minimap, stick view). Measure again. |
| still less than 70 KB | Stop and report. The colour edition does not fit this board with the techniques known now; the owner decides (for example a display board with more memory, or asking the StickTime author for a smaller variant). |

## 8. Risks

| Risk | Likelihood | Mitigation |
| --- | --- | --- |
| Colour edition needs more RAM than the ESP32 has, even with code in flash | medium | measured at M0 before any display work; reduced build; honest stop if that fails too |
| "Code in flash" loader does not work as expected | low | the VM only reads the instruction array; if it fails, M0 shows it on the first day |
| Lua too slow on the ESP32 | low | ~20-40k VM instructions per frame at 320x240; measured at M0; interpreter can be placed in IRAM |
| SPI link limits frame rate (31 ms per frame at 40 MHz) | certain | acceptable at 25-30 fps; try 80 MHz (the owner's project already runs the panel at 40 MHz) |
| Bluetooth wanted but no room | likely | wired receiver is the baseline; decided by numbers at M0 |
| Game needs a newer StickTime than the blob in flash | low | rebuild the blob from upstream; the game itself is not modified |
| Upstream changes break the host | low | stick to a tagged release; the host code is the author's own |
| Battery of small tasks (allocator, loader, fonts) adds up | medium | each is a few hundred lines; all have a reference implementation in sticktime-pi |

## 9. Tooling needed on the PC

- PlatformIO (installed: Core 6.2.0 at `%USERPROFILE%\.platformio`).
- A C compiler for the one-time bytecode build step, because the standard `luac` uses different
  number formats: either MSYS2/MinGW-w64, or Zig (`zig cc`), which StickTime Pi also supports.
  Decided: installing one is OK.
- Python 3 with `lupa` for the memory probe on the PC (optional, verification only).

## 10. Decisions and open questions

Decided by the owner on 2026-12-04:

| # | Question | Answer |
| --- | --- | --- |
| 1 | How to fly | **S.Bus** (a FrSky receiver wired to the board). The wire is an acceptable result if Bluetooth does not fit. |
| 2 | B&W edition as fallback | **No.** The colour edition is required. |
| 3 | Base the host on StickTime Pi's GPL-2.0 code | Yes. |
| 4 | Install a C compiler on the PC | Yes (Zig). |

Nothing is still open. Bluetooth remains an optional stretch goal under the M0 rule
(120 KB or more free with the game running); the owner has accepted that it may not fit.

The concrete build steps, commands, pinout and pitfalls are in `03-build-runbook.md`.
