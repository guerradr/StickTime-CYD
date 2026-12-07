# StickTime on the Cheap Yellow Display (dual-USB, ST7789)

Research, plan and build runbook for porting StickTime (https://github.com/juricabi/sticktime)
to the dual-USB CYD board. Written 2026-12-04; approved by the owner the same day.
The project folder is `C:\Users\adigu\Documents\StickTime`. Nothing has been built yet.

## How to start the build

1. Copy these documents into the project folder (PowerShell):

   ```powershell
   Copy-Item "C:\Users\adigu\.opencode\plan\sticktime-cyd\*" "C:\Users\adigu\Documents\StickTime\" -Recurse
   ```

2. Read `03-build-runbook.md` and work through it in order. Section 3 (one-time setup) first:
   it clones the two repositories, installs Zig and builds the bytecode compiler.
3. The first real milestone is M0 in the runbook (section 5): it proves the memory budget on
   the real board before any display work, and decides whether the optional Bluetooth input
   can be added.

| File | What it is |
| --- | --- |
| `00-README.md` | This overview |
| `01-research-findings.md` | What StickTime is, what it needs from its host, the measurements (memory, work per frame), the board's limits, S.Bus and Bluetooth facts |
| `02-port-plan.md` | The port: approach, milestones, decision point, risks, tooling, the decisions made |
| `03-build-runbook.md` | The concrete build steps: setup commands, project layout, `platformio.ini`, M0 procedure, wiring, pitfalls |
| `tools/memprobe.py` | Measures the game's memory use and work per frame on a PC (needs `pip install lupa`) |

## Decisions (owner, 2026-12-04)

- The **colour edition** of the game only; the B&W edition is not a substitute.
- Sticks come from a **FrSky S.Bus receiver** wired to the board (GPIO 22), powered from it.
  The wire is an acceptable result.
- **Bluetooth** (the radio's ExpressLRS TX module as a joystick) is an optional stretch goal,
  added only if M0 shows 120 KB or more free memory with the game running.
- The host is based on **StickTime Pi's GPL-2.0 code**; the firmware is GPL-2.0.
- **Zig** may be installed on the PC for the one-time bytecode build step.
- **M0 result, 2026-12-05:** the colour edition runs all 8 tracks headless with ~82 KB free
  (65 KB heap + 17 KB in its pool) and ~19 ms of Lua per frame, so the Bluetooth stretch goal
  is **not** taken: the S.Bus wire is the result, exactly as the 120 KB rule allowed above.
- **WiFi joystick (2026-12-06):** the ELRS TX module can stream the sticks over WiFi, which is
  the same feature the BLE note pointed at. It is **heavier** than Bluetooth (about 50 KB RAM
  for the WiFi/lwIP stack plus flash), and the game leaves ~88 KB free, below the 120 KB rule;
  it is therefore also out, unless the game's heap is reduced first. The S.Bus wire stands.

## The shape of the port in five lines

- StickTime is one Lua script that already runs unchanged on a native C host (StickTime Pi);
  the CYD port is that host, adapted to the ESP32.
- The board has about 300-320 KB of RAM and no PSRAM; the colour edition needs an estimated
  210-270 KB of Lua heap, so nothing may be wasted: no full framebuffer (render in bands),
  bytecode precompiled and stripped on the PC, instruction code kept in flash, a pooled
  allocator, a small garbage-collection step every frame.
- M0 measures the real numbers on the board first and gates everything else.
- The display is the ST7789 at 320x240 landscape, 40 MHz SPI, exactly the setup already proven
  in `ESP32_Telemetry_Multitool` (env `cyd2usb`).
- Saves, custom tracks and ghosts go to the SD card (or LittleFS) in the same layout as a
  radio's SD card.

## Facts worth remembering

- The ExpressLRS Backpack has **no** Bluetooth joystick; that feature is in the radio's ELRS
  TX module. Bluetooth on the CYD would cost about 40 KB of memory at best.
- The SD card is storage, not memory: it cannot hold the Lua heap, but it can hold the game
  file, saves, tracks and ghosts.
- The game's own test hooks (`STICKTIME_TEST`) drive full races headless - the same trick the
  browser emulator and this project's M0 probe use.
- A 320x240 screen is a layout the game already supports (the PA01/V12 radio class).
