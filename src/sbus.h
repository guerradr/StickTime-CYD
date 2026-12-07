/* FrSky S.Bus input on the CYD (runbook M3): UART2, GPIO 22, 100000 baud, 8E2, inverted.
 *
 * Frame: 25 bytes, 0x0F then 22 data bytes (16 channels x 11 bits, LSB first), flags, 0x00.
 * Channels run 172..1811 with 992 as centre; flag bit 3 = failsafe, bit 2 = frame lost.
 * The four sticks come out in the game's -1024..1024 units, AETR order. */
#ifndef SBUS_H
#define SBUS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct sbus_state {
  bool valid;              /* a frame arrived within the timeout */
  bool failsafe;           /* the receiver's failsafe flag in the last frame */
  bool frame_lost;         /* the receiver's frame-lost flag */
  uint16_t ch[16];         /* raw channels, 172..1811 */
  int stick[4];            /* ail, ele, thr, rud in -1024..1024 */
  uint32_t frames, errors;
  uint32_t last_ms;
};

void sbus_begin();
/* Read what the UART has; updates the state. Returns true when a new frame was parsed. */
bool sbus_poll(sbus_state *s);
/* raw channel 172..1811 -> the game's -1024..1024 (centre 992) */
int sbus_map(uint16_t ch);

#ifdef __cplusplus
}
#endif

#endif
