/* Spektrum DSM2/DSMX satellite (remote receiver) input on the CYD.
 *
 * A satellite is a 3-wire device: orange = 3.3 V (20 mA max), black = GND,
 * grey = data.  The data line is a 16-byte packet at 115200 8N1 every 11 or
 * 22 ms.  It shares GPIO 27 with the PPM input; only one of the two sources is
 * connected at a time (the active one is chosen with the serial 'M' command).
 *
 * The satellite is put into bind mode by a series of falling pulses on the data
 * line within 200 ms of power-up.  dsm_bind() generates a repeating pulse train;
 * power-cycle the satellite during the train (the CYD cannot switch its 3.3 V
 * without extra hardware).
 */
#ifndef DSM_H
#define DSM_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DSM_PIN 27
#define DSM_SENSE_PIN 35          /* switched satellite 3.3 V, 10k pull-down */
#define DSM_MAX_CHANNELS 16
#define DSM_BAUD 115200

typedef struct {
  bool valid;                  /* a packet arrived within the timeout */
  bool hi_res;                 /* true = 2048, false = 1024 */
  uint8_t system;              /* 0x01/0x12/0xA2/0xB2 for an internal remote, 0 for external */
  uint16_t ch[DSM_MAX_CHANNELS]; /* S.Bus units; 0..3 are AETR (AIL,ELE,THR,RUD) */
  uint32_t frames;
  uint32_t errors;
  uint32_t resync;             /* bytes shifted to find the packet boundary */
  uint32_t polls;              /* dsm_poll() calls */
  uint32_t bytes;              /* bytes consumed by the parser */
  int buflen;                  /* bytes left in the parser buffer */
  uint16_t fades;
  uint32_t last_ms;
} dsm_state;

/* Start UART1 at 115200 8N1 on DSM_PIN, receive-only. */
void dsm_begin(void);
/* Blocking bind train: send `pulses` falling pulses (3 = DSM2 22 ms internal,
 * 5 = DSM2 11 ms, 9 = DSMX 11 ms) for `seconds`, then switch to receive. */
void dsm_bind(int pulses, int seconds);
/* Drain the UART, parse complete packets, update the state. */
bool dsm_poll(dsm_state *s);
/* Copy the channels in S.Bus units; returns 16 when valid, 0 otherwise. */
int dsm_frame(dsm_state *s, uint16_t *out, int max);
/* Dump raw UART bytes as hex for diagnosing an unrecognised stream. */
void dsm_dump_raw(int ms);

#ifdef __cplusplus
}
#endif

#endif /* DSM_H */
