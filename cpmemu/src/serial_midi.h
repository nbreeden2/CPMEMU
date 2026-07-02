#ifndef CPMEMU_SERIAL_MIDI_H
#define CPMEMU_SERIAL_MIDI_H

#include <stdint.h>
#include "serial.h"

/* MIDI-output serial backend.
 *
 * Treats the serial channel as a period MIDI port: the CP/M program
 * writes a raw MIDI byte stream (running status + SysEx) and we forward
 * it to a host MIDI output device via the Windows multimedia API
 * (winmm midiOut*). The far end is whatever the host routes MIDI to —
 * the built-in Microsoft GS Wavetable Synth by default, a chosen
 * software synth, or real hardware over a USB-MIDI interface.
 *
 * Because we only emit MIDI and let the host synthesize, this backend
 * carries no sound samples and no synthesis licensing of its own.
 *
 * opts:
 *   ""        -> the Windows default device (MIDI_MAPPER)
 *   "<index>" -> MIDI-out device index N (see the startup device list)
 *
 * TX-only (rx_ready() always 0); MIDI IN is a future addition. Returns
 * a pointer valid for process lifetime, or NULL if no device could be
 * opened. */
serial_backend_t *serial_midi_new(const char *opts);

#endif
