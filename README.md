# StickTime on the CYD2USB

![CYD2USB with StickTime](docs/screens/cyd2usb-frame.png)

**CYD2USB** is the dual-USB Cheap Yellow Display: ESP32-WROOM-32, 2.8" ST7789 320x240,
XPT2046 touch. The colour edition of [StickTime](https://github.com/juricabi/sticktime) runs
natively on it, with no radio firmware and no browser. The game's original Lua script runs on an
EdgeTX-compatible host ported from [StickTime Pi](https://github.com/juricabi/sticktime-pi), with
the game's instructions in flash, a dedicated heap for Lua, and drawing in bands over SPI.

## Screens

![StickTime on the CYD2USB](docs/screens/gameplay.gif)

Captured CYD frames: the game menu, a race and freestyle. The printed frame and a full gameplay
video will be added when available.

## Flash from the browser

The release firmware can be installed without a toolchain from the flasher page:

**https://guerradr.github.io/StickTime-CYD/flasher/**

It uses Web Serial (Chrome or Edge on a desktop) and a merged 4 MB image built by CI. The
LittleFS partition with saves, best times and custom tracks is not erased by a reflash.
The flasher UI follows the Web Serial approach of
[ASCII Aquarium](https://power-pill.github.io/ASCII-Aquarium/).

The image contains the firmware only: a fresh board has the three built-in tracks, and the six
custom tracks in `data/` are installed with `pio run -e cyd2usb -t uploadfs` (which erases that
partition). The site is built by `.github/workflows/pages.yml` on every push to `main`; a fork
only needs GitHub Pages enabled once under **Settings -> Pages -> Source: GitHub Actions**.

### Boards and variants

| Board | Status | Firmware |
| --- | --- | --- |
| **CYD2USB** (dual USB, ST7789 2.8") | **Tested** | default image |
| CYD 2.8" (single USB) | Untested | same image, same pins/panel |
| CYD 2.8" clone with ILI9341 | Untested | `cyd_ili9341_release` image |
| CYD 3.5" (320x480) / 4.0" | Not supported yet | needs a dedicated display/touch port |

The firmware is tuned to the CYD2USB's 2.8" 320x240 ST7789 panel and pinout. The single-USB
2.8" board has the same display, touch and pins, so it uses the same binary; the ILI9341 clone
is built separately (colour order/inversion may need adjusting). The larger 3.5"/4.0" CYDs are
not drop-in: they use different panels, resolutions and pins (some put the backlight on GPIO 27,
which is the PPM/DSM input here), so they need a real port before they can be offered even as
untested images.


## Hardware

### 3D model

| Front | Back |
| --- | --- |
| ![CYD2USB 3D front](docs/screens/cyd2usb-3d-front.png) | ![CYD2USB 3D back](docs/screens/cyd2usb-3d-back.png) |

Rendered from [`hardware/cyd2usb/3d/cyd2usb_board.obj`](hardware/cyd2usb/3d/cyd2usb_board.obj)
with the StickTime menu on the TFT. The back silkscreen and traces are an illustrative overlay;
the model itself has no back texture.

### Board photos

| CYD front (reference) | Front panel, bare |
| --- | --- |
| ![CYD front](docs/screens/cyd2usb-front.jpg) | ![CYD front panel](docs/screens/cyd2usb-front-bare.jpg) |

Reference photos supplied by the project owner. The first screen shows the factory demo, not
StickTime; the game is shown in the screens GIF above.

### Pinout and wiring

| CYD2USB | Connects to | Note |
| --- | --- | --- |
| 5 V | receiver 5 V | the board is powered over USB |
| GND | receiver GND | common ground |
| GPIO 22 | receiver S.Bus signal | 100000 baud, 8E2, inverted in software |
| GPIO 27 | PPM trainer **or** DSM2 satellite data | shared input; selected with `M` |
| 3.3 V / GND | DSM2 satellite power | orange 3.3 V, black GND, 20 mA max |
| touch panel | - | XPT2046 on its own SPI bus (25/32/39, CS 33, IRQ 36) |
| microSD | - | not used by this build (see below) |

The full 2.8" CYD pinout (ESP32-2432S028) is published by ESPBoards:
[pinout diagram](https://cdn.espboards.net/boards/cyd-esp32-2432s028/diagram-400.webp).
The CYD2USB uses the same display/touch/SD buses: display HSPI MISO 12, MOSI 13, SCLK 14,
CS 15, DC 2, backlight 21 (no reset line); touch SCLK 25, MOSI 32, MISO 39, CS 33, IRQ 36;
microSD SCLK 18, MOSI 23, MISO 19, CS 5; RGB LED 4/16/17 (common anode); speaker 26.
GPIO 22, 27 and 35 are the free pins used here (22 = S.Bus, 27 = PPM/DSM, 35 = input-only).

S.Bus from an FrSky/ELRS receiver is 3.3 V and idles low; the firmware inverts the UART in
software, so the signal can be wired directly (a 1 kΩ series resistor is optional protection).
The receiver used during development: FrSky XM+, powered at 5 V.

PPM is decoded on GPIO 27 (0.6-2.2 ms pulses, sync gap > 2.3 ms, 3.3 V logic, common ground;
use a 1 k/2 k divider for a 5 V source). The decoder measures both signal levels, so positive-
and negative-shift trainer outputs both work, and it calibrates the stick centre once from the
observed endpoints (then keeps it fixed) - a 700-1700 us trainer stream and a 1000-2000 us
receiver both map correctly.
PPM is selected automatically when S.Bus has no fresh frames. Tested on 2026-12-07 with a
12-channel trainer output; the development build's `f` command prints the counters, raw pulse
widths and a 30 ms pin sample, and `F` resets the centre calibration.

### DSM2 satellite (optional, shares GPIO 27)

A Spektrum DSM2/DSMX satellite (remote receiver) can be used instead of PPM. It is a 3-wire
3.3 V device: orange = 3.3 V (20 mA max), black = GND, grey = data. Connect the data wire to
GPIO 27 and do not connect the PPM source at the same time.

The satellite and PPM share one pin, so the development build selects the active source with
the `M` command (saved in NVS, the board restarts). The release build has no serial commands:
select DSM2 and bind with the development build once, then flash the release; the setting and
the satellite's bind survive.

Bind procedure (development build). This matches Betaflight's `spektrum_sat_bind`: a satellite
binds directly without a receiver when it receives one group of 3/5/7/8/9 falling pulses about
60 ms after power-up (3 = DSM2 1024/22 ms, 5 = DSM2 2048/11 ms, 7 = DSMX 1024/22 ms,
8 = DSMX 2048/22 ms, 9 = DSMX 2048/11 ms).

1. Connect the satellite to 3.3 V, GND and GPIO 27.
2. Type `M` to select `DSM2 satellite`; the board restarts.
3. Type `B` (3 pulses), `N` (5) or `X` (9). The CYD prints "unplug the satellite, then
   plug it back in".
4. Unplug and replug the satellite. The CYD watches GPIO 27: the line falls when the satellite
   is unplugged and rises when its UART powers up, so it knows the exact power-up and sends one
   pulse group 50 ms later.
5. Put the transmitter in bind mode, then type `D` to check the packet counters.

If the data line never goes high, `B` falls back to a repeating train after 8 s. That can make
the satellite count too many pulses: the LED flashes but the bind may not complete. A satellite
already bound through a receiver is in external mode; it can still be re-bound directly this
way, and the receiver method remains a fallback.

The decoder reads the Spektrum channel IDs and publishes AETR in channels 1-4, so the default
axis mapping works. It accepts both internal packets (system byte) and external packets (a
satellite bound through a receiver, two fades bytes), auto-detects 1024 versus 2048 from the
channel IDs and rescales the +/-100% servo range to the game's full stick range. In 2048/11 ms
mode the satellite sends two alternating 16-byte packets (seven and five live channels); the
decoder aligns on the system byte and treats 0xFFFF and channel IDs above 11 as unused. `D`
shows `res=1024` or `2048`, `errors` and `resync`; a couple of `resync` bytes at startup are
normal.
A satellite already bound through a receiver needs no `B` - just `M` and `D`. After the RF link
is lost a satellite sends its failsafe channel values for about a second, so set the failsafe
throttle low before flying. `f`/`F` remain the PPM diagnostics; `D` is the DSM2 diagnostic.

**Receiver-bound satellites.** A satellite bound through a receiver is in external mode; that
is fine for reading. It can be re-bound directly as the internal/A remote with the one-shot
procedure above, or you can simply keep using the receiver to bind it. The CYD `B` pulses are
not limited to "internal-only" satellites; the earlier failure was the repeating pulse train,
not the satellite's role.

**Centre trim.** The DSM2 centre is the transmitter's servo centre; trims or subtrim can leave
an axis a few units off. Centre the sticks and type `C` - the CYD stores the AIL/ELE/RUD
centre trim (throttle is untouched). `a` shows the trimmed values; `C` again after changing the
transmitter trim.

## Controls

- **Touch**: tap menu items; drag up/down in lists; the game's own UI is used.
- **BOOT** (GPIO 0): EXIT / back / pause.
- The game starts in its own menu after boot.
- `u` on the serial console opens touch calibration (three taps); `a` opens the channel
  mapping (S.Bus, PPM or DSM2 channels to ail/ele/thr/rud, invert, saved to NVS). With the
  sticks centred, `C` captures the AIL/ELE/RUD centre trim (throttle is never trimmed).

## Build

Requirements: Python 3, git, PlatformIO Core 6.2+, and (only to regenerate the game blobs) Zig.

```powershell
# 1. the game and the host it was ported from (read-only references)
git clone https://github.com/juricabi/sticktime vendor\sticktime
git -C vendor\sticktime checkout 648e0b9
git clone https://github.com/juricabi/sticktime-pi vendor\sticktime-pi
git -C vendor\sticktime-pi checkout b78dd72

# 2. the game file
python vendor\sticktime\build.py

# 3. the bytecode + aligned code blob (needs Zig and tools\third_party\lua-5.3.6\luac.c)
.\tools\build_luac.ps1 -ZigPath C:\tools\zig-x86_64-windows-0.17.1\zig.exe
python tools\build_game.py

# 4. build and flash the CYD2USB
pio run -e cyd2usb -t upload
```

`data\sticktime.luac` and `data\sticktime-code.bin` are committed, so steps 1-3 are only needed
when the game changes. The development build has serial diagnostics and test hooks; the release
build has neither:

```powershell
pio run -e cyd2usb_release -t upload     # CYD2USB: ~840 KB flash, ~25 KB static RAM
pio run -e cyd_ili9341_release -t upload # UNTESTED: 2.8" ILI9341 clone, same pinout
```

Storage image (custom tracks, if you add them to `data/`): `pio run -e cyd2usb -t uploadfs`.

## Storage

Saves, bests, custom tracks and ghosts live in LittleFS (1.4 MB) in the radio layout:

```
/SCRIPTS/TOOLS/StickTime.dat
/SCRIPTS/TOOLS/StickTimeTracks/c1.txt .. c8.txt
/SCRIPTS/TOOLS/StickTimeGhosts/c<track>.txt
```

Meadow, Figure 8 and Bando are built in (Bando without scenery), plus six custom tracks shipped
in `data/` (MultiGP UTT 2017, Dive Tower, Slalom, Hoop Forest, Grand Prix, Pro Track). Custom
tracks are read only when selected, so the track list costs no heap.

The microSD slot is not used: on this board the card and the touch controller share the VSPI
peripheral with different pin sets, and no mount succeeded with a card known good on a PC.

## Limits

- ~25 fps at 320x240; memory is the binding constraint (about 172 KB of Lua heap plus a 14 KB
  frame recorder).
- Overclocking is not used: the ESP32 is rated at 240 MHz and only the Lua half would gain.
- A display/Lua overlap is implemented but dormant (`overlapOk = false`): even its smallest
  snapshot (8 KB) pushes the Lua heap into OOM. Without a PSRAM mod it cannot be enabled.
- Sound: `playTone` on GPIO 26; `playHaptic` flashes the RGB LED. The speaker was not tested
  on hardware yet.
- Failsafe: sticks hold their last position and "SIGNAL LOST"/"FAILSAFE" is shown.

## Repository layout

```
src/            firmware (etx host, Lua loader, pool, lcd, fonts, sbus, ppm, main)
lib/lua53/      Lua 5.3.6 sources (EdgeTX number configuration)
data/           embedded game blobs + LittleFS image (custom tracks)
tools/          PC tools: build_game.py, build_luac.ps1, gen_fonts.c, import_tracks.py, ...
docs/plan/      research, port plan and build runbook (how this was built)
docs/flasher/   Web Serial flasher page and manifests
docs/screens/   CYD2USB frame/3D renders, captured screens and gameplay GIF
hardware/cyd2usb/  front frame image + simplified 3D board model
docs/           Roboto OFL notice, Lua licence, screenshots
```

## Licence and credits

- Firmware: GPL-2.0, see `LICENSE`.
- StickTime (game) and StickTime Pi (host) by juricabi, GPL-2.0.
- Lua 5.3.6 (Lua.org, PUC-Rio, MIT) with EdgeTX's number configuration.
- Roboto font, Apache License 2.0 (`docs/Roboto-OFL.txt`).
- TFT_eSPI (Bodmer, BSD) and XPT2046_Touchscreen (Paul Stoffregen, MIT), fetched by PlatformIO.

See `CREDITS.md` for details.
