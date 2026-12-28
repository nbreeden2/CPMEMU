#ifndef CPMEMU_PROCTEC_VDM_H
#define CPMEMU_PROCTEC_VDM_H

#include <stdint.h>

/* Processor Technology VDM-1 video board (VDM1_CARD.md). 64 x 16 text,
 * no firmware:
 *
 *   VDM_BASE + 000-3FF  screen RAM, 16 lines of 64 (A9-A6 line, A5-A0
 *                       column); bit 7 of a byte = cursor (inverse)
 *   VDM_PORT ... +3     one port, partly decoded (IC29 looks at A2-A7,
 *                       so C8-CB all answer). OUT: bits 7-4 the first
 *                       displayed screen row (black above it), bits 3-0
 *                       the memory line shown first. IN: bit 0 STATUS
 *                       (1 for 0.375 s after each OUT), bit 1 SCAN
 *                       ADVANCE (beam past the right margin), others 1.
 *
 * Call proctec_vdm_init from io_init when VDM = on. */
void proctec_vdm_init(void);

/* Live state for MON>, the control port and (phase 2) vdm-display. */
int      proctec_vdm_installed(void);
uint16_t proctec_vdm_base(void);
uint8_t  proctec_vdm_port(void);       /* first of the four ports */
uint8_t  proctec_vdm_port_byte(void);  /* last value written */
/* The switches as the MODE message carries them: bits 0-1 video
 * (0 normal, 1 reverse, 2 off), 2-3 cursor (0 steady, 1 blink, 2 off),
 * 4-5 control (0 show, 1 show-crvt, 2 blank-crvt, 3 cursor-only),
 * 6-7 character ROM (0 6574, 1 6575, 2 6576). */
uint8_t  proctec_vdm_switches(void);

#endif
