/* Flash font data for the CYD: the 320x240 class ("sml") of engine.js, regular and bold
 * 13 px, rasterised at build time by tools\gen_fonts.c from StickTime Pi's font.c.
 * src\font_cyc.c serves it through the font.h API that lcd.c uses. */
#ifndef FONT_CYC_H
#define FONT_CYC_H

#include <stdint.h>

typedef struct {
  uint16_t cp;
  float adv;
  int16_t w, h;
  int16_t ox, oy;
  uint32_t off;          /* into the face's mask array */
} cyd_glyph_t;

typedef struct {
  int px, bold, asc, lh, nglyphs;
  const cyd_glyph_t *glyphs;
  const uint8_t *masks;
} cyd_face_t;

extern const cyd_face_t *const CYD_FACES[2];
extern const int CYD_FACE_COUNT;

#endif
