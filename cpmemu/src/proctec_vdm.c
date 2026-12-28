/* proctec_vdm.c - Processor Technology VDM-1 video board, card core
 * (VDM1_CARD.md phase 1).
 *
 * The board is 1K of screen RAM plus one partly decoded port. Screen
 * reads are plain RAM reads; the card watches writes so phase 2 can
 * stream changes to vdm-display. The port holds the scroll / window
 * shade byte and answers two status bits:
 *
 *   STATUS        a one-shot fired by every OUT, high for 0.25-0.5 s
 *                 (MAN III-8); modelled as 0.375 s.
 *   SCAN ADVANCE  high while the beam is past the right margin: 38 of
 *                 the 102 character periods of each 64 us line.
 *
 * Both run on emulated time: cpu.cycles at CPU_SPEED, or the host clock
 * when the CPU runs unthrottled (VDM1_CARD.md section 6). */

#include "proctec_vdm.h"
#include "s100.h"
#include "cpu.h"
#include "config.h"
#include "trace.h"

#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

#define VDM_SNAPSHOT_VERSION 1

#define VDM_RAM_SIZE   0x0400
#define VDM_NPORTS     4            /* IC29 compares A2-A7 only */

#define STATUS_US      375000u      /* middle of MAN's 0.25-0.5 s */
#define LINE_CHARS     102          /* character periods per 64 us line */
#define SHOWN_CHARS    64           /* the rest is SCAN ADVANCE */
/* Character clock: 14.31818 MHz dot clock / 9 dots = 1.590909 MHz. */
#define CHAR_HZ        1590909.0

static struct {
    int      installed;
    uint16_t base;
    uint8_t  port;
    uint8_t  latch;                 /* last byte written to the port */
    uint8_t  switches;              /* MODE message layout, see .h */
    int      dirty;                 /* screen RAM written (phase 2 sends it) */
    /* STATUS one-shot: when it fired, and on which clock (the CPU_SPEED
     * in force then; a change of clock ends the pulse). */
    int      status_armed;
    int      status_mhz;
    uint64_t status_at_us;
} vdm;

int      proctec_vdm_installed(void) { return vdm.installed; }
uint16_t proctec_vdm_base(void)      { return vdm.base; }
uint8_t  proctec_vdm_port(void)      { return vdm.port; }
uint8_t  proctec_vdm_port_byte(void) { return vdm.latch; }
uint8_t  proctec_vdm_switches(void)  { return vdm.switches; }

/* ------------------------------------------------------------- time */

static double wall_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)f.QuadPart;
}

/* Emulated microseconds: CPU cycles at CPU_SPEED, else the host clock. */
static double now_us(int mhz) {
    return mhz > 0 ? (double)cpu.cycles / (double)mhz : wall_us();
}

static int status_bit(void) {
    if (!vdm.status_armed) return 0;
    int mhz = g_config.cpu_speed_mhz;
    if (mhz != vdm.status_mhz) { vdm.status_armed = 0; return 0; }
    double dt = now_us(mhz) - (double)vdm.status_at_us;
    if (dt >= 0 && dt < (double)STATUS_US) return 1;
    vdm.status_armed = 0;
    return 0;
}

static int scan_advance_bit(void) {
    double chars = now_us(g_config.cpu_speed_mhz) * (CHAR_HZ / 1e6);
    double pos = chars - (double)LINE_CHARS *
                 (double)(uint64_t)(chars / (double)LINE_CHARS);
    return pos >= (double)SHOWN_CHARS;
}

/* ------------------------------------------------------------ names */

static const char *video_name(uint8_t s) {
    switch (s & 3) { case 0: return "normal"; case 1: return "reverse"; default: return "off"; }
}
static const char *cursor_name(uint8_t s) {
    switch ((s >> 2) & 3) { case 0: return "steady"; case 1: return "blink"; default: return "off"; }
}
static const char *control_name(uint8_t s) {
    switch ((s >> 4) & 3) {
    case 0:  return "show";
    case 1:  return "show-crvt";
    case 2:  return "blank-crvt";
    default: return "cursor-only";
    }
}
static const char *charset_name(uint8_t s) {
    switch ((s >> 6) & 3) { case 0: return "6574"; case 1: return "6575"; default: return "6576"; }
}

/* -------------------------------------------------------- bus hooks */

static void vdm_mem_write(uint16_t addr, uint8_t val) {
    (void)addr; (void)val;
    vdm.dirty = 1;
}

static void vdm_port_out(uint8_t port, uint8_t val) {
    (void)port;                     /* C8-CB are one port */
    if (val != vdm.latch)
        trace_printf("VDM: port %02X (picture from row %d, line %d first)",
                     val, val >> 4, val & 0x0F);
    vdm.latch = val;
    int mhz = g_config.cpu_speed_mhz;
    vdm.status_armed = 1;
    vdm.status_mhz   = mhz;
    vdm.status_at_us = (uint64_t)now_us(mhz);
}

static uint8_t vdm_port_in(uint8_t port) {
    (void)port;
    /* Bits 2-7 are not driven [VERIFY in the schematic]: the bus pull-ups
     * read 1. */
    return (uint8_t)(0xFC | (scan_advance_bit() << 1) | status_bit());
}

/* RESET clears the STATUS one-shot; the port latches IC31/IC32 have no
 * reset line [VERIFY], so the scroll byte stays. Screen RAM keeps its
 * contents. */
static void vdm_reset(void) {
    vdm.status_armed = 0;
}

static const char *vdm_status_line(void) {
    static char buf[200];
    uint8_t l = vdm.latch, s = vdm.switches;
    snprintf(buf, sizeof buf,
             "%04X-%04X screen, port %02X-%02X = %02X (row %d, line %d)  "
             "video %s, cursor %s, control %s, ROM %s",
             vdm.base, vdm.base + VDM_RAM_SIZE - 1,
             vdm.port, vdm.port + VDM_NPORTS - 1, l, l >> 4, l & 0x0F,
             video_name(s), cursor_name(s), control_name(s), charset_name(s));
    return buf;
}

/* Snapshot (VDM1_CARD.md section 10): the port byte, plus the switches,
 * base and port it was saved with. The RAM is in the memory image; the
 * one-shot is dropped. */
static void vdm_serialize(FILE *f) {
    fputc(VDM_SNAPSHOT_VERSION & 0xFF, f);
    fputc((VDM_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(vdm.latch, f);
    fputc(vdm.switches, f);
    fputc(vdm.base & 0xFF, f);
    fputc(vdm.base >> 8, f);
    fputc(vdm.port, f);
}

static void vdm_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != VDM_SNAPSHOT_VERSION) {
        fprintf(stderr, "vdm: snapshot version %d unsupported; state unchanged\n",
                version);
        return;
    }
    int l = fgetc(f), s = fgetc(f), b0 = fgetc(f), b1 = fgetc(f), p = fgetc(f);
    if (l < 0 || s < 0 || b0 < 0 || b1 < 0 || p < 0) return;
    vdm.latch = (uint8_t)l;
    vdm.status_armed = 0;
    vdm.dirty = 1;
    uint16_t base = (uint16_t)(b0 | (b1 << 8));
    if (base != vdm.base || (uint8_t)p != vdm.port || (uint8_t)s != vdm.switches)
        fprintf(stderr, "vdm: snapshot was saved with VDM_BASE %04X, VDM_PORT "
                "%02X, switches %02X; this profile has %04X, %02X, %02X "
                "(the profile's settings stay)\n",
                base, p, s, vdm.base, vdm.port, vdm.switches);
}

static s100_card_t vdm_card = {
    .name        = "ProcTech VDM-1",
    .reset       = vdm_reset,
    .port_in     = vdm_port_in,
    .port_out    = vdm_port_out,
    .mem_write   = vdm_mem_write,
    .status      = vdm_status_line,
    .serialize   = vdm_serialize,
    .deserialize = vdm_deserialize,
};

/* ------------------------------------------------------------- init */

void proctec_vdm_init(void) {
    memset(&vdm, 0, sizeof vdm);
    vdm.base = g_config.vdm_base;
    vdm.port = g_config.vdm_port;
    vdm.switches = (uint8_t)((g_config.vdm_video & 3) |
                             ((g_config.vdm_cursor & 3) << 2) |
                             ((g_config.vdm_control & 3) << 4) |
                             ((g_config.vdm_charset & 3) << 6));
    vdm.latch = 0;                  /* power-on value (proposed: 00) */

    uint8_t ports[VDM_NPORTS];
    for (int i = 0; i < VDM_NPORTS; i++) ports[i] = (uint8_t)(vdm.port + i);
    s100_register(&vdm_card, ports, VDM_NPORTS, vdm.base, VDM_RAM_SIZE);
    vdm.installed = 1;
    log_status("vdm: screen %04X-%04X, port %02X-%02X, video %s, cursor %s, "
               "control %s, ROM %s\n",
               vdm.base, vdm.base + VDM_RAM_SIZE - 1, vdm.port,
               vdm.port + VDM_NPORTS - 1, video_name(vdm.switches),
               cursor_name(vdm.switches), control_name(vdm.switches),
               charset_name(vdm.switches));
}
