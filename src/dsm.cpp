#include "dsm.h"

#include <Arduino.h>

extern "C" {

static uint8_t packet[16];
static int fill = 0;
static uint16_t rawCh[DSM_MAX_CHANNELS];   /* channel-id order, kept across packets */

/* The satellite's 16-byte packet: one fades byte, one system byte, then seven
 * big-endian servo words.  A word carries the channel id and a 10/11-bit
 * position (see Spektrum "Remote Receiver Interfacing"). */
static inline uint16_t to_sbus(uint16_t pos, bool hi) {
  uint32_t v = hi ? (172u + ((uint32_t)pos * 1639u + 1023u) / 2047u)
                  : (172u + ((uint32_t)pos * 1639u + 511u) / 1023u);
  if (v > 1811) v = 1811;
  return (uint16_t)v;
}

void dsm_begin(void) {
  Serial1.end();
  Serial1.setRxBufferSize(512);
  Serial1.begin(DSM_BAUD, SERIAL_8N1, DSM_PIN, -1);
  fill = 0;
  for (int i = 0; i < DSM_MAX_CHANNELS; i++) rawCh[i] = 992;
  Serial.printf("[dsm] UART1 %u 8N1 on GPIO %d\n", (unsigned)DSM_BAUD, DSM_PIN);
}

void dsm_bind(int pulses, int seconds) {
  if (pulses < 1) pulses = 1;
  if (pulses > 10) pulses = 10;
  if (seconds < 1) seconds = 1;

  Serial1.end();
  pinMode(DSM_PIN, OUTPUT);
  digitalWrite(DSM_PIN, HIGH);
  Serial.printf("[dsm] bind: %d pulses, %d s window\n", pulses, seconds);
  Serial.println("[dsm] power-cycle the satellite NOW (unplug/replug its 3.3 V wire)");

  const uint32_t t0 = millis();
  while (millis() - t0 < (uint32_t)seconds * 1000) {
    for (int i = 0; i < pulses; i++) {
      digitalWrite(DSM_PIN, LOW);
      delayMicroseconds(120);
      digitalWrite(DSM_PIN, HIGH);
      delayMicroseconds(120);
    }
    delay(10);   /* the satellite only looks at the first 200 ms after power-up */
  }

  digitalWrite(DSM_PIN, HIGH);
  pinMode(DSM_PIN, INPUT);
  dsm_begin();
  Serial.println("[dsm] listening; now power the transmitter in bind mode");
}

bool dsm_poll(dsm_state *s) {
  bool got = false;

  while (Serial1.available() > 0) {
    packet[fill++] = (uint8_t)Serial1.read();
    if (fill < 16) continue;
    fill = 0;

    const uint8_t sys = packet[1];
    const bool hi = (sys != 0x01);
    if (sys != 0x01 && sys != 0x12 && sys != 0xA2 && sys != 0xB2) {
      s->errors++;
      continue;   /* misaligned or a non-DSM packet */
    }

    for (int i = 0; i < 7; i++) {
      const uint16_t word = ((uint16_t)packet[2 + i * 2] << 8) | packet[3 + i * 2];
      const uint8_t id = hi ? (uint8_t)((word >> 11) & 0x0F) : (uint8_t)((word >> 10) & 0x3F);
      const uint16_t pos = word & (hi ? 0x07FFu : 0x03FFu);
      if (id < DSM_MAX_CHANNELS) rawCh[id] = to_sbus(pos, hi);
    }

    /* The transmitter's channel ids are 0=thr, 1=ail, 2=ele, 3=rud.  Publish
     * AETR in 0..3 so the existing axis mapping and the game's defaults work. */
    s->ch[0] = rawCh[1];
    s->ch[1] = rawCh[2];
    s->ch[2] = rawCh[0];
    s->ch[3] = rawCh[3];
    for (int i = 4; i < DSM_MAX_CHANNELS; i++) s->ch[i] = rawCh[i];

    s->system = sys;
    s->fades = packet[0];
    s->frames++;
    s->last_ms = millis();
    s->valid = true;
    got = true;
  }

  if (s->valid && (millis() - s->last_ms) >= 100) s->valid = false;
  return got;
}

int dsm_frame(dsm_state *s, uint16_t *out, int max) {
  if (!s || !s->valid) return 0;
  int n = DSM_MAX_CHANNELS;
  if (n > max) n = max;
  for (int i = 0; i < n; i++) out[i] = s->ch[i];
  return n;
}

}  // extern "C"
