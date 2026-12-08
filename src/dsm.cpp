#include "dsm.h"

#include <Arduino.h>

extern "C" {

static uint8_t buf[32];
static int len = 0;
static uint16_t rawCh[DSM_MAX_CHANNELS];   /* channel-id order, kept across packets */

/* Spektrum servo positions at +/-100% travel are about 170..854 in 1024 mode
 * and 341..1707 in 2048 mode (the full 0..max range is +/-150%).  Map the
 * +/-100% range to the game's full S.Bus range so the sticks reach the corners. */
static inline uint16_t to_sbus(uint16_t pos, bool hi) {
  int32_t v = hi ? (172 + ((int32_t)pos - 341) * 1639 / 1366)
                 : (172 + ((int32_t)pos - 170) * 1639 / 684);
  if (v < 172) v = 172;
  if (v > 1811) v = 1811;
  return (uint16_t)v;
}

/* A 16-byte packet carries seven channel words after its two header bytes.  The
 * channel id is 4 bits in 2048 mode and 6 bits in 1024 mode.  A valid packet has
 * at least four distinct ids; this also lets the parser resynchronise after a
 * dropped byte, and tells 1024 packets from 2048 packets. */
static bool ids_ok(const uint8_t *p, bool hi) {
  bool seen[16] = {false};
  int valid = 0;
  for (int i = 0; i < 7; i++) {
    const uint16_t w = ((uint16_t)p[2 + i * 2] << 8) | p[3 + i * 2];
    const uint8_t id = hi ? (uint8_t)((w >> 11) & 0x0F) : (uint8_t)((w >> 10) & 0x3F);
    if (id >= DSM_MAX_CHANNELS) continue;
    if (seen[id]) return false;
    seen[id] = true;
    valid++;
  }
  return valid >= 4;
}

static void parse(dsm_state *s, const uint8_t *p, bool hi) {
  for (int i = 0; i < 7; i++) {
    const uint16_t w = ((uint16_t)p[2 + i * 2] << 8) | p[3 + i * 2];
    const uint8_t id = hi ? (uint8_t)((w >> 11) & 0x0F) : (uint8_t)((w >> 10) & 0x3F);
    const uint16_t pos = w & (hi ? 0x07FFu : 0x03FFu);
    if (id < DSM_MAX_CHANNELS) rawCh[id] = to_sbus(pos, hi);
  }

  /* The transmitter's channel ids are 0=thr, 1=ail, 2=ele, 3=rud.  Publish
   * AETR in 0..3 so the existing axis mapping and the game's defaults work. */
  s->ch[0] = rawCh[1];
  s->ch[1] = rawCh[2];
  s->ch[2] = rawCh[0];
  s->ch[3] = rawCh[3];
  for (int i = 4; i < DSM_MAX_CHANNELS; i++) s->ch[i] = rawCh[i];

  /* The system byte is only present on internal remotes.  An external remote
   * (a satellite bound through a receiver) has two fades bytes instead, so
   * report the system only when the byte agrees with the detected resolution. */
  const uint8_t sys = p[1];
  if ((hi && (sys == 0x12 || sys == 0xA2 || sys == 0xB2)) || (!hi && sys == 0x01))
    s->system = sys;
  else
    s->system = 0;

  s->hi_res = hi;
  s->fades = hi ? (uint16_t)((p[0] << 8) | p[1]) : p[0];
  s->frames++;
  s->last_ms = millis();
  s->valid = true;
}

void dsm_begin(void) {
  Serial1.end();
  Serial1.setRxBufferSize(512);
  Serial1.begin(DSM_BAUD, SERIAL_8N1, DSM_PIN, -1);
  len = 0;
  for (int i = 0; i < DSM_MAX_CHANNELS; i++) rawCh[i] = 992;
  Serial.printf("[dsm] UART1 %u 8N1 on GPIO %d\n", (unsigned)DSM_BAUD, DSM_PIN);
}

void dsm_bind(int pulses, int seconds) {
  if (pulses < 1) pulses = 1;
  if (pulses > 10) pulses = 10;
  if (seconds < 1) seconds = 1;

  Serial1.end();
  pinMode(DSM_PIN, INPUT_PULLDOWN);
  Serial.printf("[dsm] bind: %d pulses\n", pulses);
  Serial.println("[dsm] unplug the satellite, then plug it back in");

  /* The satellite's UART data line idles high once its MCU is powered.  Watch it
   * go low (unplugged) and high (powered again), then send exactly one group in
   * the satellite's brief bind window.  No extra switch or sense pin is needed. */
  bool sawLow = digitalRead(DSM_PIN) == LOW;
  bool triggered = false;
  const uint32_t t0 = millis();
  while (millis() - t0 < (uint32_t)seconds * 1000) {
    const int v = digitalRead(DSM_PIN);
    if (v == LOW) {
      sawLow = true;
    } else if (sawLow) {
      pinMode(DSM_PIN, OUTPUT);
      digitalWrite(DSM_PIN, HIGH);
      delay(50);
      for (int i = 0; i < pulses; i++) {
        digitalWrite(DSM_PIN, LOW);
        delayMicroseconds(120);
        digitalWrite(DSM_PIN, HIGH);
        delayMicroseconds(120);
      }
      triggered = true;
      break;
    }
    delay(1);
  }

  if (!triggered) {
    Serial.println("[dsm] no data-line power-up seen; falling back to the repeating train");
    pinMode(DSM_PIN, OUTPUT);
    digitalWrite(DSM_PIN, HIGH);
    const uint32_t t1 = millis();
    while (millis() - t1 < (uint32_t)seconds * 1000) {
      for (int i = 0; i < pulses; i++) {
        digitalWrite(DSM_PIN, LOW);
        delayMicroseconds(120);
        digitalWrite(DSM_PIN, HIGH);
        delayMicroseconds(120);
      }
      delay(100);
    }
  } else {
    Serial.printf("[dsm] power-up detected; %d pulses sent once\n", pulses);
  }

  digitalWrite(DSM_PIN, HIGH);
  pinMode(DSM_PIN, INPUT);
  dsm_begin();
  Serial.println("[dsm] listening; now put the transmitter in bind mode");
}

bool dsm_poll(dsm_state *s) {
  bool got = false;
  s->polls++;

  for (;;) {
    while (len < (int)sizeof(buf) && Serial1.available() > 0) {
      buf[len++] = (uint8_t)Serial1.read();
      s->bytes++;
    }
    if (len < 16) break;

    /* Prefer a packet with a valid system byte at index 1.  This aligns the
     * 2048/11ms packets, which carry only four or five live channels each and
     * otherwise let a shifted window look valid. */
    int off = -1;
    bool hi = false;
    for (int k = 0; k + 16 <= len && k < 16; k++) {
      const uint8_t sys = buf[k + 1];
      if (sys == 0x12 || sys == 0xA2 || sys == 0xB2) {
        if (ids_ok(buf + k, true)) { off = k; hi = true; break; }
      } else if (sys == 0x01) {
        if (ids_ok(buf + k, false)) { off = k; hi = false; break; }
      }
    }
    if (off < 0) {
      /* No system byte: an external remote.  Use the channel IDs. */
      const bool ok1024 = ids_ok(buf, false);
      const bool ok2048 = ids_ok(buf, true);
      if (ok1024 || ok2048) {
        off = 0;
        if (ok2048 && !ok1024) hi = true;
        else if (ok1024 && !ok2048) hi = false;
        else hi = s->valid ? s->hi_res : false;
      }
    }
    if (off < 0) {
      memmove(buf, buf + 1, (size_t)(len - 1));
      len--;
      s->resync++;
      continue;
    }
    if (off) {
      memmove(buf, buf + off, (size_t)(len - off));
      len -= off;
    }

    parse(s, buf, hi);
    memmove(buf, buf + 16, (size_t)(len - 16));
    len -= 16;
    got = true;
  }

  s->buflen = len;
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

void dsm_dump_raw(int ms) {
  if (ms < 1) ms = 100;
  uint8_t out[512];
  int n = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < (uint32_t)ms && n < (int)sizeof(out)) {
    while (Serial1.available() > 0 && n < (int)sizeof(out)) out[n++] = (uint8_t)Serial1.read();
  }
  Serial.printf("[dsm] raw %d bytes at %u baud:\n", n, (unsigned)DSM_BAUD);
  for (int i = 0; i < n; i++) {
    Serial.printf("%02X ", out[i]);
    if ((i & 15) == 15) Serial.println();
  }
  if (n & 15) Serial.println();
}

}  // extern "C"
