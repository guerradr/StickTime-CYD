// StickTime on the CYD - milestone M0 (runbook section 5).
//
//  1. display smoke test  : colour bars, orientation marks, runtime colour inversion
//  2. Lua runs on the board: heap and blob checks
//  3. speed check         : VM and CPU calibration
//  5-7. the game headless : the EdgeTX host from src\etx.c (StickTime Pi), drawing stubs,
//      the precompiled game from flash, and its own STICKTIME_TEST hooks flying every track.
//
// Serial commands:  i = toggle colour inversion,  r = redraw bars,  h = heap report.

#include <Arduino.h>
#include <freertos/queue.h>
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <Preferences.h>

#include "esp_heap_caps.h"

extern "C" {
#include "etx.h"
#include "pool.h"
#include "plat.h"
#include "sbus.h"
#include "ppm.h"
#include "dsm.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

// board_build.embed_files = data/sticktime.luac
extern const uint8_t blob_start[] asm("_binary_data_sticktime_luac_start");
extern const uint8_t blob_end[] asm("_binary_data_sticktime_luac_end");
// src/sticktime_code.S (.incbin data/sticktime-code.bin), 4-byte aligned
extern const uint8_t code_start[] asm("sticktime_code_start");
extern const uint8_t code_end[] asm("sticktime_code_end");

static TFT_eSPI tft;
static SPIClass touchSpi(VSPI);
static XPT2046_Touchscreen touch(33, 36);

static constexpr int SCR_W = 320;
static constexpr int SCR_H = 240;
static constexpr int TOUCH_RAW_MIN = 200;
static constexpr int TOUCH_RAW_MAX = 3900;

/* touch calibration: raw positions of the top-left, top-right and bottom-left points */
static int16_t calX[3] = {TOUCH_RAW_MIN, TOUCH_RAW_MAX, TOUCH_RAW_MIN};
static int16_t calY[3] = {TOUCH_RAW_MIN, TOUCH_RAW_MIN, TOUCH_RAW_MAX};
static bool calValid = false;

static void touch_map(int rx, int ry, int* sx, int* sy) {
  int x, y;
  const int dx = (int)calX[1] - (int)calX[0];
  const int dy = (int)calY[2] - (int)calY[0];
  if (calValid && dx != 0 && dy != 0) {
    x = ((rx - calX[0]) * (SCR_W - 1)) / dx;
    y = ((ry - calY[0]) * (SCR_H - 1)) / dy;
  } else {
    x = map(constrain(rx, TOUCH_RAW_MIN, TOUCH_RAW_MAX), TOUCH_RAW_MIN, TOUCH_RAW_MAX, 0, SCR_W - 1);
    y = map(constrain(ry, TOUCH_RAW_MIN, TOUCH_RAW_MAX), TOUCH_RAW_MIN, TOUCH_RAW_MAX, 0, SCR_H - 1);
  }
  if (x < 0) x = 0;
  if (x > SCR_W - 1) x = SCR_W - 1;
  if (y < 0) y = 0;
  if (y > SCR_H - 1) y = SCR_H - 1;
  *sx = x;
  *sy = y;
}

static lua_State* L = nullptr;          // the probe state, closed before the game starts
static bool inverted = false;           // this panel needs no ST7789 inversion (owner, 2026-12-06)

// ---------------------------------------------------------------------------------
// reporting

static void reportHeap(const char* tag) {
  const uint32_t freeB = ESP.getFreeHeap();
  const uint32_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  const uint32_t minFree = ESP.getMinFreeHeap();
  const uint32_t luaKB = L ? (uint32_t)lua_gc(L, LUA_GCCOUNT, 0) : 0;
  const uint32_t frag = freeB ? 100u - (100u * largest) / freeB : 0;
  Serial.printf("[heap] %-10s free=%6u largest=%6u min=%6u frag=%2u%% lua=%uKB\n",
                tag, freeB, largest, minFree, frag, luaKB);
}

// Calibration: how fast is this CPU at plain integer work? If this is also slow,
// the Lua numbers are a clock/measurement problem, not a VM problem.
static void cpuBench() {
  constexpr uint32_t N = 5000000;
  volatile uint32_t s = 0;
  const uint32_t t0 = micros();
  for (uint32_t i = 0; i < N; i++) s = s * 3u + i;
  const uint32_t dt = micros() - t0;
  Serial.printf("[cpu] %u volatile add/mul iterations in %u us (%.2f ns/iteration)\n", N, dt,
                dt * 1000.0 / N);
}

// ---------------------------------------------------------------------------------
// what the heap can actually give a pool allocator

__attribute__((unused)) static void probeHeap() {
  static const size_t sizes[] = {262144, 196608, 163840, 131072, 114688, 98304, 65536, 32768};
  Serial.println("[probe] single allocations (each freed immediately):");
  for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
    void* p = heap_caps_malloc(sizes[i], MALLOC_CAP_8BIT);
    Serial.printf("  %6u B: %s\n", (unsigned)sizes[i], p ? "ok" : "fail");
    if (p) free(p);
  }

  static void* ptrs[24];
  size_t n = 0;
  while (n < 24) {
    ptrs[n] = heap_caps_malloc(32768, MALLOC_CAP_8BIT);
    if (!ptrs[n]) break;
    n++;
  }
  Serial.printf("[probe] 32 KB pieces before failure: %u (%u B in total)\n", (unsigned)n,
                (unsigned)(n * 32768));
  for (size_t i = 0; i < n; i++) free(ptrs[i]);
}

// ---------------------------------------------------------------------------------
// display smoke test

static void drawBars() {
  static const uint16_t colours[] = {TFT_RED,   TFT_GREEN, TFT_BLUE,   TFT_CYAN,
                                     TFT_MAGENTA, TFT_YELLOW, TFT_WHITE, TFT_DARKGREY};
  static const char* names[] = {"R", "G", "B", "C", "M", "Y", "W", "K"};

  tft.fillScreen(TFT_BLACK);
  const int barW = SCR_W / 8;
  for (int i = 0; i < 8; i++) {
    tft.fillRect(i * barW, 0, barW, 160, colours[i]);
    tft.drawRect(i * barW, 0, barW, 160, TFT_BLACK);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(names[i], i * barW + barW / 2 - 3, 170, 1);
  }

  // grey ramp: the quickest way to spot a colour inversion or gamma problem
  for (int i = 0; i < 32; i++) {
    const uint8_t v = (uint8_t)(i * 255 / 31);
    tft.drawFastVLine(8 + i, 190, 24, tft.color565(v, v, v));
  }

  // orientation marks: "TL" top-left, a corner box, and a centre cross
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("StickTime CYD", 8, 8, 2);
  tft.drawString("TL", 4, 28, 1);
  tft.drawRect(0, 0, SCR_W - 1, SCR_H - 1, TFT_WHITE);
  tft.drawFastHLine(0, 120, 12, TFT_RED);
  tft.drawFastVLine(160, 108, 24, TFT_RED);
  tft.setTextColor(inverted ? TFT_YELLOW : TFT_GREEN, TFT_BLACK);
  tft.drawString(inverted ? "INV on" : "INV off", 250, 224, 1);
}

static int pendingTouchEvent = 0;
static etx_touch_t pendingTouch;
static int pendingEvent = 0;
static volatile bool touchTaskPaused = false;
static volatile bool displayPaused = false;
static void displayIdle();
static bool showFps = true;
static float fpsValue = 0;
static uint32_t fpsCount = 0, fpsT0 = 0;

static sbus_state g_sbus;
static dsm_state g_dsm;

/* ---------------------------------------------------------------- axis setup (S.Bus mapping) */
static uint8_t axisCh[4] = {0, 1, 2, 3};   /* ail, ele, thr, rud: S.Bus channel index */
static uint8_t axisInv[4] = {0, 0, 0, 0};
static int16_t axisTrim[4] = {0, 0, 0, 0}; /* centre trim in game units (throttle stays 0) */
static uint8_t inputMode = 0;              /* 0 = PPM, 1 = DSM2 satellite (both on GPIO 27) */
static Preferences axisPrefs;

static void axisLoad() {
  axisPrefs.begin("stime", false);
  for (int i = 0; i < 4; i++) {
    char k[6];
    snprintf(k, sizeof k, "m%d", i);
    axisCh[i] = (uint8_t)axisPrefs.getUChar(k, (uint8_t)i);
    snprintf(k, sizeof k, "i%d", i);
    axisInv[i] = (uint8_t)axisPrefs.getUChar(k, 0);
    snprintf(k, sizeof k, "t%d", i);
    axisTrim[i] = (int16_t)axisPrefs.getInt(k, 0);
    if (axisCh[i] > 15) axisCh[i] = (uint8_t)i;
  }
  inputMode = axisPrefs.getUChar("mode", 0);
  if (inputMode > 1) inputMode = 0;
}

static void axisSave() {
  for (int i = 0; i < 4; i++) {
    char k[6];
    snprintf(k, sizeof k, "m%d", i);
    axisPrefs.putUChar(k, axisCh[i]);
    snprintf(k, sizeof k, "i%d", i);
    axisPrefs.putUChar(k, axisInv[i]);
    snprintf(k, sizeof k, "t%d", i);
    axisPrefs.putInt(k, axisTrim[i]);
  }
}

static int axisStick(uint16_t ch, int i) {
  int v = sbus_map(ch);
  if (axisInv[i]) v = -v;
  v -= axisTrim[i];
  if (v < -1024) v = -1024;
  if (v > 1024) v = 1024;
  return v;
}

static uint16_t ppmBuf[16];

/* PPM channels in S.Bus units, padded with centre values; NULL when no recent frame */
static const uint16_t* ppm_channels() {
  int n = ppm_frame(ppmBuf, 16);
  if (n <= 0) return nullptr;
  for (int i = n; i < 16; i++) ppmBuf[i] = 992;
  return ppmBuf;
}

static uint16_t dsmBuf[16];

/* DSM2 satellite channels (already AETR in 0..3); NULL when no recent packet */
static const uint16_t* dsm_channels() {
  int n = dsm_frame(&g_dsm, dsmBuf, 16);
  if (n <= 0) return nullptr;
  for (int i = n; i < 16; i++) dsmBuf[i] = 992;
  return dsmBuf;
}

/* the active stick source: S.Bus while its frames are fresh, otherwise the selected
 * GPIO 27 source (PPM trainer or DSM2 satellite; they share the pin) */
enum InputSource : uint8_t { INPUT_NONE, INPUT_SBUS, INPUT_PPM, INPUT_DSM };

static const char* input_name(InputSource s) {
  return s == INPUT_SBUS ? "S.Bus" : s == INPUT_PPM ? "PPM" : s == INPUT_DSM ? "DSM2" : "none";
}

/* healthy S.Bus first, then the selected GPIO 27 source; a failsafe S.Bus frame is
 * returned only so the banner can say FAILSAFE (the other source takes over if present). */
static const uint16_t* input_channels(InputSource* src, bool* failsafe) {
  if (src) *src = INPUT_NONE;
  if (failsafe) *failsafe = false;

  const bool sbusFresh = g_sbus.frames > 0 && (millis() - g_sbus.last_ms) < 120;
  if (sbusFresh && !g_sbus.failsafe) {
    if (src) *src = INPUT_SBUS;
    return g_sbus.ch;
  }

  if (inputMode == 1) {
    const uint16_t* d = dsm_channels();
    if (d) {
      if (src) *src = INPUT_DSM;
      return d;
    }
  } else {
    const uint16_t* p = ppm_channels();
    if (p) {
      if (src) *src = INPUT_PPM;
      return p;
    }
  }

  if (sbusFresh) {                 /* the receiver is in failsafe and the other source is quiet */
    if (src) *src = INPUT_SBUS;
    if (failsafe) *failsafe = true;
    return g_sbus.ch;
  }
  return nullptr;
}

static void axisDraw(int sel, bool forceFull) {
  static const char* nm[4] = {"AIL", "ELE", "THR", "RUD"};
  static int lastSel = -1;
  InputSource src;
  bool failsafe = false;
  const uint16_t* ch = input_channels(&src, &failsafe);
  const bool full = forceFull || sel != lastSel;

  if (full) {
    tft.fillScreen(TFT_BLACK);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("Axis setup (S.Bus/PPM/DSM2)", 6, 4, 2);
    tft.drawString("tap a row, then a button", 6, 174, 1);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawRect(4, 196, 64, 28, TFT_WHITE);   tft.drawString("CH-", 14, 202, 2);
    tft.drawRect(72, 196, 64, 28, TFT_WHITE);  tft.drawString("CH+", 82, 202, 2);
    tft.drawRect(140, 196, 64, 28, TFT_WHITE); tft.drawString("INV", 152, 202, 2);
    tft.drawRect(208, 196, 52, 28, TFT_WHITE); tft.drawString("SAVE", 212, 202, 2);
    tft.drawRect(264, 196, 52, 28, TFT_WHITE); tft.drawString("EXIT", 268, 202, 2);
    lastSel = sel;
  }

  /* clear the transient "saved" message, then repaint only the live parts */
  tft.fillRect(210, 184, 104, 10, TFT_BLACK);

  for (int i = 0; i < 4; i++) {
    const int y = 34 + i * 30;
    char b[48];
    int v = ch ? sbus_map(ch[axisCh[i]]) : 0;
    if (axisInv[i]) v = -v;
    v -= axisTrim[i];
    if (v < -1024) v = -1024;
    if (v > 1024) v = 1024;
    snprintf(b, sizeof b, "%-3s  CH%2u  %-3s %5d", nm[i], (unsigned)axisCh[i] + 1,
             axisInv[i] ? "inv" : "", v);
    tft.fillRect(2, y - 2, 316, 26, i == sel ? TFT_NAVY : TFT_BLACK);
    tft.setTextColor(i == sel ? TFT_WHITE : TFT_LIGHTGREY, i == sel ? TFT_NAVY : TFT_BLACK);
    tft.drawString(b, 8, y, 2);
  }

  tft.fillRect(6, 158, 310, 12, TFT_BLACK);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  {
    char sb[40];
    if (src == INPUT_NONE) snprintf(sb, sizeof sb, "input: no frames");
    else snprintf(sb, sizeof sb, "input: %s%s", input_name(src), failsafe ? " FAILSAFE" : " live");
    tft.drawString(sb, 6, 160, 1);
  }
}

/* one tap, or false after 250 ms (the page redraws its live values meanwhile) */
static bool axisTap(int* tx, int* ty) {
  static bool down = false;
  static uint32_t downMs = 0;
  static int sx = 0, sy = 0, cx = 0, cy = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < 250) {
    sbus_poll(&g_sbus);
    if (inputMode == 1) dsm_poll(&g_dsm);
    const bool d = touch.touched();
    if (d) {
      const TS_Point p = touch.getPoint();
      touch_map((int)p.x, (int)p.y, &cx, &cy);
      if (!down) {
        down = true;
        downMs = millis();
        sx = cx;
        sy = cy;
      }
    } else if (down) {
      down = false;
      if (millis() - downMs < 900 && abs(cx - sx) + abs(cy - sy) < 16) {
        *tx = cx;
        *ty = cy;
        return true;
      }
    }
    delay(10);
  }
  return false;
}

static void axisPageInner() {
  int sel = 0;
  bool saved = false;
  bool first = true;
  for (;;) {
    axisDraw(sel, first);
    first = false;
    if (saved) {
      tft.setTextColor(TFT_GREEN, TFT_BLACK);
      tft.drawString("saved", 218, 186, 1);
      saved = false;
    }
    int x, y;
    if (!axisTap(&x, &y)) {
      if (digitalRead(0) == LOW) {          /* BOOT leaves the page too */
        delay(50);
        while (digitalRead(0) == LOW) delay(10);
        return;
      }
      continue;
    }
    if (y >= 34 && y < 34 + 4 * 30 && x < 260) {
      sel = (y - 34) / 30;
    } else if (y >= 196 && y < 226) {
      if (x >= 4 && x < 68) axisCh[sel] = (uint8_t)((axisCh[sel] + 15) % 16);
      else if (x >= 72 && x < 136) axisCh[sel] = (uint8_t)((axisCh[sel] + 1) % 16);
      else if (x >= 140 && x < 204) axisInv[sel] = axisInv[sel] ? 0 : 1;
      else if (x >= 208 && x < 260) { axisSave(); saved = true; }
      else if (x >= 264) return;
    }
  }
}

/* pause the touch task while the page reads the panel itself */
static void axisPage() {
  touchTaskPaused = true;
  displayPaused = true;
  vTaskDelay(pdMS_TO_TICKS(30));
  displayIdle();
  axisPageInner();
  displayPaused = false;
  touchTaskPaused = false;
  vTaskDelay(pdMS_TO_TICKS(30));
}

/* touch calibration: three points; the raw coordinates are stored and every touch is mapped
 * through them (this also copes with a panel whose axes are swapped or inverted) */
static void touch_cal_load() {
  axisPrefs.begin("stime", false);
  if (axisPrefs.isKey("cx0")) {
    calX[0] = (int16_t)axisPrefs.getInt("cx0", TOUCH_RAW_MIN);
    calY[0] = (int16_t)axisPrefs.getInt("cy0", TOUCH_RAW_MIN);
    calX[1] = (int16_t)axisPrefs.getInt("cx1", TOUCH_RAW_MAX);
    calY[1] = (int16_t)axisPrefs.getInt("cy1", TOUCH_RAW_MIN);
    calX[2] = (int16_t)axisPrefs.getInt("cx2", TOUCH_RAW_MIN);
    calY[2] = (int16_t)axisPrefs.getInt("cy2", TOUCH_RAW_MAX);
    calValid = true;
  }
}

static void touch_cal_save() {
  axisPrefs.putInt("cx0", calX[0]);
  axisPrefs.putInt("cy0", calY[0]);
  axisPrefs.putInt("cx1", calX[1]);
  axisPrefs.putInt("cy1", calY[1]);
  axisPrefs.putInt("cx2", calX[2]);
  axisPrefs.putInt("cy2", calY[2]);
}

static void touchCalPage() {
  touchTaskPaused = true;
  displayPaused = true;
  vTaskDelay(pdMS_TO_TICKS(30));
  displayIdle();
  const int px[3] = {16, SCR_W - 16, 16};
  const int py[3] = {16, 16, SCR_H - 16};
  int rx[3], ry[3];
  for (int k = 0; k < 3; k++) {
    tft.fillScreen(TFT_BLACK);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("Touch calibration", 84, 70, 2);
    tft.drawString(k == 0 ? "tap the top-left mark" : k == 1 ? "tap the top-right mark"
                                                             : "tap the bottom-left mark",
                   76, 100, 1);
    tft.drawFastHLine(px[k] - 10, py[k], 21, TFT_RED);
    tft.drawFastVLine(px[k], py[k] - 10, 21, TFT_RED);
    bool down = false;
    long sx = 0, sy = 0;
    int n = 0;
    for (;;) {
      if (touch.touched()) {
        const TS_Point p = touch.getPoint();
        down = true;
        sx += p.x;
        sy += p.y;
        n++;
      } else if (down) {
        break;
      }
      delay(5);
    }
    rx[k] = n ? (int)(sx / n) : 0;
    ry[k] = n ? (int)(sy / n) : 0;
    delay(250);
  }
  calX[0] = (int16_t)rx[0]; calY[0] = (int16_t)ry[0];
  calX[1] = (int16_t)rx[1]; calY[1] = (int16_t)ry[1];
  calX[2] = (int16_t)rx[2]; calY[2] = (int16_t)ry[2];
  calValid = true;
  touch_cal_save();
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_GREEN, TFT_BLACK);
  tft.drawString("calibration saved", 84, 110, 2);
  delay(800);
  displayPaused = false;
  touchTaskPaused = false;
  vTaskDelay(pdMS_TO_TICKS(30));
}


// Touch: a task polls the panel every 10 ms and queues taps and swipes, so the game's
// 50 ms frame time does not make the screen feel slow. Swipes become the wheel events the
// game's lists use (drag up = down the list).
struct TouchMsg {
  int ev, x, y, sx, sy, dx, dy;
};
static QueueHandle_t touchQ = nullptr;
static volatile uint32_t touchTaskTicks = 0;

static void touchPollTask(void*) {
  sbus_begin();          /* UART2 on core 0: the 100k interrupts stay off the game core */
  bool down = false;
  uint32_t downMs = 0;
  int sx = 0, sy = 0, cx = 0, cy = 0, stepY = 0;
  for (;;) {
    if (touchTaskPaused) {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    touchTaskTicks++;
    sbus_poll(&g_sbus);   /* drain the 100k S.Bus UART while the frame loop is blocked */
    const bool d = touch.touched();
    if (d) {
      const TS_Point p = touch.getPoint();
      touch_map((int)p.x, (int)p.y, &cx, &cy);
      if (!down) {
        down = true;
        downMs = millis();
        sx = cx;
        sy = cy;
        stepY = cy;
      } else {
        const int dy = cy - stepY;
        if (dy <= -24 || dy >= 24) {
          TouchMsg m = {};
          m.ev = dy <= -24 ? 0x1E00 : 0x1D00;   /* EVT_VIRTUAL_NEXT / PREV */
          xQueueSend(touchQ, &m, 0);
          stepY = cy;
        }
      }
    } else if (down) {
      down = false;
      const int moved = abs(cx - sx) + abs(cy - sy);
      if (millis() - downMs < 900 && moved < 14) {
        TouchMsg m = {};
        m.ev = 0x1004;                         /* EVT_TOUCH_TAP */
        m.x = cx;
        m.y = cy;
        m.sx = sx;
        m.sy = sy;
        m.dx = cx - sx;
        m.dy = cy - sy;
        xQueueSend(touchQ, &m, 0);
        Serial.printf("[touch] tap %d,%d\n", cx, cy);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

static void pumpTouch() {
  if (!touchQ) return;
  TouchMsg m;
  while (xQueueReceive(touchQ, &m, 0) == pdTRUE) {
    if (m.ev == 0x1004) {
      pendingTouch.x = m.x;
      pendingTouch.y = m.y;
      pendingTouch.start_x = m.sx;
      pendingTouch.start_y = m.sy;
      pendingTouch.slide_x = m.dx;
      pendingTouch.slide_y = m.dy;
      pendingTouch.tap_count = 1;
      pendingTouchEvent = m.ev;
    } else {
      pendingEvent = m.ev;
    }
  }
}

// ---------------------------------------------------------------------------------
// Lua probes (steps 2-3)

static int l_print(lua_State* Ls) {
  const int n = lua_gettop(Ls);
  for (int i = 1; i <= n; i++) {
    const char* s = luaL_tolstring(Ls, i, nullptr);
    if (i > 1) Serial.print('\t');
    Serial.print(s ? s : "?");
    lua_pop(Ls, 1);
  }
  Serial.println();
  return 0;
}

static bool checkBlobHeader() {
  const size_t size = (size_t)(blob_end - blob_start);
  const uint8_t expected[] = {0x1b, 0x4c, 0x75, 0x61, 0x53, 0x00, 0x19, 0x93,
                              0x0d, 0x0a, 0x1a, 0x0a, 0x04, 0x04, 0x04, 0x04, 0x04};
  bool ok = size >= sizeof(expected);
  for (size_t i = 0; ok && i < sizeof(expected); i++) ok = blob_start[i] == expected[i];
  Serial.printf("[blob] embedded size=%u header=%s\n", (unsigned)size, ok ? "ok" : "BAD");
  return ok;
}

// Measures VM throughput. Each case states how many instructions the loop body
// compiles to, so the numbers can be compared with the "30-80 ns per instruction"
// figure in the runbook (section 5, step 3).
static void luaBench(const char* name, const char* code, uint32_t iterations,
                     uint32_t instructionsPerIteration) {
  const int top = lua_gettop(L);
  const uint32_t t0 = micros();
  const int rc = luaL_dostring(L, code);
  const uint32_t dt = micros() - t0;
  if (rc != LUA_OK) {
    Serial.printf("[lua] %s failed: %s\n", name, lua_tostring(L, -1));
    lua_settop(L, top);
    return;
  }
  lua_settop(L, top);
  const double instr = (double)iterations * instructionsPerIteration;
  Serial.printf("[lua] %-10s %8u us  %5.0f ns/instruction  (%u instrs)\n", name, dt,
                dt * 1000.0 / instr, (unsigned)instr);
}

static void luaSpeedTest() {
  // for ... do end: one FORLOOP per iteration
  luaBench("forloop", "for i = 1, 1000000 do end", 1000000, 1);
  // integer add: ADD + FORLOOP; s stays inside 32-bit range on purpose
  luaBench("int add", "local s=0 for i=1,200000 do s=s+1 end", 200000, 2);
  // float add: the game does mostly fixed-point/float maths
  luaBench("float add", "local s=0.0 for i=1,200000 do s=s+i*0.5 end", 200000, 4);
}

// The copying-loader baseline from M0 step 6: undump the whole blob into RAM with the
// stock allocator, without running the host-less chunk. This is the memory figure the
// custom loader has to beat.
__attribute__((unused)) static void luaLoadBlob() {
  const size_t size = (size_t)(blob_end - blob_start);
  const uint32_t heapBefore = ESP.getFreeHeap();
  const uint32_t luaBefore = (uint32_t)lua_gc(L, LUA_GCCOUNT, 0);

  const int rc = luaL_loadbuffer(L, (const char*)blob_start, size, "@sticktime.luac");
  if (rc != LUA_OK) {
    Serial.printf("[blob] load failed: %s\n", lua_tostring(L, -1));
    lua_pop(L, 1);
    return;
  }

  const uint32_t heapAfter = ESP.getFreeHeap();
  const uint32_t luaAfter = (uint32_t)lua_gc(L, LUA_GCCOUNT, 0);
  Serial.printf("[blob] loaded: heap %u -> %u (%d B), lua %u -> %u KB (+%d KB), type=%s\n",
                heapBefore, heapAfter, (int)heapAfter - (int)heapBefore, luaBefore, luaAfter,
                (int)luaAfter - (int)luaBefore, lua_typename(L, lua_type(L, -1)));

  lua_pop(L, 1);
  lua_gc(L, LUA_GCCOLLECT, 0);
  Serial.printf("[blob] unloaded + full GC: free=%u lua=%uKB\n", ESP.getFreeHeap(),
                (uint32_t)lua_gc(L, LUA_GCCOUNT, 0));
}

static void luaBegin() {
  L = luaL_newstate();
  if (!L) {
    Serial.println("[lua] luaL_newstate failed");
    return;
  }
  luaL_openlibs(L);
  lua_register(L, "print", l_print);

  Serial.printf("[lua] %s, heap after openlibs:\n", LUA_RELEASE);
  reportHeap("lua open");

  if (luaL_dostring(L, "print('lua ok', 1 + 1, _VERSION)") != LUA_OK) {
    Serial.printf("[lua] basic script failed: %s\n", lua_tostring(L, -1));
    lua_pop(L, 1);
  }
  reportHeap("after print");

  luaSpeedTest();
  reportHeap("after speed");

  reportHeap("after blob");

  // the game gets its own, bigger state; free this one first
  lua_close(L);
  L = nullptr;
}

// ---------------------------------------------------------------------------------
// the game, headless (M0 steps 5-7): src\etx.c + drawing stubs + the test hooks

static lcd_t g_lcd;
static etx_config_t g_cfg;
static bool autoAdvanceTracks = true;
static bool gameHeadless = true;
static bool bootWasDown = false;
static constexpr int BAND_ROWS = 8;
static uint16_t* band_buf = nullptr;
static int lastTx = 0;
static bool inputEverSeen = false;   /* an S.Bus or PPM frame with valid sticks arrived */
static volatile bool dumpNextFrame = false;
static bool dma_ok = false;

static const char* bannerText() {
  InputSource src;
  bool failsafe = false;
  const uint16_t* ch = input_channels(&src, &failsafe);
  if (inputEverSeen && !ch) return "SIGNAL LOST";
  if (ch && failsafe) return "FAILSAFE";
  return nullptr;
}

static void drawBanner(const char* msg) {
  if (!msg) return;
  tft.fillRect(92, 2, 136, 20, TFT_RED);
  tft.setTextColor(TFT_WHITE, TFT_RED);
  const int bw = (int)strlen(msg) * 8;   /* built-in font 2: 8 px per character */
  tft.drawString(msg, 92 + (136 - bw) / 2, 6, 2);
}

static void presentFrame() {
  if (!band_buf) return;
  if (dumpNextFrame) {          /* M1 verification: raw RGB565 bands over serial */
    dumpNextFrame = false;
    touchTaskPaused = true;     /* no task output while the binary frame is on the wire */
    {
      int n = 0;
      const rcmd_t* cmds = lcd_calls(&g_lcd, &n);
      int glyphs = 0, first = -1;
      for (int i = 0; i < n; i++)
        if (cmds[i].op == RC_GLYPH) {
          glyphs++;
          if (first < 0) first = i;
        }
      Serial.printf("[lcd] dump: %d calls, %d glyphs, texts=%d glyphcalls=%d", n, glyphs,
                    g_lcd.st.texts, g_lcd.st.glyphs);
      if (first >= 0)
        Serial.printf(", first glyph cp? w=%d h=%d at %d,%d c=%04x", cmds[first].u.gl.g.w,
                      cmds[first].u.gl.g.h, (int)cmds[first].u.gl.x, (int)cmds[first].u.gl.y,
                      cmds[first].c);
      Serial.println();
    }
    Serial.printf("FRAME %d %d %u\n", SCR_W, SCR_H, (unsigned)(SCR_W * SCR_H * 2));
    Serial.flush();
    for (int y = 0; y < SCR_H; y += BAND_ROWS) {
      const int rows = (y + BAND_ROWS <= SCR_H) ? BAND_ROWS : SCR_H - y;
      lcd_draw_band(&g_lcd, band_buf, y, y + rows);
      Serial.write((const uint8_t*)band_buf, (size_t)rows * SCR_W * 2);
    }
    lcd_drop(&g_lcd);
    touchTaskPaused = false;
    return;
  }
  lastTx = lcd_text_count(&g_lcd);
  const char* banner = bannerText();
  for (int y = 0; y < SCR_H; y += BAND_ROWS) {
    const int rows = (y + BAND_ROWS <= SCR_H) ? BAND_ROWS : SCR_H - y;
    lcd_draw_band(&g_lcd, band_buf, y, y + rows);
    static bool told = false;
    if (!told) {
      told = true;
      Serial.println("[lcd] first frame push");
    }
    tft.pushImage(0, y, SCR_W, rows, band_buf);
    /* repaint the banner after each band that crosses it: the next band would
     * otherwise wipe it, which is the flicker seen with a lost signal */
    if (banner && y < 24 && y + rows > 2) drawBanner(banner);
  }
  lcd_drop(&g_lcd);
}
static etx_t* game = nullptr;
static bool gameDone = false;
static bool stoppedScreen = false;

static int gameTrack = 1;
static int gameTracks = 8;
static uint32_t gameFrame = 0;        // frames in the current race
static constexpr uint32_t FRAMES_PER_TRACK = 400;
static constexpr uint32_t FRAME_MS = 40;   // initial simulated interval, 25 fps
static double gameFrameMs = (double)FRAME_MS;  // smoothed real frame interval for STICKTIME_DT
static int64_t gameClockMs = 0;

static uint32_t gameFrameUs = 0, gameFrameMaxUs = 0;
static uint32_t gamePresentUs = 0, gamePresentMaxUs = 0;
static uint32_t gameRenderUs = 0, gamePushUs = 0;
static uint64_t gameFrameSumUs = 0;

static void host_log(void*, const char* line) { Serial.printf("[game] %s\n", line); }

static bool gameStartTrack(int track);
static void gameCensus(const char* tag);

static bool gameStart(bool headless) {
  gameHeadless = headless;
  LittleFS.begin(true);
  if (L) {          // (normally NULL: luaBegin closes its state)
    lua_close(L);
    L = nullptr;
  }

  lcd_t *l = &g_lcd;
  fonts_t *fonts = fonts_open(NULL, NULL, 0);
  font_class_t cls;
  font_class_for(&cls, SCR_W, SCR_H, NULL);
  if (!fonts || lcd_begin_band(l, SCR_W, SCR_H, fonts, &cls) != 0) {
    Serial.println("[game] lcd_begin_band failed");
    return false;
  }

  etx_config_t cfg;
  memset(&cfg, 0, sizeof cfg);
  cfg.sd_root = "/";   /* LittleFS mounts at /littlefs; "/" makes the game paths absolute /SCRIPTS/... */
  cfg.script = "/SCRIPTS/TOOLS/StickTime.luac";
  cfg.test_hooks = headless;   /* the 7 KB of hooks are only worth it for the headless test */
  cfg.lat = 0;             // STICKTIME_LAT = 0
  cfg.av = false;
  cfg.stick_mode = 2;
  cfg.async_writes = false;
  cfg.watchdog_ms = 5000;
  g_cfg = cfg;

  game = etx_new(&g_lcd, &g_cfg);
  if (!game) {
    Serial.println("[game] etx_new failed");
    return false;
  }
  etx_set_log(game, host_log, nullptr);
  etx_set_flash_code(code_start, (size_t)(code_end - code_start));
  Serial.printf("[game] flash code blob %u B\n", (unsigned)(code_end - code_start));

  const uint32_t t0 = millis();
  const int rc = etx_load_mem(game, blob_start, (size_t)(blob_end - blob_start), "StickTime.luac");
  Serial.printf("[game] load %s in %u ms\n", rc == 0 ? "ok" : "FAILED", millis() - t0);
  if (rc != 0) {
    etx_stats_t st;
    etx_stats(game, &st);
    Serial.printf("[game] %s\n", etx_error(game));
    Serial.printf("[game] at failure: free=%u min=%u largest=%u lua=%uKB\n", ESP.getFreeHeap(),
                  ESP.getMinFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                  (unsigned)st.lua_kb);
    return false;
  }
  reportHeap("game loaded");
  {
    etx_stats_t st;
    etx_stats(game, &st);
    Serial.printf("[game] after load: lua=%uKB free=%u largest=%u frag=%u%%\n",
                  (unsigned)st.lua_kb, ESP.getFreeHeap(),
                  heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                  ESP.getFreeHeap() ? 100u - (100u * heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)) / ESP.getFreeHeap() : 0);
  }

  if (!headless) {
    Serial.println("[game] menu mode (touch + BOOT, no test hooks)");
    return true;
  }

  // settings the browser emulator's headless races use
  if (etx_eval(game,
               "local T=STICKTIME_TEST "
               "T.set('ai',3) T.set('batt',0) T.set('map',0) T.set('sticks',0) T.set('sky',0) "
               "collectgarbage('setpause',120) collectgarbage('setstepmul',300)") != 0) {
    Serial.printf("[game] settings: %s\n", etx_error(game));
    return false;
  }

  double info[12] = {0};
  const int n = etx_test_call(game, "info", nullptr, 0, info, 12);
  if (n > 0 && info[0] >= 1) gameTracks = (int)info[0];
  Serial.printf("[game] tracks=%d  hooks=ok\n", gameTracks);
  return gameStartTrack(1);
}

static bool gameStartTrack(int track) {
  char code[128];
  gameTrack = track;
  gameFrame = 0;
  gameFrameSumUs = 0;
  gameFrameMaxUs = 0;
  snprintf(code, sizeof code, "STICKTIME_TEST.track(%d) STICKTIME_TEST.start(1)", track);
  if (etx_eval(game, code) != 0) {
    Serial.printf("[game] track %d: %s\n", track, etx_error(game));
    return false;
  }
  Serial.printf("[game] track %d started, state=%d\n", track, etx_game_state(game));
  gameCensus("start");
  return true;
}

static void gameCensus(const char* tag) {
  char code[512];
  snprintf(code, sizeof code,
           "local T=STICKTIME_TEST local NP,qx,qz,qr,qh,qk,SCN=T.scenery() "
           "local n,g,st=T.info() "
           "print('%s memKB='..math.floor(collectgarbage('count'))..' NP='..NP..' qx='..#qx.."
           "' SCN='..#SCN..' ng='..T.ng())",
           tag);
  if (etx_eval(game, code) != 0) Serial.printf("[game] census %s: %s\n", tag, etx_error(game));
}

/* A last resort for the pool's fragmentation: a fresh Lua state gives back every block the
 * old one had (the pool coalesces them), at the cost of restarting the current track. */
static bool gameReload() {
  Serial.println("[game] reloading the Lua state to reset the heap");
  if (game) {
    etx_free(game);
    game = nullptr;
  }
  game = etx_new(&g_lcd, &g_cfg);
  if (!game) return false;
  etx_set_log(game, host_log, nullptr);
  etx_set_flash_code(code_start, (size_t)(code_end - code_start));
  if (etx_load_mem(game, blob_start, (size_t)(blob_end - blob_start), "StickTime.luac") != 0) {
    Serial.printf("[game] reload failed: %s\n", etx_error(game));
    return false;
  }
  if (!gameHeadless) return true;
  if (etx_eval(game,
               "local T=STICKTIME_TEST "
               "T.set('ai',3) T.set('batt',0) T.set('map',0) T.set('sticks',0) T.set('sky',0) "
               "collectgarbage('setpause',120) collectgarbage('setstepmul',300)") != 0) {
    return false;
  }
  gameFrameMs = (double)FRAME_MS;
  return gameStartTrack(gameTrack);
}

static void drawSplash() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("StickTime", 96, 96, 2);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString("loading the simulator...", 88, 132, 1);
  stoppedScreen = false;
}

static void drawStoppedScreen() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Simulator stopped", 44, 70, 2);
  tft.drawRect(90, 120, 140, 44, TFT_WHITE);
  tft.drawString("RESTART", 122, 132, 2);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString("tap RESTART, or press BOOT", 52, 190, 1);
  stoppedScreen = true;
}

/* ---- audio: the game's playTone queue on the CYD speaker (GPIO 26), haptics on the RGB LED */
static void audioTick() {
  static bool sounding = false;
  static uint32_t endMs = 0, resumeMs = 0, hapticUntil = 0;
  static int pauseMs = 0;
  const uint32_t now = millis();
  if (sounding && now >= endMs) {
    ledcWriteTone(0, 0);
    sounding = false;
    resumeMs = now + pauseMs;
  }
  if (hapticUntil && now >= hapticUntil) {
    digitalWrite(4, HIGH);
    digitalWrite(16, HIGH);
    digitalWrite(17, HIGH);   /* the CYD RGB LED is active low */
    hapticUntil = 0;
  }
  if (!game || sounding || now < resumeMs || hapticUntil) return;
  {
    etx_tone_t t;
    if (etx_take_tones(game, &t, 1) != 1) return;
    pauseMs = t.pause_ms;
    if (t.haptic) {
      digitalWrite(4, LOW);
      digitalWrite(16, LOW);
      digitalWrite(17, LOW);
      hapticUntil = now + (t.len_ms > 0 ? (uint32_t)t.len_ms : 50);
      resumeMs = hapticUntil + pauseMs;
      return;
    }
    if (t.freq > 0) {
      ledcWriteTone(0, t.freq);
      sounding = true;
      endMs = now + (t.len_ms > 0 ? (uint32_t)t.len_ms : 50);
    }
  }
}

/* ---- display task: replay the frame on core 0 while core 1 records the next.
 * ONE snapshot buffer is enough: Lua records into the live recorder while the task draws the
 * previous snapshot; at hand-off we wait for that frame to finish (it usually did during the
 * Lua frame), copy the recorder in and signal. The flash font masks are read-only. */
#define SNAP_CMD 160
#define SNAP_TXT 10
static rcmd_t *snap = nullptr;
static int snapCmdN = 0, snapTxtN = 0;
static SemaphoreHandle_t frameReady = nullptr;
static SemaphoreHandle_t bufFree = nullptr;
static bool overlapOk = false;

static void displayTask(void*) {
  for (;;) {
    xSemaphoreTake(frameReady, portMAX_DELAY);
    if (!displayPaused && band_buf) {
      lcd_t bl = g_lcd;
      const char* banner = bannerText();
      for (int y = 0; y < SCR_H; y += BAND_ROWS) {
        const int rows = (y + BAND_ROWS <= SCR_H) ? BAND_ROWS : SCR_H - y;
        lcd_draw_band_raw(&bl, snap, snapCmdN, snap + SNAP_CMD, snapTxtN, band_buf, y, y + rows);
        tft.pushImage(0, y, SCR_W, rows, band_buf);
        if (banner && y < 24 && y + rows > 2) drawBanner(banner);
      }
    }
    xSemaphoreGive(bufFree);
  }
}

/* wait for the frame being played (if any) so the snapshot can be rewritten */
static void displayIdle() {
  if (!overlapOk) return;
  xSemaphoreTake(bufFree, portMAX_DELAY);
  xSemaphoreGive(bufFree);
}

static bool displayBegin() {
  snap = (rcmd_t*)malloc((size_t)(SNAP_CMD + SNAP_TXT) * sizeof(rcmd_t));
  frameReady = xSemaphoreCreateCounting(1, 0);
  bufFree = xSemaphoreCreateBinary();
  if (!snap || !frameReady || !bufFree) return false;
  xSemaphoreGive(bufFree);
  if (xTaskCreatePinnedToCore(displayTask, "display", 4096, nullptr, 1, nullptr, 0) != pdPASS)
    return false;
  overlapOk = true;
  Serial.println("[lcd] display task up: Lua and the push overlap");
  return true;
}

static void handOffFrame() {
  xSemaphoreTake(bufFree, portMAX_DELAY);      /* the frame being played is done */
  int n = 0, t = 0;
  const rcmd_t* c = lcd_calls(&g_lcd, &n);
  const rcmd_t* tx = lcd_texts(&g_lcd, &t);
  if (n > SNAP_CMD) n = SNAP_CMD;
  if (t > SNAP_TXT) t = SNAP_TXT;
  if (n) memcpy(snap, c, (size_t)n * sizeof(rcmd_t));
  if (t) memcpy(snap + SNAP_CMD, tx, (size_t)t * sizeof(rcmd_t));
  snapCmdN = n;
  snapTxtN = t;
  lcd_drop(&g_lcd);
  xSemaphoreGive(frameReady);
}

static void gameFrameStep() {
  static int lastAil = 0, lastEle = 0, lastThr = -1024, lastRud = 0;
  int ail, ele, thr, rud;
  InputSource src;
  bool failsafe = false;
  const uint16_t* ch = input_channels(&src, &failsafe);
  if (ch && !failsafe) {
    inputEverSeen = true;
    ail = axisStick(ch[axisCh[0]], 0);
    ele = axisStick(ch[axisCh[1]], 1);
    thr = axisStick(ch[axisCh[2]], 2);
    rud = axisStick(ch[axisCh[3]], 3);
    lastAil = ail;
    lastEle = ele;
    lastThr = thr;
    lastRud = rud;
  } else if (inputEverSeen || !gameHeadless) {
    /* link lost or failsafe: hold the last sticks instead of taking over with the wobble */
    ail = lastAil;
    ele = lastEle;
    thr = lastThr;
    rud = lastRud;
  } else {
    // no receiver at all: wobble the sticks like the runbook's probe
    const float i = (float)gameFrame;
    ail = (int)(sinf(i * 0.07f) * 600);
    ele = (int)(-150 + cosf(i * 0.05f) * 500);
    thr = (int)(sinf(i * 0.11f) * 300);
    rud = (int)(sinf(i * 0.03f) * 400);
  }
  etx_set_sticks(game, ail, ele, thr, rud);

  // once a receiver or a PPM trainer has been seen the automatic track walk stays off
  autoAdvanceTracks = gameHeadless && !inputEverSeen;

  // the game steps by the real frame interval (STICKTIME_DT, runbook M2)
  etx_set_global_number(game, "STICKTIME_DT", gameFrameMs);
  gameClockMs += (int64_t)(gameFrameMs + 0.5);
  etx_set_clock_ms(game, gameClockMs);
  memset(&g_lcd.st, 0, sizeof g_lcd.st);

  const int event = pendingEvent;
  pendingEvent = 0;
  const int tevent = pendingTouchEvent;
  pendingTouchEvent = 0;

  const uint32_t t0 = micros();
  int r = tevent ? etx_run_touch(game, tevent, &pendingTouch) : etx_run(game, event);
  if (r < 0 && strstr(etx_error(game), "not enough memory")) {
    /* a transient table needed a contiguous block the fragmented pool could not give:
     * collect, then let the game repeat the frame instead of dying */
    etx_gc_collect(game);
    Serial.println("[game] OOM on a transient block: collected, retrying the frame");
    r = tevent ? etx_run_touch(game, tevent, &pendingTouch) : etx_run(game, event);
  }
  gameFrameUs = micros() - t0;
  if (r >= 0) {
    const uint32_t p0 = micros();
    {
      int cn = 0, ct = 0;
      lcd_calls(&g_lcd, &cn);
      lcd_texts(&g_lcd, &ct);
      if (dumpNextFrame || !overlapOk || cn > SNAP_CMD || ct > SNAP_TXT) presentFrame();
      else handOffFrame();
    }
    gamePresentUs = micros() - p0;
    if (gamePresentUs > gamePresentMaxUs) gamePresentMaxUs = gamePresentUs;
  }
  gameFrameSumUs += gameFrameUs;
  if (gameFrameUs > gameFrameMaxUs) gameFrameMaxUs = gameFrameUs;
  gameFrameMs = gameFrameMs * 0.8 + ((double)(gameFrameUs + gamePresentUs) / 1000.0) * 0.2;
  if (gameFrameMs > 40.0) gameFrameMs = 40.0;   /* cap the step: below 25 fps the sim slows a little, frames stay responsive */
  gameFrame++;
  fpsCount++;
  if (millis() - fpsT0 >= 1000) {
    fpsValue = (float)(fpsCount * 1000.0 / (millis() - fpsT0));
    fpsCount = 0;
    fpsT0 = millis();
  }

  if (r == 1) {
    Serial.println("[game] the script asked to exit");
    gameDone = true;
    displayPaused = true;
    displayIdle();
    drawStoppedScreen();
    return;
  }
  // adaptive GC: a small step every frame, a full collection only when the pool that holds
  // the game's heap runs low (the moment a transient peak could ask for too big a block)
  etx_gc_step(game, 1);
  if (gameFrame % 5 == 0) etx_gc_collect(game);

  if (r < 0) {
    etx_stats_t st;
    etx_stats(game, &st);
    Serial.printf("[game] run error: %s\n", etx_error(game));
    Serial.printf("[game] at error: free=%u largest=%u min=%u lua=%uKB pool=%u/%u frame=%u\n",
                  ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                  ESP.getMinFreeHeap(), (unsigned)st.lua_kb, (unsigned)pool_free_bytes(),
                  (unsigned)pool_largest_free(), (unsigned)gameFrame);
    if (!gameHeadless && gameFrame < 5) {
      /* the full menu does not fit this heap: go straight to a race, which does */
      Serial.println("[game] menu out of memory: starting a race instead");
      if (game) { etx_free(game); game = nullptr; }
      gameDone = false;
      if (gameStart(true)) return;
    }
    if (strstr(etx_error(game), "not enough memory") && gameReload()) {
      Serial.printf("[game] recovered on track %d\n", gameTrack);
      return;
    }
    gameDone = true;
    return;
  }

  if (gameHeadless && (gameFrame == 25 || gameFrame == 75 || gameFrame == 95)) gameCensus("fly");
  if (gameFrame % 25 == 0) {
    etx_stats_t st;
    etx_stats(game, &st);
    Serial.printf("[game] t%02d f%03u state=%d frame=%4u us max=%4u lua=%uKB free=%u "
                  "largest=%u min=%u pool=%u/%u draw=%4u us tx=%d lcd(l/r/t/g)=%d/%d/%d/%d\n",
                  gameTrack, (unsigned)gameFrame, etx_game_state(game), (unsigned)gameFrameUs,
                  (unsigned)gameFrameMaxUs, (unsigned)st.lua_kb,
                  ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                  ESP.getMinFreeHeap(), (unsigned)pool_free_bytes(), (unsigned)pool_largest_free(),
                  (unsigned)gamePresentUs, lastTx, g_lcd.st.lines,
                  g_lcd.st.rects, g_lcd.st.texts, g_lcd.st.glyphs);
    static bool sbusWasValid = false;
    if (g_sbus.valid && !sbusWasValid) {
      sbusWasValid = true;
      Serial.println("[sbus] receiver frames received");
    } else if (!g_sbus.valid && sbusWasValid) {
      sbusWasValid = false;
      Serial.println("[sbus] no frames (headless wobble)");
    }
    if (gameFrame % 100 == 0) {
      Serial.printf("[sbus] frames=%u errors=%u valid=%d failsafe=%d ch=%u,%u,%u,%u "
                    "mapped=%d,%d,%d,%d\n",
                    (unsigned)g_sbus.frames, (unsigned)g_sbus.errors, g_sbus.valid ? 1 : 0,
                    g_sbus.failsafe ? 1 : 0, g_sbus.ch[0], g_sbus.ch[1], g_sbus.ch[2],
                    g_sbus.ch[3], g_sbus.stick[0], g_sbus.stick[1], g_sbus.stick[2],
                    g_sbus.stick[3]);
      ppm_stats_t ps;
      ppm_stats(&ps);
      Serial.printf("[ppm] edges=%u frames=%u ch=%d age=%u last=%uus\n",
                    (unsigned)ps.edges, (unsigned)ps.frames, ps.nframe,
                    (unsigned)ps.age_ms, (unsigned)ps.last_width);
      if (inputMode == 1) {
        Serial.printf("[dsm] valid=%d system=0x%02X res=%u frames=%u errors=%u resync=%u age=%u\n",
                      g_dsm.valid ? 1 : 0, g_dsm.system, g_dsm.hi_res ? 2048u : 1024u,
                      (unsigned)g_dsm.frames, (unsigned)g_dsm.errors, (unsigned)g_dsm.resync,
                      g_dsm.valid ? (unsigned)(millis() - g_dsm.last_ms) : 0);
      }
    }
  }

  if (autoAdvanceTracks && gameFrame >= FRAMES_PER_TRACK) {
    if (gameTrack >= gameTracks) {
      Serial.println("=== M0 DONE: all tracks flown ===");
      reportHeap("M0 done");
      gameDone = true;
    } else {
      gameStartTrack(gameTrack + 1);
    }
  }
}

// ---------------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== StickTime CYD M0 ===");
  Serial.printf("chip=%s cores=%d cpu=%u MHz flash=%u MB\n", ESP.getChipModel(),
                ESP.getChipCores(), getCpuFrequencyMhz(), ESP.getFlashChipSize() / (1024 * 1024));
  Serial.println("commands: i=invert r=bars h=heap p=play g=test d=dump a=axes f=ppm F=ppm-reset M=input B/N/X=DSM-bind D=DSM2 C=trim R=DSM-raw");

  reportHeap("boot");
  checkBlobHeader();
  cpuBench();

  // M1: the band buffer must be DMA-capable and taken before the heap fragments.
  band_buf = (uint16_t*)heap_caps_malloc((size_t)SCR_W * BAND_ROWS * sizeof(uint16_t), MALLOC_CAP_DMA);
  Serial.printf("[lcd] band buffer %u B at %p\n", (unsigned)(SCR_W * BAND_ROWS * 2), (void*)band_buf);

  // the recorded frame's command buffer, also early (see lcd_preallocate_commands)
  if (lcd_preallocate_commands(288, 32) == 0)
    Serial.printf("[lcd] recorder buffers %u + %u B\n", (unsigned)(288 * sizeof(rcmd_t)),
                  (unsigned)(32 * sizeof(rcmd_t)));
  else
    Serial.println("[lcd] recorder buffers: allocation failed");

  // M0 step 4: a dedicated heap for the game, taken before anything else fragments the
  // system heap. The arenas use the biggest blocks the chip hands out at boot.
  pool_init(256u << 10);
  Serial.printf("[pool] total=%u B free=%u B largest=%u B\n", (unsigned)pool_total_bytes(),
                (unsigned)pool_free_bytes(), (unsigned)pool_largest_free());
  Serial.print("[pool] arenas:");
  for (int i = 0; i < pool_arenas(); i++) Serial.printf(" %u", (unsigned)pool_arena_size(i));
  Serial.println();

  // M0 step 1: the panel
  tft.init();
  tft.setRotation(1);  // landscape 320x240
  tft.invertDisplay(inverted);
  tft.setSwapBytes(true);   /* pushImage sends the RGB565 buffer high byte first */
  {
    SPI.begin(18, 19, 23, 5);
    bool sd_ok = SD.begin(5, SPI, 4000000);
    if (!sd_ok) { Serial.println("[sd] tft bus failed, trying default SPI"); sd_ok = SD.begin(5, SPI, 4000000); }
    if (!sd_ok) { Serial.println("[sd] SPI failed, trying SD.begin(5)"); sd_ok = SD.begin(5); }
    plat_set_sd(sd_ok);
    if (sd_ok) Serial.printf("[sd] card %llu MB, type %u\n",
                             (unsigned long long)(SD.cardSize() / (1024ULL * 1024ULL)), (unsigned)SD.cardType());
    else Serial.println("[sd] no card (LittleFS fallback)");
  }
  dma_ok = false;   /* DMA transfers consume the time but the panel does not show them */
  Serial.printf("[tft] ST7789 init, rotation 1, DMA %s, %u MHz HSPI\n", dma_ok ? "on" : "off",
                (unsigned)(SPI_FREQUENCY / 1000000));
  tft.fillScreen(TFT_BLACK);
  drawSplash();
  Serial.printf("[tft] SPI setting %u MHz, swapBytes on\n", (unsigned)(SPI_FREQUENCY / 1000000));

  // touch is on its own SPI bus (25/32/39/33, IRQ 36)
  touchSpi.begin(25, 39, 32, 33);
  touch.begin(touchSpi);
  touch.setRotation(1);
  touch_cal_load();
  touchQ = xQueueCreate(8, sizeof(TouchMsg));
  if (touchQ) xTaskCreatePinnedToCore(touchPollTask, "touch", 2048, nullptr, 2, nullptr, 0);
  Serial.println("[touch] XPT2046 started");

  // M5: the speaker on GPIO 26 (LEDC channel 0) and the RGB LED for haptics
  pinMode(4, OUTPUT); pinMode(16, OUTPUT); pinMode(17, OUTPUT);
  digitalWrite(4, HIGH); digitalWrite(16, HIGH); digitalWrite(17, HIGH);
  ledcSetup(0, 2000, 10);
  ledcAttachPin(26, 0);
  ledcWriteTone(0, 0);
  Serial.println("[audio] speaker and haptic LED ready");



  // M0 steps 2-3: Lua probes
#ifndef STICKTIME_RELEASE
  luaBegin();
#endif

  // M3: the S.Bus receiver on GPIO 22 (works without one: the headless wobble takes over)
  memset(&g_sbus, 0, sizeof g_sbus);
  // (the touch task starts Serial2 on core 0)
  axisLoad();
  memset(&g_dsm, 0, sizeof g_dsm);
  if (inputMode == 1) {
    dsm_begin();                 /* GPIO 27, UART1 */
  } else {
    ppm_begin(PPM_PIN);          /* GPIO 27, edge interrupt */
  }
  Serial.printf("[input] mode=%s on GPIO %d\n",
                inputMode ? "DSM2 satellite" : "PPM trainer", inputMode ? DSM_PIN : PPM_PIN);
  pinMode(0, INPUT_PULLUP);        // BOOT = EXIT/pause while flying
  Serial.println("[sbus] UART2 100000 8E2 inverted on GPIO 22");

  // M0 steps 5-7: the game through the EdgeTX host
  if (!gameStart(false)) {
    Serial.println("[game] not running; probes only");
    gameDone = true;
  }
  Serial.println("=== M0 ready ===");
  reportHeap("setup done");
}

void loop() {
  static uint32_t lastReport = 0;
  const uint32_t now = millis();

  if (inputMode == 1) dsm_poll(&g_dsm);
  pumpTouch();
  audioTick();
  {
    const bool bootDown = digitalRead(0) == LOW;
    if (bootDown && !bootWasDown) pendingEvent = ETX_EVT_EXIT;   /* the BOOT button: EXIT/pause */
    bootWasDown = bootDown;
  }

#ifndef STICKTIME_RELEASE
  while (Serial.available()) {
    const int c = Serial.read();
    if (c == 'd') dumpNextFrame = true;
    if (c == 'i') {
      inverted = !inverted;
      tft.invertDisplay(inverted);
      Serial.printf("[tft] inverted=%d\n", inverted);
      displayPaused = true;
      displayIdle();
      drawBars();
      displayPaused = false;
    } else if (c == 'r') {
      displayPaused = true;
      displayIdle();
      drawBars();
      displayPaused = false;
    } else if (c == 'h') {
      reportHeap("on demand");
    } else if (c == 'g') {
      /* start (or restart) the game from track 1, e.g. after the test screen or M0 DONE */
      if (game) {
        etx_free(game);
        game = nullptr;
      }
      gameDone = false;
      if (gameStart(true)) {
        Serial.println("[game] started from track 1");
      } else {
        gameDone = true;
        Serial.println("[game] could not start");
      }
    } else if (c == 'p') {
      /* the game's own menu: touch and BOOT, no test hooks, no automatic race */
      if (game) {
        etx_free(game);
        game = nullptr;
      }
      gameDone = false;
      if (gameStart(false)) {
        Serial.println("[game] play mode: touch the menu, BOOT = exit");
      } else {
        gameDone = true;
        Serial.println("[game] could not start");
      }
    } else if (c == 't') {
      pendingTouch.x = pendingTouch.start_x = SCR_W / 2;
      pendingTouch.y = pendingTouch.start_y = SCR_H / 2;
      pendingTouch.slide_x = pendingTouch.slide_y = 0;
      pendingTouch.tap_count = 1;
      pendingTouchEvent = 0x1004;
      Serial.println("[touch] injected tap at centre");
    } else if (c == 'w') {
      static int cfg = 0;
      static const uint32_t cfgs[4] = {SERIAL_8E2, SERIAL_8N2, SERIAL_8E1, SERIAL_8N1};
      static const char* names[4] = {"8E2", "8N2", "8E1", "8N1"};
      cfg = (cfg + 1) % 4;
      touchTaskPaused = true;
      Serial2.end();
      Serial2.setRxBufferSize(2048);
      Serial2.begin(100000, cfgs[cfg], 22, -1);
      Serial2.setRxInvert(false);
      Serial.printf("[sbus] 100000 %s\\n", names[cfg]);
      touchTaskPaused = false;
    } else if (c == 'q') {
      static uint32_t baud = 100000;
      baud = (baud == 100000) ? 115200 : 100000;
      touchTaskPaused = true;
      Serial2.end();
      Serial2.setRxBufferSize(2048);
      Serial2.begin(baud, SERIAL_8E2, 22, -1);
      Serial2.setRxInvert(false);
      Serial.printf("[sbus] baud %u 8E2\\n", (unsigned)baud);
      touchTaskPaused = false;
    } else if (c == 'c') {
      /* bit-level look at GPIO 22: pulse widths (us) over ~8 ms, to see baud and polarity */
      touchTaskPaused = true;
      Serial2.end();
      pinMode(22, INPUT);
      delay(5);
      uint32_t edges[256];
      char levels[256];
      int n = 0;
      uint32_t t0 = micros();
      uint32_t last = t0;
      int lastV = digitalRead(22);
      while (n < 255) {
        int v = digitalRead(22);
        uint32_t now = micros();
        if (v != lastV) {
          edges[n] = now - last;
          levels[n] = lastV ? 'H' : 'L';
          n++;
          last = now;
          lastV = v;
        }
        if (now - t0 > 8000) break;
      }
      Serial.printf("[sbus] edges=%d\n", n);
      for (int i = 0; i < n && i < 60; i++) Serial.printf("%c%u ", levels[i], (unsigned)edges[i]);
      Serial.println();
      Serial2.setRxBufferSize(2048);
      Serial2.setRxInvert(false);
      Serial2.begin(100000, SERIAL_8E2, 22, -1);
      touchTaskPaused = false;
    } else if (c == 'b') {
      touchTaskPaused = true;
      delay(50);
      Serial2.setTimeout(50);
      int n = 0;
      Serial.print("[sbus] raw:");
      while (Serial2.available() > 0 && n < 40) {
        Serial.printf(" %02x", (unsigned)Serial2.read());
        n++;
      }
      Serial.println();
      touchTaskPaused = false;
    } else if (c == 'z') {
      Serial2.setRxBufferSize(2048);
      Serial.printf("[task] ticks=%u\n", (unsigned)touchTaskTicks);
    } else if (c == 'v') {
      static bool inv = false;
      inv = !inv;
      touchTaskPaused = true;
      Serial2.end();
      Serial2.setRxBufferSize(2048);
      Serial2.begin(100000, SERIAL_8E2, 22, -1);
      Serial2.setRxInvert(inv);
      Serial.printf("[sbus] rx invert %s (re-begin)\\n", inv ? "on" : "off");
      touchTaskPaused = false;
    } else if (c == '5' || c == '9') {
      char code[64];
      snprintf(code, sizeof code, "STICKTIME_TEST.track(%d) STICKTIME_TEST.start(1)", c - '0');
      if (game && etx_eval(game, code) != 0) Serial.printf("[game] %s\n", etx_error(game));
    } else if (c == '3') {
      if (game && etx_eval(game, "STICKTIME_TEST.track(3) STICKTIME_TEST.start(1)") != 0)
        Serial.printf("[game] %s\n", etx_error(game));
    } else if (c == 'j') {
      if (game && etx_eval(game,
          "local f=io.open('/SCRIPTS/TOOLS/StickTimeTracks/c1.txt','r') "
          "local s=f and io.read(f,60) or nil if f then io.close(f) end "
          "local n,v,d=s and string.match(s,'^%s*([^\\r\\n]+)[\\r\\n]+%s*(%d+)%s+(%d+)') or nil "
          "print('match', n, v, d, s and #s or -1) "
          "if STICKTIME_TEST and STICKTIME_TEST.info then print('info', STICKTIME_TEST.info()) end") != 0)
        Serial.printf("[fs] %s\n", etx_error(game));
    } else if (c == 'u') {
      touchCalPage();
    } else if (c == 'o') {
      if (game && etx_eval(game,
          "local f=io.open('/SCRIPTS/TOOLS/StickTimeTracks/c1.txt','r') "
          "print('open', f ~= nil) "
          "if f then local s=io.read(f, 24) print('read', s) io.close(f) end") != 0)
        Serial.printf("[fs] %s\n", etx_error(game));
    } else if (c == 'n') {
      pendingEvent = 0x1E00;   /* EVT_VIRTUAL_NEXT: list down */
    } else if (c == 'm') {
      if (game && etx_eval(game,
          "local f,err=io.open('/SCRIPTS/TOOLS/test.txt','w') "
          "if not f then print('open failed', err) else io.write(f,'hello m4') io.close(f) "
          "print('wrote test.txt') end") != 0)
        Serial.printf("[fs] %s\n", etx_error(game));
    } else if (c == 'l') {
      /* list the game's storage tree, to check M4 persistence */
      Serial.println("[fs] /SCRIPTS/TOOLS:");
      fs::FS *fsp = (fs::FS *)plat_fs_ptr();
      File dir = fsp->open("/SCRIPTS/TOOLS");
      if (dir) {
        File f = dir.openNextFile();
        while (f) {
          Serial.printf("  %-32s %u\n", f.name(), (unsigned)f.size());
          f = dir.openNextFile();
        }
      } else {
        Serial.println("  (missing)");
      }
      {
        Serial.println("[fs] /SCRIPTS/TOOLS/StickTimeTracks:");
        File td = fsp->open("/SCRIPTS/TOOLS/StickTimeTracks");
        if (td) {
          File f = td.openNextFile();
          while (f) {
            Serial.printf("  %-32s %u\n", f.name(), (unsigned)f.size());
            f = td.openNextFile();
          }
        } else {
          Serial.println("  (missing)");
        }
      }
    } else if (c == 'k') {
      pendingEvent = ETX_EVT_EXIT;
      Serial.println("[game] injected EXIT (pause)");
    } else if (c == 's') {
      Serial.print("[sbus] ch:");
      for (int i = 0; i < 16; i++) Serial.printf(" %u", g_sbus.ch[i]);
      Serial.println();
    } else if (c == 'f') {
      /* PPM diagnostics: counters, the last raw frame, and a 30 ms pin sample. */
      ppm_stats_t st;
      ppm_stats(&st);
      Serial.printf("[ppm] pin=%d edges=%u frames=%u npulses=%d nframe=%d age=%u last=%uus gap=%uus "
                    "min=%u max=%u center=%u locked=%d\n",
                    PPM_PIN, (unsigned)st.edges, (unsigned)st.frames, st.npulses, st.nframe,
                    (unsigned)st.age_ms, (unsigned)st.last_width, (unsigned)st.last_gap,
                    st.min_us, st.max_us, st.center_us, st.center_locked);
      {
        InputSource asrc;
        bool afs = false;
        const uint16_t* ach = input_channels(&asrc, &afs);
        if (ach) {
          Serial.printf("[input] source=%s failsafe=%d mapped=%d,%d,%d,%d\n",
                        input_name(asrc), afs ? 1 : 0,
                        axisStick(ach[axisCh[0]], 0), axisStick(ach[axisCh[1]], 1),
                        axisStick(ach[axisCh[2]], 2), axisStick(ach[axisCh[3]], 3));
        } else {
          Serial.println("[input] source=none");
        }
      }
      uint16_t raw[PPM_MAX_CHANNELS];
      int n = ppm_raw_frame(raw, PPM_MAX_CHANNELS);
      Serial.print("[ppm] raw:");
      for (int i = 0; i < n; i++) Serial.printf(" %u", raw[i]);
      Serial.println();
      Serial.printf("[ppm] level=%d, sampling 30 ms...\n", digitalRead(PPM_PIN));
      uint32_t dur[80];
      char lv[80];
      int ne = 0;
      int lastV = digitalRead(PPM_PIN);
      const uint32_t t0 = micros();
      uint32_t last = t0;
      while (micros() - t0 < 30000 && ne < 80) {
        const int v = digitalRead(PPM_PIN);
        const uint32_t now = micros();
        if (v != lastV) {
          dur[ne] = now - last;
          lv[ne] = lastV ? 'H' : 'L';
          ne++;
          last = now;
          lastV = v;
        }
      }
      Serial.printf("[ppm] probe: %d edges\n", ne);
      for (int i = 0; i < ne; i++) Serial.printf("%c%u ", lv[i], (unsigned)dur[i]);
      Serial.println();
    } else if (c == 'F') {
      ppm_reset_calibration();
      Serial.println("[ppm] centre reset; keep the sticks centred while the endpoints are seen");
    } else if (c == 'M') {
      inputMode = inputMode ? 0 : 1;
      axisPrefs.putUChar("mode", inputMode);
      axisPrefs.end();
      Serial.printf("[input] mode saved: %s; restarting...\n",
                    inputMode ? "DSM2 satellite" : "PPM trainer");
      Serial.flush();
      delay(100);
      ESP.restart();
    } else if (c == 'B' || c == 'N' || c == 'X') {
      if (inputMode != 1) {
        Serial.println("[dsm] select DSM2 first with M");
      } else {
        const int pulses = (c == 'B') ? 3 : (c == 'N') ? 5 : 9;
        Serial.printf("[dsm] %d pulses (%s)\n", pulses,
                      c == 'B' ? "DSM2 22ms" : c == 'N' ? "DSM2 11ms" : "DSMX 11ms");
        dsm_bind(pulses, 8);
      }
    } else if (c == 'D') {
      Serial.printf("[dsm] mode=%s valid=%d system=0x%02X res=%u frames=%u errors=%u resync=%u fades=%u age=%u\n",
                    inputMode ? "DSM2" : "PPM", g_dsm.valid, g_dsm.system,
                    g_dsm.hi_res ? 2048u : 1024u,
                    (unsigned)g_dsm.frames, (unsigned)g_dsm.errors, (unsigned)g_dsm.resync,
                    g_dsm.fades, g_dsm.valid ? (unsigned)(millis() - g_dsm.last_ms) : 0);
      Serial.printf("[dsm] polls=%u bytes=%u buf=%d\n",
                    (unsigned)g_dsm.polls, (unsigned)g_dsm.bytes, g_dsm.buflen);
      Serial.print("[dsm] ch:");
      for (int i = 0; i < DSM_MAX_CHANNELS; i++) Serial.printf(" %u", g_dsm.ch[i]);
      Serial.println();
      InputSource dsrc;
      bool dfs = false;
      const uint16_t* dch = input_channels(&dsrc, &dfs);
      if (dch) {
        Serial.printf("[input] source=%s failsafe=%d mapped=%d,%d,%d,%d\n",
                      input_name(dsrc), dfs ? 1 : 0,
                      axisStick(dch[axisCh[0]], 0), axisStick(dch[axisCh[1]], 1),
                      axisStick(dch[axisCh[2]], 2), axisStick(dch[axisCh[3]], 3));
      } else {
        Serial.println("[input] source=none");
      }
    } else if (c == 'C') {
      InputSource csrc;
      bool cfs = false;
      const uint16_t* cch = input_channels(&csrc, &cfs);
      if (!cch || cfs) {
        Serial.println("[input] no healthy channels; centre the sticks and try again");
      } else {
        for (int i = 0; i < 4; i++) {
          if (i == 2) { axisTrim[i] = 0; continue; }   /* never trim the throttle */
          int v = sbus_map(cch[axisCh[i]]);
          if (axisInv[i]) v = -v;
          axisTrim[i] = (int16_t)v;
        }
        axisSave();
        Serial.printf("[input] trim saved: AIL=%d ELE=%d RUD=%d (throttle untouched)\n",
                      axisTrim[0], axisTrim[1], axisTrim[3]);
      }
    } else if (c == 'R') {
      if (inputMode != 1) Serial.println("[dsm] select DSM2 first with M");
      else dsm_dump_raw(250);
    } else if (c == 'a') {
      axisPage();
    } else if (c == 'e') {
      pendingEvent = ETX_EVT_ENTER;
      Serial.println("[game] injected ENTER");
    } else if (c == 'y') {
      fonts_t* f = fonts_open(NULL, NULL, 0);
      font_class_t fc;
      font_class_for(&fc, SCR_W, SCR_H, NULL);
      font_face_t* face = fonts_face(f, fc.px[0], false);
      const glyph_t* g = font_glyph(f, face, 'A');
      Serial.printf("[font] A: a=%p w=%d h=%d ox=%d oy=%d adv=%.2f asc=%d lh=%d\n", (void*)g->a,
                    g->w, g->h, g->ox, g->oy, (double)g->adv, font_asc(face), font_lh(face));
    } else if (c == 'x') {
      if (game && etx_eval(game,
                           "local t={STICKTIME_TEST.get()} "
                           "print('state', t[16], 'W', LCD_W, 'H', LCD_H)") != 0)
        Serial.printf("[game] %s\n", etx_error(game));
    }
  }
#endif

  if (stoppedScreen) {
    if (pendingTouchEvent || pendingEvent) {
      pendingTouchEvent = 0;
      pendingEvent = 0;
      stoppedScreen = false;
      if (game) {
        etx_free(game);
        game = nullptr;
      }
      gameDone = false;
      gameStart(false);
    }
    return;
  }

  if (game && !gameDone) {
    gameFrameStep();
    return;
  }

  if (now - lastReport >= 2000) {
    lastReport = now;
    reportHeap("idle");
  }
}
