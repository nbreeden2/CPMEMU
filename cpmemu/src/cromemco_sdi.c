#include "cromemco_sdi.h"
#include "s100.h"
#include "trace.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* ----------------------------------------------------------------- state */

typedef struct {
    /* Control register (port 82h OUT). Raw byte + decoded bits. */
    uint8_t  ctrl;              /* E S D R C F B A */
    /* Secondary control (port 83h OUT). */
    uint8_t  ctrl2;             /* .. .. .. .. AF IN PI TP */

    /* 16-entry Colour Map RAM. Each slot = three 4-bit intensities.
     * Loaded by the 80h/81h two-write sequence. */
    uint8_t  cmap_r[16];
    uint8_t  cmap_g[16];
    uint8_t  cmap_b[16];
    /* 80h/81h FIFO: the 80h write latches slot+red and arms the
     * pair; the 81h write commits blue+green into that slot. */
    uint8_t  pend_slot;
    uint8_t  pend_r;
    int      pend_armed;

    /* Display target (NULL host = no external display wanted). Held
     * for S2; unused in S1 beyond the status line. */
    char    *host;
    uint16_t port_tcp;

    /* Wall-clock reference for the scan-timing status bits. */
    LARGE_INTEGER qpc_freq;
    LARGE_INTEGER qpc_start;
} sdi_t;

static sdi_t sdi;

/* Control-bit accessors (port 82h). */
#define CTRL_E(c)  (((c) & 0x80) != 0)   /* DMA / display enable */
#define CTRL_S(c)  (((c) & 0x40) != 0)   /* 0 = 12K, 1 = 48K     */
#define CTRL_F(c)  (((c) & 0x04) != 0)   /* 0 = nybble, 1 = bit  */

/* ---------------------------------------------------- scan-timing status */

/* NTSC-ish timing. Field rate 59.94 Hz, line rate 15.734 kHz. Driven
 * from QueryPerformanceCounter (not cpu.cycles) so a zero-cost `IN 82h`
 * poll loop still advances through the real vertical/horizontal phases
 * — see SDI_CARD.md sections 5 and 11. */
#define SDI_FIELD_HZ   59.94
#define SDI_LINE_HZ    15734.0
#define SDI_VG_DUTY    0.926     /* visible vertical fraction of a field */
#define SDI_HG_DUTY    0.81      /* visible horizontal fraction of a line */
#define SDI_VS_PULSE_S 0.0003    /* VS high window at start of vblank */

/* Status bit positions on port 82h IN. */
#define SDI_ST_VG   0x01
#define SDI_ST_VS   0x02
#define SDI_ST_HG   0x04
#define SDI_ST_ODD  0x08

static double sdi_elapsed_s(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (sdi.qpc_freq.QuadPart == 0) return 0.0;
    return (double)(now.QuadPart - sdi.qpc_start.QuadPart) /
           (double)sdi.qpc_freq.QuadPart;
}

static uint8_t sdi_status(void) {
    double t = sdi_elapsed_s();
    const double field_s = 1.0 / SDI_FIELD_HZ;
    const double line_s  = 1.0 / SDI_LINE_HZ;

    double fphase = fmod(t, field_s);
    double lphase = fmod(t, line_s);
    double vg_end = SDI_VG_DUTY * field_s;

    uint8_t st = 0;
    if (fphase < vg_end)                         st |= SDI_ST_VG;
    if (fphase >= vg_end &&
        fphase < vg_end + SDI_VS_PULSE_S)        st |= SDI_ST_VS;
    if (lphase < SDI_HG_DUTY * line_s)           st |= SDI_ST_HG;
    if (((uint64_t)(t / field_s)) & 1ull)        st |= SDI_ST_ODD;
    return st;   /* upper four bits "FUTURE USE" = 0 */
}

/* --------------------------------------------------------------- port I/O */

static uint8_t sdi_port_in(uint8_t port) {
    if (port == 0x82) return sdi_status();
    /* 80h/81h/83h have no documented read-side; the bus pull-up
     * would show 0xFF on a real card. */
    return 0xFF;
}

static void sdi_port_out(uint8_t port, uint8_t val) {
    switch (port) {
    case 0x80:
        /* RRRR CCCC — red intensity + target slot code. Arms the pair. */
        sdi.pend_slot  = val & 0x0F;
        sdi.pend_r     = (uint8_t)((val >> 4) & 0x0F);
        sdi.pend_armed = 1;
        break;
    case 0x81:
        /* BBBB GGGG — commit blue + green into the armed slot. The card
         * pairs writes by order, not by re-reading the slot code, so an
         * unpaired 81h is dropped. */
        if (sdi.pend_armed) {
            uint8_t s = sdi.pend_slot;
            sdi.cmap_r[s] = sdi.pend_r;
            sdi.cmap_g[s] = (uint8_t)(val & 0x0F);
            sdi.cmap_b[s] = (uint8_t)((val >> 4) & 0x0F);
            sdi.pend_armed = 0;
            trace_printf("SDI: cmap[%X] = R%X G%X B%X",
                         s, sdi.cmap_r[s], sdi.cmap_g[s], sdi.cmap_b[s]);
        }
        break;
    case 0x82:
        if (val != sdi.ctrl) {
            trace_printf("SDI: OUT 82h=%02X (E=%d S=%d F=%d)",
                         val, CTRL_E(val), CTRL_S(val), CTRL_F(val));
            sdi.ctrl = val;
        }
        break;
    case 0x83:
        if (val != sdi.ctrl2) {
            trace_printf("SDI: OUT 83h=%02X", val);
            sdi.ctrl2 = val;
        }
        break;
    default:
        break;
    }
}

/* --------------------------------------------------------- card callbacks */

static void sdi_reset(void) {
    /* Power-on: display off (E=0), palette cleared, no pending pair. */
    sdi.ctrl  = 0;
    sdi.ctrl2 = 0;
    sdi.pend_armed = 0;
    memset(sdi.cmap_r, 0, sizeof sdi.cmap_r);
    memset(sdi.cmap_g, 0, sizeof sdi.cmap_g);
    memset(sdi.cmap_b, 0, sizeof sdi.cmap_b);
}

/* One-line MON> CARDS status. */
static const char *sdi_status_line(void) {
    static char buf[96];
    uint8_t c = sdi.ctrl;
    snprintf(buf, sizeof buf,
             "82h=%02X (%s, %s, %s)  83h=%02X  display: %s",
             c,
             CTRL_E(c) ? "on" : "off",
             CTRL_S(c) ? "48K" : "12K",
             CTRL_F(c) ? "bit" : "nybble",
             sdi.ctrl2,
             sdi.host ? sdi.host : "none");
    return buf;
}

/* Snapshot: control regs + the 16-slot palette. The frame buffer lives
 * in g_mem and is captured by the RAM snapshot; socket state (S2) is
 * transient. */
#define SDI_SNAPSHOT_VERSION 1

static void sdi_serialize(FILE *f) {
    fputc(SDI_SNAPSHOT_VERSION & 0xFF, f);
    fputc((SDI_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(sdi.ctrl, f);
    fputc(sdi.ctrl2, f);
    fwrite(sdi.cmap_r, 1, 16, f);
    fwrite(sdi.cmap_g, 1, 16, f);
    fwrite(sdi.cmap_b, 1, 16, f);
}

static void sdi_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != SDI_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "sdi: snapshot version %d unsupported; state unchanged\n",
            version);
        return;
    }
    int c1 = fgetc(f), c2 = fgetc(f);
    if (c1 < 0 || c2 < 0) return;
    sdi.ctrl  = (uint8_t)c1;
    sdi.ctrl2 = (uint8_t)c2;
    if (fread(sdi.cmap_r, 1, 16, f) != 16) return;
    if (fread(sdi.cmap_g, 1, 16, f) != 16) return;
    if (fread(sdi.cmap_b, 1, 16, f) != 16) return;
    sdi.pend_armed = 0;
}

static s100_card_t sdi_card = {
    .name        = "Cromemco SDI",
    .reset       = sdi_reset,
    .port_in     = sdi_port_in,
    .port_out    = sdi_port_out,
    .status      = sdi_status_line,
    .serialize   = sdi_serialize,
    .deserialize = sdi_deserialize,
};

/* ----------------------------------------------------------------- init */

void cromemco_sdi_card_init(const char *host, uint16_t port) {
    memset(&sdi, 0, sizeof sdi);
    QueryPerformanceFrequency(&sdi.qpc_freq);
    QueryPerformanceCounter(&sdi.qpc_start);

    if (host && host[0]) {
        size_t hl = strlen(host);
        sdi.host = (char *)malloc(hl + 1);
        if (sdi.host) memcpy(sdi.host, host, hl + 1);
        sdi.port_tcp = port ? port : 13752;
    }

    static const uint8_t ports[] = { 0x80, 0x81, 0x82, 0x83 };
    s100_register(&sdi_card, ports, (int)sizeof ports, 0, 0);

    if (sdi.host)
        log_status("sdi: card registered, display target %s:%d\n",
                   sdi.host, sdi.port_tcp);
    else
        log_status("sdi: card registered, no display configured\n");
    trace_printf("SDI: init host=%s port=%d",
                 sdi.host ? sdi.host : "(none)", (int)sdi.port_tcp);
}
