#ifndef CPMEMU_MIDI_PARSE_H
#define CPMEMU_MIDI_PARSE_H

#include <stdint.h>

/* MIDI byte-stream parser, decoupled from any output transport.
 *
 * Feed one byte at a time with midi_parser_byte(); completed messages
 * are delivered to a sink. This is the reusable core behind the `midi:`
 * serial backend (serial_midi.c wires the sink to winmm) and is what the
 * unit test drives with a capturing sink.
 *
 * Handles running status, the 1- vs 2-data-byte message shapes, System
 * Common, System Real-Time (which may interleave anywhere without
 * disturbing an in-progress message), and System Exclusive. */

#define MIDI_SYSEX_MAX 1024

/* Sink for parsed messages.
 *   short_msg: a packed message in the winmm midiOutShortMsg layout —
 *              status | (data0 << 8) | (data1 << 16); unused data bytes
 *              are zero. Also used for lone status bytes (Tune Request,
 *              System Real-Time).
 *   sysex:     a complete F0..F7 buffer of `len` bytes. */
typedef struct {
    void *ctx;
    void (*short_msg)(void *ctx, uint32_t msg);
    void (*sysex)(void *ctx, const uint8_t *data, int len);
} midi_sink_t;

typedef struct {
    uint8_t status;        /* current (possibly running) status, 0 = none */
    int     data_needed;
    int     data_have;
    uint8_t data0, data1;
    int     in_sysex;
    int     sysex_len;
    uint8_t sysex[MIDI_SYSEX_MAX];
} midi_parser_t;

/* Clear all parser state (mid-message, running status, SysEx). */
void midi_parser_reset(midi_parser_t *p);

/* Feed one byte; may invoke sink->short_msg / sink->sysex zero or more
 * times as messages complete. */
void midi_parser_byte(midi_parser_t *p, uint8_t v, const midi_sink_t *sink);

#endif
