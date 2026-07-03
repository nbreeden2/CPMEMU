#include "serial_midi.h"
#include "midi_parse.h"

#include <windows.h>
#include <mmsystem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* MIDI-output serial backend — see serial_midi.h.
 *
 * The CP/M program pokes a raw MIDI byte stream at the serial data
 * register; tx() runs it through the transport-agnostic parser in
 * midi_parse.c, and the sink below hands the results to winmm:
 *   - short messages -> midiOutShortMsg
 *   - SysEx buffers   -> midiOutLongMsg
 * The parser owns all the MIDI-stream subtlety (running status, message
 * shapes, System Real-Time interleave, SysEx); this file is just the
 * device glue. */

typedef struct {
    serial_backend_t base;
    char             name_buf[64];      /* "midi:<device name>" */
    HMIDIOUT         hmo;
    midi_parser_t    parser;
    midi_sink_t      sink;
} midi_backend_t;

/* ---- winmm sink ------------------------------------------------------ */

static void sink_short(void *ctx, uint32_t msg) {
    midi_backend_t *m = (midi_backend_t *)ctx;
    if (m->hmo) midiOutShortMsg(m->hmo, (DWORD)msg);
}

static void sink_sysex(void *ctx, const uint8_t *data, int len) {
    midi_backend_t *m = (midi_backend_t *)ctx;
    if (!m->hmo || len <= 0) return;
    MIDIHDR hdr;
    memset(&hdr, 0, sizeof hdr);
    hdr.lpData          = (LPSTR)data;
    hdr.dwBufferLength  = (DWORD)len;
    hdr.dwBytesRecorded = (DWORD)len;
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

/* ---- backend vtable -------------------------------------------------- */

static int midi_rx_ready(serial_backend_t *b) { (void)b; return 0; }

static uint8_t midi_rx(serial_backend_t *b) { (void)b; return 0; }  /* TX-only */

static void midi_tx(serial_backend_t *b, uint8_t v) {
    midi_backend_t *m = (midi_backend_t *)b;
    if (!m->hmo) return;
    midi_parser_byte(&m->parser, v, &m->sink);
}

static void midi_reset(serial_backend_t *b) {
    midi_backend_t *m = (midi_backend_t *)b;
    midi_parser_reset(&m->parser);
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

    midi_parser_reset(&m->parser);
    m->sink.ctx       = m;
    m->sink.short_msg = sink_short;
    m->sink.sysex     = sink_sysex;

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
