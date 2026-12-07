/* PPM (sum pulse) input for a wired transmitter trainer port or a receiver's PPM output.
 *
 * UNTESTED on hardware as of 2026-12-07: the decoder is written and compiled, but no PPM
 * source has been connected yet. The S.Bus path is the tested one.
 *
 * One wire, a frame every ~20-22 ms: each channel is a high pulse of 1000..2000 us, with a
 * ~300 us gap between pulses and a long gap (>4 ms) between frames. The pins are read with
 * a CHANGE interrupt on GPIO 27. Values are published in S.Bus units (172..1811, centre 992)
 * so the existing axis mapping and sbus_map() work unchanged.
 */
#ifndef PPM_H
#define PPM_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PPM_MAX_CHANNELS 16

void ppm_begin(int pin);
/* true while frames keep arriving (a timeout of ~120 ms is a lost signal) */
bool ppm_active(void);
/* copy the last complete frame's channels (S.Bus units); returns the channel count, 0 if none */
int ppm_frame(uint16_t *out, int max);

#endif

#ifdef __cplusplus
}
#endif
