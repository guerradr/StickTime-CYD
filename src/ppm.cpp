#include "ppm.h"

#include <Arduino.h>

extern "C" {

/* A PPM frame is a sequence of pulses (0.6..2.2 ms) separated by short gaps (~0.3 ms) and
 * a long sync gap (>2.3 ms). Measuring every level, not just the high one, makes the decoder
 * work with positive-shift (idle low) and negative-shift (idle high) trainer outputs. */
#define PPM_PULSE_MIN_US 600
#define PPM_PULSE_MAX_US 2200
#define PPM_GAP_MIN_US 2300

static volatile uint16_t pulses[PPM_MAX_CHANNELS];   /* raw pulse widths of the frame in progress */
static volatile int npulses = 0;
static volatile uint16_t frame[PPM_MAX_CHANNELS];    /* last complete frame, S.Bus units */
static volatile uint16_t raw[PPM_MAX_CHANNELS];      /* last complete frame, microseconds */
static volatile int nframe = 0;
static volatile uint32_t seq = 0;                    /* seqlock: odd while the frame is copied */
static volatile uint32_t last_edge_us = 0;
static volatile uint32_t frame_ms = 0;
static volatile uint32_t edges = 0;
static volatile uint32_t frames = 0;
static volatile uint32_t last_width = 0;
static volatile uint32_t last_gap = 0;
static volatile uint16_t obs_min = 0xFFFF;
static volatile uint16_t obs_max = 0;
static volatile uint16_t center_us = 1500;   /* standard PPM centre; adapted to the stream */
static volatile bool center_locked = false;  /* freeze the first confident calibration */

static uint16_t IRAM_ATTR to_sbus(uint32_t us) {
  /* map centre-500 us -> 172, centre -> 992, centre+500 us -> 1811.  The centre is inferred
   * from the observed endpoints, so 700..1700 and 1000..2000 trainer outputs both work. */
  const int32_t lo = (int32_t)center_us - 500;
  int v = 172 + (int)(((int32_t)us - lo) * 1639 / 1000);
  if (v < 172) v = 172;
  if (v > 1811) v = 1811;
  return (uint16_t)v;
}

static void IRAM_ATTR ppm_isr() {
  const uint32_t now = micros();
  if (last_edge_us == 0) {
    last_edge_us = now;
    edges++;
    return;
  }

  const uint32_t width = now - last_edge_us;
  last_edge_us = now;
  last_width = width;
  edges++;

  if (width > PPM_GAP_MIN_US) {
    /* The sync gap just ended: publish the frame that came before it. */
    last_gap = width;
    if (npulses >= 4) {
      const uint16_t lo = obs_min;
      const uint16_t hi = obs_max;
      const uint32_t mid = ((uint32_t)lo + hi) / 2;
      const uint32_t span = (uint32_t)hi - lo;
      /* Infer the stick centre from the endpoints once, then freeze it: a stick that later
       * reaches a new endpoint must not shift the centre under the pilot's thumbs. */
      if (!center_locked && lo != 0xFFFF && span >= 850 && span <= 1200 &&
          mid >= 800 && mid <= 1800) {
        center_us = (uint16_t)mid;
        center_locked = true;
      }
      seq++;
      for (int i = 0; i < npulses; i++) {
        raw[i] = pulses[i];
        frame[i] = to_sbus(pulses[i]);
      }
      nframe = npulses;
      frame_ms = millis();
      seq++;
      frames++;
    }
    npulses = 0;
    return;
  }

  if (width >= PPM_PULSE_MIN_US && width <= PPM_PULSE_MAX_US) {
    if (width < obs_min) obs_min = (uint16_t)width;
    if (width > obs_max) obs_max = (uint16_t)width;
    if (npulses < PPM_MAX_CHANNELS) pulses[npulses++] = (uint16_t)width;
  }
  /* anything shorter is the ~0.3 ms gap between two channel pulses; ignore it */
}

void ppm_begin(int pin) {
  /* A pull-up also reads open-collector trainer outputs (JR/DSC); a push-pull source
   * such as the FrSky X-Lite drives the line either way. */
  pinMode(pin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(pin), ppm_isr, CHANGE);
  Serial.printf("[ppm] GPIO %d, pulses 0.6-2.2 ms, sync >2.3 ms, both polarities\n", pin);
}

bool ppm_active(void) {
  const uint32_t ms = frame_ms;
  return ms != 0 && (millis() - ms) < 120;
}

int ppm_frame(uint16_t *out, int max) {
  if (!ppm_active()) return 0;
  uint32_t s1, s2;
  int n;
  for (;;) {
    s1 = seq;
    if (s1 & 1u) continue;
    n = nframe;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = frame[i];
    s2 = seq;
    if (s1 == s2 && !(s2 & 1u)) break;
  }
  return n;
}

int ppm_raw_frame(uint16_t *out, int max) {
  uint32_t s1, s2;
  int n;
  for (;;) {
    s1 = seq;
    if (s1 & 1u) continue;
    n = nframe;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = raw[i];
    s2 = seq;
    if (s1 == s2 && !(s2 & 1u)) break;
  }
  return n;
}

void ppm_reset_calibration(void) {
  noInterrupts();
  obs_min = 0xFFFF;
  obs_max = 0;
  center_us = 1500;
  center_locked = false;
  interrupts();
}

void ppm_stats(ppm_stats_t *out) {
  if (!out) return;
  out->edges = edges;
  out->frames = frames;
  out->last_width = last_width;
  out->last_gap = last_gap;
  out->min_us = (obs_min == 0xFFFF) ? 0 : obs_min;
  out->max_us = obs_max;
  out->center_us = center_us;
  out->center_locked = center_locked ? 1 : 0;
  const uint32_t ms = frame_ms;
  out->age_ms = ms ? (millis() - ms) : 0;
  out->npulses = npulses;
  out->nframe = nframe;
}

}  // extern "C"
