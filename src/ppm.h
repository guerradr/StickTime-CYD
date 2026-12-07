/* PPM (sum pulse) input for a wired transmitter trainer port or a receiver's PPM output.
 *
 * One wire, a frame every ~20-22 ms: each channel is a pulse of 0.6..2.2 ms, with a
 * ~300 us gap between pulses and a long (>2.3 ms) sync gap between frames. The decoder
 * measures both signal levels, so it accepts positive-shift (idle low) and negative-shift
 * (idle high) PPM without a jumper. Values are published in S.Bus units (172..1811, centre
 * 992) so the existing axis mapping and sbus_map() work unchanged.
 *
 * GPIO 27 is free on the dual-USB CYD. The input is 3.3 V logic; use a divider for a 5 V
 * trainer output. Tested on 2026-12-07 with a 12-channel trainer port (700-1700 us pulses);
 * the centre is inferred from the observed endpoints, so 1000-2000 us sources also work.
 */
#ifndef PPM_H
#define PPM_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PPM_MAX_CHANNELS 16
#define PPM_PIN 27

/* Diagnostics for the serial monitor. */
typedef struct {
  uint32_t edges;       /* every edge seen since boot */
  uint32_t frames;      /* complete frames published */
  uint32_t last_width;  /* last level width in us (pulse, gap or sync) */
  uint32_t last_gap;    /* last sync gap in us */
  uint32_t age_ms;      /* age of the last frame, 0 if none */
  uint16_t min_us;      /* shortest channel pulse seen (the low endpoint) */
  uint16_t max_us;      /* longest channel pulse seen (the high endpoint) */
  uint16_t center_us;   /* inferred stick centre (default 1500) */
  uint8_t center_locked;/* 1 once the centre was calibrated from a full span */
  int npulses;          /* pulses captured for the frame in progress */
  int nframe;           /* channels in the last published frame */
} ppm_stats_t;

void ppm_begin(int pin);
/* true while frames keep arriving (a timeout of ~120 ms is a lost signal) */
bool ppm_active(void);
/* copy the last complete frame's channels (S.Bus units); returns the channel count, 0 if none */
int ppm_frame(uint16_t *out, int max);
/* copy the last complete frame's raw pulse widths in us; returns the channel count */
int ppm_raw_frame(uint16_t *out, int max);
void ppm_stats(ppm_stats_t *out);
/* forget the inferred centre and observe the stream again (e.g. after changing the radio) */
void ppm_reset_calibration(void);

#ifdef __cplusplus
}
#endif

#endif /* PPM_H */
