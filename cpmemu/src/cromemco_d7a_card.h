#ifndef CPMEMU_CROMEMCO_D7A_CARD_H
#define CPMEMU_CROMEMCO_D7A_CARD_H

#include <stdint.h>

/* Cromemco D+7A I/O S-100 card.
 *
 * 8 contiguous ports starting at `port_base`:
 *   +0  digital port (8 bits, bidirectional)
 *   +1  analog channel 1 (IN = ADC sample, OUT = DAC value)
 *   +2  analog channel 2
 *   ...
 *   +7  analog channel 7
 *
 * Default base is 0x18 (cromemcosim wiring).
 *
 * Phase C7.1 (this file) is a pure loopback - analog OUT bytes are
 * stored, analog IN reads them back. Digital is the same shape.
 * No external player process, no audio output, no wait states yet.
 * Those land in subsequent C7.* phases per D7A_CARD.md.
 */
void cromemco_d7a_card_init(uint8_t port_base);

#endif
