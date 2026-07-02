#include "serial_midi.h"

#include <windows.h>
#include <mmsystem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* MIDI-output serial backend — see serial_midi.h.
 *
 * The CP/M program pokes a raw MIDI byte stream at the serial data
 * register; tx() parses that stream into messages and hands them to
 * winmm:
 *   - Channel-voice / system-common messages -> midiOutShortMsg
 *   - System Real-Time bytes (0xF8..0xFF)     -> midiOutShortMsg (passthrough)
 *   - System Exclusive (0xF0..0xF7)           -> midiOutLongMsg
 * Running status is honoured (a data byte with no preceding status
 * reuses the last channel-voice status), matching real MIDI hardware. */

#define SYSEX_MAX 1024

typedef struct {
    serial_backend_t base;
    char             name_buf[64];      /* "midi:<device name>" */
    HMIDIOUT         hmo;

    /* Short-message assembly. `status` is the current (possibly running)
     * status byte; 0 = none active. */
    uint8_t  status;
    int      data_needed;
    int      data_have;
    uint8_t  data0, data1;

    /* SysEx assembly. */
    int      in_sysex;
    int      sysex_len;
    uint8_t  sysex[SYSEX_MAX];
} midi_backend_t;

/* Data-byte count for a MIDI status byte (0 for messages that carry
 * none, e.g. Tune Request). */
static int midi_data_bytes(uint8_t status) {
    switch (status & 0xF0) {
    case 0x80: case 0x90: case 0xA0: case 0xB0: case 0xE0: return 2;
    case 0xC0: case 0xD0: return 1;
    case 0xF0:
        switch (status) {
        case 0xF2: return 2;   /* Song Position */
        case 0xF1: case 0xF3: return 1;   /* MTC Quarter Frame / Song Select */
        default:   return 0;   /* F4 F5 F6 (and F0/F7 handled elsewhere) */
        }
    }
    return 0;
}

static void midi_send_sysex(midi_backend_t *m) {
    if (!m->hmo || m->sysex_len <= 0) return;
    MIDIHDR hdr;
    memset(&hdr, 0, sizeof hdr);
    hdr.lpData         = (LPSTR)m->sysex;
    hdr.dwBufferLength = (DWORD)m->sysex_len;
    hdr.dwBytesRecorded = (DWORD)m->sysex_len;
    if (midiOutPrepareHeader(m->hmo, &hdr, sizeof hdr) != MMSYSERR_NOERROR)
        return;
    if (midiOutLongMsg(m->hmo, &hdr, sizeof hdr) == MMSYSERR_NOERROR) {
        /* Output long messages complete synchronously on software
         * synths; spin briefly for MHDR_DONE before unpreparing so we
         * never free a buffer the driver still owns. */
        int guard = 0;
        while (!(hdr.dwFlags & MHDR_DONE) && guard++ < 100000)
            Sleep(0);
    }
    midiOutUnprepareHeader(m->hmo, &hdr, sizeof hdr);
}

static int midi_rx_ready(serial_backend_t *b) { (void)b; return 0; }

static uint8_t midi_rx(serial_backend_t *b) { (void)b; return 0; }  /* TX-only */

static void midi_tx(serial_backend_t *b, uint8_t v) {
    midi_backend_t *m = (midi_backend_t *)b;
    if (!m->hmo) return;

    /* System Real-Time (0xF8..0xFF): one byte, may interleave anywhere,
     * and does NOT disturb running status or an in-progress SysEx. */
    if (v >= 0xF8) {
        midiOutShortMsg(m->hmo, (DWORD)v);
        return;
    }

    /* SysEx body. */
    if (m->in_sysex) {
        if (v < 0x80) {                         /* data byte */
            if (m->sysex_len < SYSEX_MAX) m->sysex[m->sysex_len++] = v;
            return;
        }
        if (v == 0xF7) {                        /* EOX: terminate + send */
            if (m->sysex_len < SYSEX_MAX) m->sysex[m->sysex_len++] = 0xF7;
            midi_send_sysex(m);
            m->in_sysex = 0;
            m->sysex_len = 0;
            return;
        }
        /* Any other status byte aborts the (malformed) SysEx; fall
         * through and re-handle v as a fresh status byte. */
        m->in_sysex = 0;
        m->sysex_len = 0;
    }

    if (v & 0x80) {                             /* status byte 0x80..0xF7 */
        if (v == 0xF0) {                        /* SysEx start */
            m->in_sysex = 1;
            m->sysex_len = 0;
            m->sysex[m->sysex_len++] = 0xF0;
            m->status = 0;                      /* cancels running status */
            return;
        }
        if (v == 0xF7) {                        /* stray EOX — ignore */
            m->status = 0;
            return;
        }
        m->status      = v;
        m->data_have   = 0;
        m->data_needed = midi_data_bytes(v);
        if (m->data_needed == 0) {              /* e.g. F6 Tune Request */
            midiOutShortMsg(m->hmo, (DWORD)v);
            m->status = 0;                      /* system common: no running status */
        }
        return;
    }

    /* Data byte 0x00..0x7F. */
    if (m->status == 0) return;                 /* no active status (stream start / post-common) */
    if (m->data_have == 0) m->data0 = v; else m->data1 = v;
    m->data_have++;
    if (m->data_have >= m->data_needed) {
        DWORD msg = (DWORD)m->status | ((DWORD)m->data0 << 8);
        if (m->data_needed >= 2) msg |= ((DWORD)m->data1 << 16);
        midiOutShortMsg(m->hmo, msg);
        m->data_have = 0;
        /* Channel-voice status stays set so running status works; a
         * system-common status (0xF0 group) does not run. */
        if ((m->status & 0xF0) == 0xF0) m->status = 0;
    }
}

static void midi_reset(serial_backend_t *b) {
    midi_backend_t *m = (midi_backend_t *)b;
    m->status = 0;
    m->data_have = 0;
    m->data_needed = 0;
    m->in_sysex = 0;
    m->sysex_len = 0;
    /* Silence every note on every channel so a system RESET never
     * leaves a note hanging on the synth. */
    if (m->hmo) midiOutReset(m->hmo);
}

static void midi_shutdown(serial_backend_t *b) {
    midi_backend_t *m = (midi_backend_t *)b;
    if (m->hmo) {
        midiOutReset(m->hmo);
        midiOutClose(m->hmo);
        m->hmo = NULL;
    }
}

serial_backend_t *serial_midi_new(const char *opts) {
    /* List the available MIDI output devices so the user can pick an
     * index for `midi:<index>` (the default routes to MIDI_MAPPER). */
    UINT ndev = midiOutGetNumDevs();
    fprintf(stderr, "serial_midi: %u MIDI output device(s) available:\n", ndev);
    fprintf(stderr, "  [default] MIDI_MAPPER (Windows default synth)\n");
    for (UINT i = 0; i < ndev; i++) {
        MIDIOUTCAPSA caps;
        memset(&caps, 0, sizeof caps);
        if (midiOutGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR)
            fprintf(stderr, "  [%u] %s\n", i, caps.szPname);
    }

    UINT dev = (UINT)MIDI_MAPPER;
    if (opts && *opts) {
        char *end;
        long idx = strtol(opts, &end, 10);
        if (end != opts && *end == 0 && idx >= 0) {
            dev = (UINT)idx;
        } else {
            fprintf(stderr, "serial_midi: bad device '%s' "
                            "(use 'midi:' or 'midi:<index>')\n", opts);
            return NULL;
        }
    }

    midi_backend_t *m = (midi_backend_t *)calloc(1, sizeof *m);
    if (!m) return NULL;

    MMRESULT r = midiOutOpen(&m->hmo, dev, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) {
        fprintf(stderr, "serial_midi: midiOutOpen failed (device %s, err %u)\n",
                (dev == (UINT)MIDI_MAPPER) ? "MIDI_MAPPER" : opts, r);
        free(m);
        return NULL;
    }

    MIDIOUTCAPSA caps;
    memset(&caps, 0, sizeof caps);
    const char *devname = "MIDI_MAPPER";
    if (midiOutGetDevCapsA((UINT_PTR)dev, &caps, sizeof caps) == MMSYSERR_NOERROR
        && caps.szPname[0])
        devname = caps.szPname;
    snprintf(m->name_buf, sizeof m->name_buf, "midi:%s", devname);

    m->base.name     = m->name_buf;
    m->base.rx_ready = midi_rx_ready;
    m->base.rx       = midi_rx;
    m->base.tx       = midi_tx;
    m->base.reset    = midi_reset;
    m->base.shutdown = midi_shutdown;
    /* tick / get_carrier: NULL — nothing to pace, no carrier concept. */

    fprintf(stderr, "serial_midi: opened %s\n", m->name_buf);
    return &m->base;
}
