#include "ppm.h"

#include <Arduino.h>

extern "C" {

static int ppm_pin = 27;
static volatile uint16_t pulses[PPM_MAX_CHANNELS];   /* raw pulse widths of the frame in progress */
static volatile int npulses = 0;
static volatile uint16_t frame[PPM_MAX_CHANNELS];    /* last complete frame, S.Bus units */
static volatile int nframe = 0;
static volatile uint32_t rise_us = 0;
static volatile uint32_t last_fall_us = 0;
static volatile uint32_t frame_ms = 0;

static inline uint16_t to_sbus(uint32_t us) {
  int v = 172 + (int)((us - 1000) * 1639 / 1000);
  if (v < 172) v = 172;
  if (v > 1811) v = 1811;
  return (uint16_t)v;
}

static void IRAM_ATTR ppm_isr() {
  const uint32_t now = micros();
  if (digitalRead(ppm_pin)) {           /* rising edge: the pulse starts */
    rise_us = now;
    return;
  }
  {                                     /* falling edge: the pulse ends */
    const uint32_t width = now - rise_us;
    if (width < 300 || width > 3000) return;   /* a glitch, not a channel */
    if (last_fall_us && now - last_fall_us > 4000) {   /* the frame gap: publish what we have */
      if (npulses >= 4) {
        for (int i = 0; i < npulses; i++) frame[i] = to_sbus(pulses[i]);
        nframe = npulses;
        frame_ms = millis();
      }
      npulses = 0;
    }
    last_fall_us = now;
    if (npulses < PPM_MAX_CHANNELS) pulses[npulses++] = (uint16_t)width;
    if (npulses == PPM_MAX_CHANNELS) {
      for (int i = 0; i < npulses; i++) frame[i] = to_sbus(pulses[i]);
      nframe = npulses;
      frame_ms = millis();
      npulses = 0;
    }
  }
}

void ppm_begin(int pin) {
  ppm_pin = pin;
  pinMode(pin, INPUT_PULLDOWN);
  attachInterrupt(digitalPinToInterrupt(pin), ppm_isr, CHANGE);
}

bool ppm_active(void) {
  const uint32_t ms = frame_ms;
  return ms != 0 && (millis() - ms) < 120;
}

int ppm_frame(uint16_t *out, int max) {
  if (!ppm_active()) return 0;
  int n = nframe;
  if (n > max) n = max;
  for (int i = 0; i < n; i++) out[i] = frame[i];
  return n;
}

}  // extern "C"
