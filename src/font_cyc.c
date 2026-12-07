/* font.h for the CYD, served from flash: the 320x240 ("sml") class, regular and bold
 * 13 px, rasterised by tools\gen_fonts.c. Only ASCII 32..126 is drawn by this game
 * (its source is pure ASCII); other code points fall back to '?'. The API matches
 * StickTime Pi's font.h so lcd.c is unchanged. */
#include "font.h"
#include "font_cyc.h"
#include "font_data.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const bool FONT_BOLD[FONT_SIZES] = {false, true, false, false, false, true, true, true};

/* engine.js FONT_PX and LINE_H (font.c's CLASSES) */
static const struct { const char *name; int px[FONT_SIZES]; int lh[FONT_SIZES]; } CLASSES[] = {
  { "std", { 16, 16, 9, 13, 24, 32, 64, 48 },      { 21, 20, 12, 17, 29, 40, 69, 51 } },
  { "sml", { 13, 13, 8, 10, 19, 25, 48, 36 },      { 17, 16, 10, 14, 23, 33, 52, 38 } },
  { "lrg", { 22, 22, 12, 18, 33, 44, 88, 66 },     { 27, 28, 17, 23, 42, 55, 95, 70 } },
  { "pc",  { 32, 32, 18, 26, 48, 64, 128, 96 },    { 42, 40, 24, 34, 58, 80, 138, 102 } },
  { "hd",  { 48, 48, 27, 39, 72, 96, 192, 144 },   { 63, 60, 36, 51, 87, 120, 207, 153 } },
};
#define NCLASSES ((int)(sizeof CLASSES / sizeof CLASSES[0]))
#define FONT_PX_MAX 1024

static double js_round(double v) {
  double f = floor(v);
  return v - f >= 0.5 ? f + 1.0 : f;
}

static void set_class(font_class_t *out, int i) {
  memset(out, 0, sizeof *out);
  snprintf(out->name, sizeof out->name, "%s", CLASSES[i].name);
  memcpy(out->px, CLASSES[i].px, sizeof out->px);
  memcpy(out->line_h, CLASSES[i].lh, sizeof out->line_h);
}

void font_class_for(font_class_t *out, int w, int h, const char *name) {
  if (name) {
    for (int i = 0; i < NCLASSES; i++)
      if (!strcmp(name, CLASSES[i].name)) { set_class(out, i); return; }
  }
  if (h == 720) { set_class(out, 3); return; }
  if (h == 1080) { set_class(out, 4); return; }
  if (w == 320 && h == 480) { set_class(out, 0); return; }
  if (h == 480) { set_class(out, 2); return; }
  if (h == 272 || h == 320) { set_class(out, 0); return; }
  if (h == 240) { set_class(out, 1); return; }
  {
    double k = (h > 0 ? h : 272) / 272.0 * 0.78;
    set_class(out, 0);
    snprintf(out->name, sizeof out->name, "custom");
    for (int i = 0; i < FONT_SIZES; i++) {
      int px = (int)js_round(CLASSES[0].px[i] * k), lh = (int)js_round(CLASSES[0].lh[i] * k);
      out->px[i] = px < 1 ? 1 : px > FONT_PX_MAX ? FONT_PX_MAX : px;
      out->line_h[i] = lh < 1 ? 1 : lh;
    }
  }
}

/* ---------------------------------------------------------------- faces and glyphs */

struct font_face {
  const cyd_face_t *f;
};

struct fonts {
  int unused;
};

static struct fonts the_fonts;
static struct font_face faces[2];
static glyph_t glyph_tmp;

fonts_t *fonts_open(const char *dir, char *err, int errlen) {
  (void)dir;
  if (err && errlen) err[0] = 0;
  faces[0].f = CYD_FACES[0];
  faces[1].f = CYD_FACES[1];
  return &the_fonts;
}

fonts_t *fonts_open_stub(float adv_px) {
  (void)adv_px;
  return fonts_open(NULL, NULL, 0);
}

void fonts_close(fonts_t *f) { (void)f; }

font_face_t *fonts_face(fonts_t *f, int px, bool bold) {
  (void)f;
  (void)px;
  return bold ? &faces[1] : &faces[0];
}

int font_asc(const font_face_t *face) { return face->f->asc; }
int font_lh(const font_face_t *face) { return face->f->lh; }
int font_px(const font_face_t *face) { return face->f->px; }
bool font_bold_of(const font_face_t *face) { return face->f->bold != 0; }

const glyph_t *font_glyph(fonts_t *f, font_face_t *face, uint32_t cp) {
  const cyd_face_t *cf = face->f;
  int lo = 0, hi = cf->nglyphs - 1, idx = -1;
  (void)f;
  if (cp < 32 || cp > 126) cp = '?';
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (cf->glyphs[mid].cp == cp) { idx = mid; break; }
    if (cf->glyphs[mid].cp < cp) lo = mid + 1; else hi = mid - 1;
  }
  if (idx < 0) idx = '?' - 32;
  {
    const cyd_glyph_t *g = &cf->glyphs[idx];
    glyph_tmp.adv = g->adv;
    glyph_tmp.w = g->w;
    glyph_tmp.h = g->h;
    glyph_tmp.ox = g->ox;
    glyph_tmp.oy = g->oy;
    glyph_tmp.a = (uint8_t *)(cf->masks + g->off);
  }
  return &glyph_tmp;
}

uint32_t font_utf8_next(const char *s, int len, int *i) {
  const unsigned char *p = (const unsigned char *)s;
  int k = *i;
  unsigned c;
  int need;
  uint32_t cp;
  unsigned lo = 0x80, hi = 0xBF;
  if (k < 0) k = 0;
  if (k >= len) { *i = len > k ? len : k; return 0xFFFD; }
  c = p[k++];
  if (c < 0x80) { *i = k; return c; }
  if (c >= 0xC2 && c <= 0xDF) { need = 1; cp = c & 0x1F; }
  else if (c >= 0xE0 && c <= 0xEF) { need = 2; cp = c & 0x0F; if (c == 0xE0) lo = 0xA0; if (c == 0xED) hi = 0x9F; }
  else if (c >= 0xF0 && c <= 0xF4) { need = 3; cp = c & 0x07; if (c == 0xF0) lo = 0x90; if (c == 0xF4) hi = 0x8F; }
  else { *i = k; return 0xFFFD; }
  while (need--) {
    if (k >= len || p[k] < lo || p[k] > hi) { *i = k; return 0xFFFD; }
    cp = (cp << 6) | (p[k++] & 0x3F);
    lo = 0x80;
    hi = 0xBF;
  }
  *i = k;
  return cp;
}

void font_measure(fonts_t *f, font_face_t *face, const char *s, int len, int *w, int *h) {
  double sum = 0;
  if (s && len < 0) len = (int)strlen(s);
  for (int i = 0; s && i < len;) sum += font_glyph(f, face, font_utf8_next(s, len, &i))->adv;
  {
    double r = js_round(sum);
    if (w) *w = r > 2147483647.0 ? 2147483647 : r < -2147483647.0 ? -2147483647 : (int)r;
  }
  if (h) *h = face->f->lh;
}

void fonts_hold(fonts_t *f, bool hold) { (void)f; (void)hold; }

void fonts_warm(fonts_t *f, const font_class_t *cls) { (void)f; (void)cls; }
