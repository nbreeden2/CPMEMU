#ifndef CPMEMU_SOUND_MIDI_H
#define CPMEMU_SOUND_MIDI_H

#include <stdint.h>
#include "serial.h"

/* On-board MIDI UART of the sound card - a single Motorola 6850 ACIA
 * (the classic MIDI UART) bound to a serial backend, typically the
 * "midi:" backend. Occupies two consecutive ports from port_base:
 *   base   (RS=0): read = status, write = control
 *   base+1 (RS=1): read = data (RX; not wired yet), write = data (TX)
 * TX drives the backend. baud > 0 applies a TDRE transmit throttle
 * (MIDI is 31250); 0 = unthrottled. Registers its own s100 card, so
 * it is optionally installed ("stuffed") independently of the sound
 * card's audio path. */
void sound_midi_init(uint8_t port_base, serial_backend_t *backend, int baud);

#endif
