#include "sbus.h"

#include <Arduino.h>

extern "C" {

#define SBUS_RX_PIN 22
#define SBUS_BAUD 100000
#define SBUS_TIMEOUT_MS 500

static uint8_t frame[25];
static int fill = 0;
static uint32_t last_frame_ms = 0;

void sbus_begin() {
  Serial2.setRxBufferSize(512);    /* the core-0 task drains it every 10 ms */
  Serial2.begin(SBUS_BAUD, SERIAL_8E2, SBUS_RX_PIN, -1);
  Serial2.setRxInvert(true);   /* S.Bus idles low: invert the receiver line */
  fill = 0;
  last_frame_ms = 0;
}

int sbus_map(uint16_t ch) {
  int32_t v = ((int32_t)ch - 992) * 2048 / 1619;
  if (v > 1024) v = 1024;
  if (v < -1024) v = -1024;
  return (int)v;
}

bool sbus_poll(sbus_state *s) {
  bool got = false;

  while (Serial2.available() > 0) {
    const uint8_t b = (uint8_t)Serial2.read();

    if (fill == 0 && b != 0x0F) continue;      /* hunt for the start byte */
    frame[fill++] = b;
    if (fill < 25) continue;

    fill = 0;
    if (frame[24] != 0x00) {
      s->errors++;
      continue;
    }
    s->frame_lost = (frame[23] & 0x04) != 0;      /* flag bit 2 */
    s->failsafe = (frame[23] & 0x08) != 0;        /* flag bit 3 */
    for (int i = 0; i < 16; i++) {
      const int byte = 1 + (i * 11) / 8;
      const int bits = (i * 11) % 8;
      /* an 11-bit value can straddle three bytes (channel 2 does: stream bits 22..32) */
      const uint32_t w = (uint32_t)frame[byte] | ((uint32_t)frame[byte + 1] << 8) |
                         ((uint32_t)frame[byte + 2] << 16);
      s->ch[i] = (uint16_t)((w >> bits) & 0x07FF);
    }
    s->stick[0] = sbus_map(s->ch[0]);          /* AETR: ail, ele, thr, rud */
    s->stick[1] = sbus_map(s->ch[1]);
    s->stick[2] = sbus_map(s->ch[2]);
    s->stick[3] = sbus_map(s->ch[3]);
    s->frames++;
    last_frame_ms = millis();
    s->last_ms = last_frame_ms;
    got = true;
  }

  s->valid = last_frame_ms != 0 && (millis() - last_frame_ms) < SBUS_TIMEOUT_MS;
  if (!s->valid) {
    s->failsafe = false;
    s->frame_lost = false;
  }
  return got;
}

}  // extern "C"
