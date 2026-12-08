# Credits

This project is a port, not an original game. Almost all of the design and the code that makes
it fly come from others:

- **StickTime** - the FPV simulator for EdgeTX radios by juricabi
  (https://github.com/juricabi/sticktime), GPL-2.0. The game script, its physics, tracks and
  UI are theirs; this repository ships the colour edition unchanged except for the track-list
  reduction described in `docs/plan/`.
- **StickTime Pi** - the native C host for the same game by juricabi
  (https://github.com/juricabi/sticktime-pi), GPL-2.0. `src/etx.c`, `src/etx.h`, `src/lcd.c`,
  `src/lcd.h`, `src/lcd_rec.h` and the font approach are ports of its host, and the
  `tools/` build steps follow its documentation.
- **Lua 5.3.6** - Lua.org, PUC-Rio, MIT licence (`docs/Lua-5.3.6-MIT.txt`), with EdgeTX's
  number configuration (`-DLUA_32BITS -DLUA_FLOORN2I=1 -DLUA_COMPAT_5_2`).
- **EdgeTX** - the radio firmware whose Lua API and dump format this host emulates, GPL-2.0.
- **Roboto** - Christian Robertson / Google, Apache License 2.0
  (`docs/Roboto-OFL.txt`), rasterised into flash by `tools/gen_fonts.c`.
- **TFT_eSPI** - Bodmer, BSD licence; **XPT2046_Touchscreen** - Paul Stoffregen, MIT licence.
  Both are fetched by PlatformIO, not vendored here.
- **ASCII Aquarium** - https://power-pill.github.io/ASCII-Aquarium/ - the Web Serial flasher
  page's layout and install flow were modelled after it.
- **CYD hardware reference photos** - supplied by the project owner; used to identify the board.
  The first photo shows the factory demo UI, not StickTime.
- **CYD2USB frame image and 3D model** - supplied by the project owner. The frame image was
  generated with Gemini; the simplified board model is `hardware/cyd2usb/3d/`. The back
  silkscreen and trace overlay used in the 3D render is illustrative.

The CYD port work (the flash loader, the heap pool, the band renderer, the S.Bus/PPM drivers,
the memory tuning and the documentation) is by the repository owner, also under GPL-2.0.
