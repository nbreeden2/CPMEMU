#include "midi_parse.h"

#include <string.h>

/* Data-byte count for a MIDI status byte (0 for messages that carry
 * none, e.g. Tune Request). */
static int data_bytes(uint8_t status) {
    switch (status & 0xF0) {
    case 0x80: case 0x90: case 0xA0: case 0xB0: case 0xE0: return 2;
    case 0xC0: case 0xD0: return 1;
    case 0xF0:
        switch (status) {
        case 0xF2: return 2;              /* Song Position */
        case 0xF1: case 0xF3: return 1;   /* MTC Quarter Frame / Song Select */
        default:   return 0;              /* F4 F5 F6 (F0/F7 handled elsewhere) */
        }
    }
    return 0;
}

void midi_parser_reset(midi_parser_t *p) {
    memset(p, 0, sizeof *p);
}

void midi_parser_byte(midi_parser_t *p, uint8_t v, const midi_sink_t *sink) {
    /* System Real-Time (0xF8..0xFF): one byte, may interleave anywhere,
     * and does NOT disturb running status or an in-progress SysEx. */
    if (v >= 0xF8) {
        sink->short_msg(sink->ctx, (uint32_t)v);
        return;
    }

    /* SysEx body. */
    if (p->in_sysex) {
        if (v < 0x80) {                         /* data byte */
            if (p->sysex_len < MIDI_SYSEX_MAX) p->sysex[p->sysex_len++] = v;
            return;
        }
        if (v == 0xF7) {                        /* EOX: terminate + emit */
            if (p->sysex_len < MIDI_SYSEX_MAX) p->sysex[p->sysex_len++] = 0xF7;
            sink->sysex(sink->ctx, p->sysex, p->sysex_len);
            p->in_sysex = 0;
            p->sysex_len = 0;
            return;
        }
        /* Any other status byte aborts the (malformed) SysEx; fall
         * through and re-handle v as a fresh status byte. */
        p->in_sysex = 0;
        p->sysex_len = 0;
    }

    if (v & 0x80) {                             /* status byte 0x80..0xF7 */
        if (v == 0xF0) {                        /* SysEx start */
            p->in_sysex = 1;
            p->sysex_len = 0;
            p->sysex[p->sysex_len++] = 0xF0;
            p->status = 0;                      /* cancels running status */
            return;
        }
        if (v == 0xF7) {                        /* stray EOX — ignore */
            p->status = 0;
            return;
        }
        p->status      = v;
        p->data_have   = 0;
        p->data_needed = data_bytes(v);
        if (p->data_needed == 0) {              /* e.g. F6 Tune Request */
            sink->short_msg(sink->ctx, (uint32_t)v);
            p->status = 0;                      /* system common: no running status */
        }
        return;
    }

    /* Data byte 0x00..0x7F. */
    if (p->status == 0) return;                 /* no active status (stream start / post-common) */
    if (p->data_have == 0) p->data0 = v; else p->data1 = v;
    p->data_have++;
    if (p->data_have >= p->data_needed) {
        uint32_t msg = (uint32_t)p->status | ((uint32_t)p->data0 << 8);
        if (p->data_needed >= 2) msg |= ((uint32_t)p->data1 << 16);
        sink->short_msg(sink->ctx, msg);
        p->data_have = 0;
        /* Channel-voice status stays set so running status works; a
         * system-common status (0xF0 group) does not run. */
        if ((p->status & 0xF0) == 0xF0) p->status = 0;
    }
}
