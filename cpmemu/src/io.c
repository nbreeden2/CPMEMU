#include "io.h"
#include "panel.h"
#include "fif.h"
#include "s100.h"
#include "bpio.h"
#include "serial.h"
#include "serial_tcp.h"
#include "serial_com.h"
#include "serial_file.h"
#include "serial_modem.h"
#include "serial_midi.h"
#include "sio2.h"
#include "sio88.h"
#include "cromemco_tuart_card.h"
#include "cromemco_fdc_card.h"
#include "cromemco_wdi_card.h"
#include "cromemco_d7a_card.h"
#include "cromemco_sdi.h"
#include "ptr300.h"
#include "sound.h"
#include "sound_midi.h"
#include "config.h"
#include "memory.h"
#include "rtc.h"
#include "dcdd.h"
#include "am9511_card.h"
#include "trace.h"
#include "card_desc.h"
#include "imsai_vio.h"
#include "proctec_vdm.h"
#include "tarbell.h"
#include "proctec_cuts.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "plat.h"

/* I/O dispatch layer.
 *
 * The CPU calls io_in/io_out, which delegate to the S-100 card
 * registry. Built-in devices live here as s100_card_t instances and
 * are registered by io_init() at startup. New cards (DAZZLER, etc.)
 * can live in their own .c files and self-register the same way.
 *
 * Built-in cards:
 *   SIO — SIO-2 serial ports (02/03, 04/05, 22/23, 24/25) tied to
 *         a serial_backend_t. Default backend is the host console
 *         (serial_cmd). Register-level 8251 emulation and the ability
 *         to pick TCP / USB-COM backends land in Phase 2B-C.
 *   FIF — port FD, bridges to the fdcServer disk service.
 *   CPA — IMSAI CP-A front panel, port FF: OUT drives the Programmed
 *         Output LEDs, IN reads the DATA/SENSE switches. The monitor's
 *         K command manipulates the switch register in this module.
 */

/* ---- SIO card (placeholder serial, one channel) ---------------------- */

/* The "SIO" is still the Phase-1 placeholder: all four channel data
 * ports act as a single console. What changed in Phase 2A is that the
 * bytes flow through a backend vtable, so a later configuration pass
 * can point it at something other than the host TTY without touching
 * this code. */
static serial_backend_t *g_sio_backend = NULL;

static int sio_is_data(uint8_t p) {
    return p == 0x02 || p == 0x04 || p == 0x22 || p == 0x24;
}

static uint8_t sio_port_in(uint8_t port) {
    if (sio_is_data(port)) {
        /* Blocking — consumers typically poll status first, but the
         * ROM monitor reads data directly expecting a byte. */
        return g_sio_backend ? g_sio_backend->rx(g_sio_backend) : 0xFF;
    }
    /* Status port: TX always ready; RX reflects the backend queue. */
    uint8_t s = 0x01;
    if (g_sio_backend && g_sio_backend->rx_ready(g_sio_backend)) s |= 0x02;
    return s;
}

static void sio_port_out(uint8_t port, uint8_t val) {
    if (sio_is_data(port)) {
        if (g_sio_backend) g_sio_backend->tx(g_sio_backend, val);
        return;
    }
    /* Status-port writes are 8251 control-register init; ignore. */
}

static void sio_reset(void) {
    if (g_sio_backend && g_sio_backend->reset) g_sio_backend->reset(g_sio_backend);
}

static void sio_shutdown(void) {
    if (g_sio_backend && g_sio_backend->shutdown) g_sio_backend->shutdown(g_sio_backend);
}

static void sio_tick(void) {
    if (g_sio_backend && g_sio_backend->tick) g_sio_backend->tick(g_sio_backend);
}

static s100_card_t sio_card = {
    .name     = "cpmemu SIO",
    .port_in  = sio_port_in,
    .port_out = sio_port_out,
    .reset    = sio_reset,
    .shutdown = sio_shutdown,
    .tick     = sio_tick,
};

/* ---- FIF card (fdcServer bridge) -------------------------------------- */

static uint8_t fif_card_port_in(uint8_t port) {
    (void)port;
    return fif_port_in();
}

static void fif_card_port_out(uint8_t port, uint8_t val) {
    (void)port;
    fif_port_out(val);
}

static s100_card_t fif_card = {
    .name = "IMSAI FIF",
    .port_in  = fif_card_port_in,
    .port_out = fif_card_port_out,
    .tick     = fif_tick,             /* a timed DD completes (FIF_TIMING) */
    .reset    = fif_timing_cancel,    /* reset drops a DD still in flight */
};

/* ---- CP-A front panel (port FF: LEDs + DATA switches) ---------------- */

static uint8_t g_switches = 0x00;

uint8_t io_get_switches(void)      { return g_switches; }
void    io_set_switches(uint8_t v) { g_switches = v;    }

#define ANSI_RED    "\033[31m"
#define ANSI_RESET  "\033[0m"

static uint8_t cpa_port_in(uint8_t port) {
    (void)port;
    return g_switches;
}

static void cpa_port_out(uint8_t port, uint8_t val) {
    (void)port;
    /* The Altair's panel has sense switches but no programmed-output
     * lights: OUT FFh goes nowhere (FRONT_PANEL.md section 5). */
    if (g_config.frontpanel_enabled && g_config.frontpanel_model == 1) return;
    /* LEDs are active-low: bit=0 lights the LED, bit=1 dark. Both the
     * visual and the hex print the lit pattern, so they match each
     * other and match the original semantic value the BIOS started
     * with. The IMSAI BIOS displays FIF error codes by doing CMA
     * before OUT FFh — so the byte on the bus is the complement of
     * the FIF code, but the LEDs (active-low) re-invert it back, and
     * we want the hex to show that same recovered value. Example:
     * fdcServer's disk-change error (0xB1) reaches BIOS, BIOS does
     * CMA → 0x4E goes to port FFh, the LEDs light the 0xB1 pattern,
     * and we print [B1] to match. */
    uint8_t lit = (uint8_t)(~val & 0xFF);
    /* A connected graphical front panel shows these on its programmed
     * output lights instead of the console line (FRONT_PANEL.md). */
    panel_set_datout(val);
    if (panel_connected()) return;
    fputs("[LEDs ", stderr);
    for (int b = 7; b >= 0; b--) {
        if ((lit >> b) & 1) fputs(ANSI_RED   "\xFE", stderr);
        else                fputs(ANSI_RESET "\xF9", stderr);
    }
    fprintf(stderr, ANSI_RESET "][%02X]\n", lit);
}

/* CPA snapshot: the front-panel data switches register (one byte).
 * The LEDs are write-side only - they reflect whatever the BIOS just
 * wrote to port FFh and have no persistent state of their own. */
#define CPA_SNAPSHOT_VERSION 1

static void cpa_serialize(FILE *f) {
    fputc(CPA_SNAPSHOT_VERSION & 0xFF, f);
    fputc((CPA_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(g_switches, f);
}

static void cpa_deserialize(FILE *f) {
    int lo = fgetc(f);
    int hi = fgetc(f);
    int sw = fgetc(f);
    if (lo < 0 || hi < 0 || sw < 0) return;
    int version = lo | (hi << 8);
    if (version != CPA_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "cpa: snapshot version %d unsupported; switches unchanged\n",
            version);
        return;
    }
    g_switches = (uint8_t)sw;
}

/* What MON> CARDS calls the port FF card. On an Altair panel port FF is
 * only the sense switches (nothing answers OUT FF); on the IMSAI and
 * the Z-1 (which uses the IMSAI panel) it is the sense switches in and
 * the PROGRAMMED OUTPUT lights out, so it takes the IMSAI's wording.
 * The card's `name` stays "IMSAI CP-A": SAVE files key on it. */
static const char *cpa_label(void) {
    if (g_config.frontpanel_enabled && g_config.frontpanel_model == 1)
        return "Sense switches";
    return "Programmed I/O";
}

static s100_card_t cpa_card = {
    .name        = "IMSAI CP-A",
    .label       = cpa_label,
    .port_in     = cpa_port_in,
    .port_out    = cpa_port_out,
    .serialize   = cpa_serialize,
    .deserialize = cpa_deserialize,
};

/* ---- MMU card (Z80pack imsaisim binary bank-select) ------------------ */

/* Port 40h: read returns g_selbnk; write stores it (range-checked
 * against MMU_MAXSEG). The CP/M 3 banked BIOS writes here before every
 * banked operation; the actual address translation lives in the
 * mem_read/mem_write inlines in memory.h.
 *
 * Port F3h: MEMCTL stub. The Z80pack cold-boot loader writes 0xC0 here
 * to disable the MPU-B banked ROM (a card we don't emulate); the BIOS
 * never reads it back. Claiming the port keeps it off the "unmapped
 * port" path so it doesn't pollute MON> PORTS as a stray write. */
static uint8_t mmu_port_in(uint8_t port) {
    if (port == 0x40) return g_selbnk;
    return 0xFF;
}

static void mmu_port_out(uint8_t port, uint8_t val) {
    if (port == 0x40) {
        if (val < MMU_MAXSEG) {
            g_selbnk = val;
        } else {
            /* Out-of-range bank request. Trace every occurrence (so the
             * full pattern is captured if a BIOS bug loops on it), but
             * stderr once per session so a typo or genuine bug surfaces
             * without scrolling the console. Drop the write either way. */
            static int warned = 0;
            trace_printf("MMU: out 40h, %02X (MAXSEG=%d), ignored",
                         val, MMU_MAXSEG);
            if (!warned) {
                fprintf(stderr,
                        "mmu: invalid bank %02X (MAXSEG=%d), ignored "
                        "(further occurrences in trace.log only)\n",
                        val, MMU_MAXSEG);
                warned = 1;
            }
        }
        return;
    }
    (void)val;
}

static s100_card_t mmu_card = {
    .name     = "Z80pack MMU",
    .reset    = mmu_reset,
    .port_in  = mmu_port_in,
    .port_out = mmu_port_out,
};

/* ---- Cromemco RDOS-3 / CDOS bank select (port 0x40) -----------------
 * One-hot bank select plus a boot-ROM overlay drop, matching z80pack
 * cromemcosim's mmu_out. The RDOS 3.08 ROM is loaded at C000-DFFF via
 * the standard ROM= key (marked read-only); the first OUT 40h - which
 * the CDOS boot loader issues immediately (its boot sector opens with
 * MVI A,1; OUT 40h) - clears those ROM marks so the region becomes the
 * RAM the OS then runs in. One-hot value -> bank: 01->0, 02->1, 04->2,
 * 08->3, 10->4, 20->5, 40->6; 80/81 = bank 0 + upper-32K-common (the
 * common flag is approximated as bank 0 for this minimal spike).
 *
 * Mutually exclusive with the binary Z80pack MMU (both own port 40h). */
static int cromemco_rom_dropped = 0;

static void cromemco_bank_out(uint8_t port, uint8_t val) {
    if (port != 0x40) return;
    if (!cromemco_rom_dropped) {
        mem_rom_clear_range(0xC000, 0xE000);   /* drop the RDOS boot ROM */
        cromemco_rom_dropped = 1;
        trace_printf("cromemco-bank: OUT 40h,%02X -> boot ROM dropped", val);
    }
    /* One-hot bank select + the `common` (upper-32K-shared) flag, per
     * z80pack cromemcosim mmu_out. 80/81 = bank 0 WITH common set. */
    uint8_t sel;
    uint8_t common = 0;
    switch (val) {
        case 0x00: case 0x01: sel = 0; break;
        case 0x02: sel = 1; break;
        case 0x04: sel = 2; break;
        case 0x08: sel = 3; break;
        case 0x10: sel = 4; break;
        case 0x20: sel = 5; break;
        case 0x40: sel = 6; break;
        case 0x80: case 0x81: sel = 0; common = 1; break;
        default:
            trace_printf("cromemco-bank: unsupported OUT 40h,%02X", val);
            return;
    }
    if (sel < MMU_MAXSEG) g_selbnk = sel;
    g_cromemco_common = common;
}

static uint8_t cromemco_bank_in(uint8_t port) {
    return (port == 0x40) ? g_selbnk : 0xFF;
}

static void cromemco_bank_reset(void) {
    g_selbnk = 0;
    g_cromemco_common = 0;
    cromemco_rom_dropped = 0;
}

static s100_card_t cromemco_bank_card = {
    .name     = "Cromemco bank",
    .reset    = cromemco_bank_reset,
    .port_in  = cromemco_bank_in,
    .port_out = cromemco_bank_out,
};

static const uint8_t cromemco_bank_ports[] = { 0x40 };

/* ---- Per-port write log (MON> LOGIO) --------------------------------- */

/* Per-port write log slots. Each opened via io_logio_open() from the
 * LOGIO monitor command, hooked into io_out() below. fflush per write
 * so the file is usable while emulation runs and survives an abrupt
 * kill — the user explicitly accepted the slowdown.
 *
 * Multiple ports can be logged simultaneously (LOGIO_MAX slots).
 * Re-opening an already-watched port replaces that slot's file. */
typedef struct {
    FILE   *fp;
    uint8_t port;
    char    path[128];
} logio_slot_t;

static logio_slot_t g_logio[LOGIO_MAX];

static logio_slot_t *logio_find(uint8_t port) {
    for (int i = 0; i < LOGIO_MAX; i++)
        if (g_logio[i].fp && g_logio[i].port == port) return &g_logio[i];
    return NULL;
}

static logio_slot_t *logio_alloc(void) {
    for (int i = 0; i < LOGIO_MAX; i++)
        if (!g_logio[i].fp) return &g_logio[i];
    return NULL;
}

int io_logio_open(uint8_t port, const char *path) {
    /* Re-opening the same port replaces its file in place. */
    logio_slot_t *s = logio_find(port);
    if (s) { fclose(s->fp); s->fp = NULL; }
    else   { s = logio_alloc(); if (!s) return -2; }

    FILE *fp = fopen(path, "w");
    if (!fp) return -1;
    s->fp   = fp;
    s->port = port;
    size_t n = strlen(path);
    if (n >= sizeof s->path) n = sizeof s->path - 1;
    memcpy(s->path, path, n);
    s->path[n] = 0;
    return 0;
}

int io_logio_close_port(uint8_t port) {
    logio_slot_t *s = logio_find(port);
    if (!s) return 0;
    fclose(s->fp);
    s->fp = NULL;
    s->path[0] = 0;
    return 1;
}

void io_logio_close_all(void) {
    for (int i = 0; i < LOGIO_MAX; i++) {
        if (g_logio[i].fp) { fclose(g_logio[i].fp); g_logio[i].fp = NULL; }
        g_logio[i].path[0] = 0;
    }
}

int io_logio_get(int idx, uint8_t *port_out, const char **path_out) {
    if (idx < 0 || idx >= LOGIO_MAX) return 0;
    if (!g_logio[idx].fp) return 0;
    if (port_out) *port_out = g_logio[idx].port;
    if (path_out) *path_out = g_logio[idx].path;
    return 1;
}

/* ---- Thin CPU I/O wrappers ------------------------------------------- */

/* These are the CPU's only I/O entry points. BPIO checks live here
 * (not in s100_port_*) so that direct s100_port_in/_out calls from
 * MCP / monitor inspection do NOT fire a port breakpoint — only
 * actual emulated-CPU I/O does. */
int g_io_wait_states;

void io_add_wait(int n) {
    g_io_wait_states += n;
}

uint8_t io_in(uint8_t port) {
    g_io_wait_states = 0;
    uint8_t v = s100_port_in(port);
    if (g_bpio_active) bpio_check(port, BPIO_DIR_R, v);
    return v;
}

void io_out(uint8_t port, uint8_t val) {
    g_io_wait_states = 0;
    s100_port_out(port, val);
    if (g_bpio_active) bpio_check(port, BPIO_DIR_W, val);
    /* Walk LOGIO slots. Small fixed array — fast in the common case
     * where no slot is active, and at most LOGIO_MAX comparisons when
     * one is. A port can appear in at most one slot. */
    for (int i = 0; i < LOGIO_MAX; i++) {
        if (g_logio[i].fp && g_logio[i].port == port) {
            fprintf(g_logio[i].fp, "%02X\n", (unsigned)val);
            fflush(g_logio[i].fp);
            break;
        }
    }
}

/* ---- Init — called once from main after s100_init() ------------------ */

/* Parse an SIO_BACKEND-style spec string into a backend.
 * See io.h for documentation.
 *
 * Prefix matches are case-insensitive — `MODEM:`, `Tcp:`, `cmd` and
 * `CMD` all work. Argument bytes after the prefix (hostnames, paths,
 * COM port names) keep their original case. */
/* "off" / "none" / "disabled" tokens (case-insensitive) explicitly
 * disable a serial card. spec_is_off() treats absent (NULL/empty)
 * AS off too — convenient at install sites where both mean "don't
 * install the card." spec_is_explicitly_off() distinguishes them
 * for the placeholder SIO branch, where absent means "default to
 * cmd" but explicit OFF means "really nothing." */
static int spec_is_explicitly_off(const char *spec) {
    if (!spec || !*spec) return 0;
    return _stricmp(spec, "off") == 0 ||
           _stricmp(spec, "none") == 0 ||
           _stricmp(spec, "disabled") == 0;
}
static int spec_is_off(const char *spec) {
    if (!spec || !*spec) return 1;
    return spec_is_explicitly_off(spec);
}

serial_backend_t *io_pick_backend(const char *spec) {
    if (!spec || !*spec) return serial_cmd_get();
    /* Defensive: callers should pre-check with spec_is_off, but if
     * an off/none/disabled spec slips through, return NULL silently
     * instead of the "unknown form" stderr warning. */
    if (spec_is_explicitly_off(spec)) return NULL;

    if (_stricmp(spec, "cmd") == 0) return serial_cmd_get();

    if (_strnicmp(spec, "tcp-listen:", 11) == 0) {
        int port = atoi(spec + 11);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "SIO_BACKEND: bad port in '%s'\n", spec);
            return NULL;
        }
        serial_backend_t *b = serial_tcp_listen((uint16_t)port);
        if (!b) fprintf(stderr, "SIO_BACKEND: serial_tcp_listen failed for '%s'\n", spec);
        return b;
    }

    if (_strnicmp(spec, "tcp:", 4) == 0) {
        const char *rest = spec + 4;
        const char *colon = strrchr(rest, ':');
        if (!colon || colon == rest) {
            fprintf(stderr, "SIO_BACKEND: tcp form needs HOST:PORT, got '%s'\n", spec);
            return NULL;
        }
        size_t hlen = (size_t)(colon - rest);
        char host[64];
        if (hlen >= sizeof host) {
            fprintf(stderr, "SIO_BACKEND: host too long in '%s'\n", spec);
            return NULL;
        }
        memcpy(host, rest, hlen);
        host[hlen] = 0;
        int port = atoi(colon + 1);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "SIO_BACKEND: bad port in '%s'\n", spec);
            return NULL;
        }
        serial_backend_t *b = serial_tcp_new(host, (uint16_t)port);
        if (!b) fprintf(stderr, "SIO_BACKEND: serial_tcp_new failed for '%s'\n", spec);
        return b;
    }

    if (_strnicmp(spec, "file:", 5) == 0) {
        /* file:PATH — append all TX bytes to a local file. Use this
         * for routing CP/M's LIST device (printer) to disk, or any
         * serial output you want to capture verbatim. PATH is taken
         * literally — relative paths resolve against the cpmemu CWD,
         * absolute paths just go where they say. */
        const char *path = spec + 5;
        if (!*path) {
            fprintf(stderr, "SIO_BACKEND: file: form needs a PATH\n");
            return NULL;
        }
        serial_backend_t *b = serial_file_new(path);
        if (!b) fprintf(stderr, "SIO_BACKEND: serial_file_new failed for '%s'\n", spec);
        return b;
    }

    if (_strnicmp(spec, "midi:", 5) == 0) {
        /* midi:[index] — treat the channel as a period MIDI port and
         * forward its byte stream to a host MIDI output device (winmm).
         * Empty = the Windows default synth (MIDI_MAPPER); a number
         * picks a device index (listed at startup). See serial_midi.h. */
        const char *opts = spec + 5;
        serial_backend_t *b = serial_midi_new(opts);
        if (!b) fprintf(stderr, "SIO_BACKEND: serial_midi_new failed for '%s'\n", spec);
        return b;
    }

    if (_stricmp(spec, "vio:") == 0 || _stricmp(spec, "vio") == 0) {
        /* vio: - the IMSAI VIO keyboard (VIO_CARD.md): keys typed in
         * vio-display plus the cpmemu console; output is dropped. */
        return imsai_vio_kbd_backend();
    }

    if (_strnicmp(spec, "modem:", 6) == 0) {
        /* modem:[opt=val[,opt=val]...] — Hayes-compatible modem
         * with telnet-as-phone-line. Options parsed by the backend
         * itself (phonebook=, listen=, connect-rate=). See
         * serial_modem.h. */
        const char *opts = spec + 6;
        serial_backend_t *b = serial_modem_new(opts);
        if (!b) fprintf(stderr, "SIO_BACKEND: serial_modem_new failed for '%s'\n", spec);
        return b;
    }

    if (_strnicmp(spec, "com:", 4) == 0) {
        /* com:PORT[:baud[,DPS]]   PORT is "COMn", DPS is e.g. 8N1.
         * Defaults: 9600 baud, 8N1. */
        const char *rest = spec + 4;
        const char *colon = strchr(rest, ':');
        char port[256];                 /* COM12, or /dev/serial/by-id/... */
        int  baud = 9600;
        int  data_bits = 8;
        char parity = 'N';
        int  stop_bits = 1;

        size_t plen = colon ? (size_t)(colon - rest) : strlen(rest);
        if (plen == 0 || plen >= sizeof port) {
            fprintf(stderr, "SIO_BACKEND: bad COM port name in '%s'\n", spec);
            return NULL;
        }
        memcpy(port, rest, plen);
        port[plen] = 0;

        if (colon) {
            const char *params = colon + 1;
            const char *comma  = strchr(params, ',');
            char baud_str[16];
            size_t blen = comma ? (size_t)(comma - params) : strlen(params);
            if (blen == 0 || blen >= sizeof baud_str) {
                fprintf(stderr, "SIO_BACKEND: bad baud in '%s'\n", spec);
                return NULL;
            }
            memcpy(baud_str, params, blen);
            baud_str[blen] = 0;
            baud = atoi(baud_str);
            if (comma) {
                const char *fmt = comma + 1;
                if (strlen(fmt) != 3) {
                    fprintf(stderr, "SIO_BACKEND: format must be DPS like 8N1, got '%s'\n", fmt);
                    return NULL;
                }
                data_bits = fmt[0] - '0';
                parity    = fmt[1];
                stop_bits = fmt[2] - '0';
            }
        }

        serial_backend_t *b = serial_com_new(port, baud, data_bits, parity, stop_bits);
        if (!b) fprintf(stderr, "SIO_BACKEND: serial_com_new failed for '%s'\n", spec);
        return b;
    }

    fprintf(stderr, "SIO_BACKEND: unknown form '%s' "
                    "(use cmd, tcp:HOST:PORT, tcp-listen:PORT, com:COMn:baud,DPS, "
                    "file:PATH, midi:[index], modem:[opts], or vio:)\n",
            spec);
    return NULL;
}

void io_init(void) {
    /* Make sure the LOGIO files are flushed/closed even on a path that
     * skips the explicit shutdown chain in main.c. */
    atexit(io_logio_close_all);

    static const uint8_t sio_ports[] = {
        0x02, 0x03, 0x04, 0x05, 0x22, 0x23, 0x24, 0x25
    };
    static const uint8_t fif_ports[] = { 0xFD };
    static const uint8_t cpa_ports[] = { 0xFF };
    static const uint8_t mmu_ports[] = { 0x40, 0xF3 };

    /* Pick a serial card.
     *
     * - If the user set any SIO2_* or SIO88_* key, install the
     *   corresponding proper card(s) with register-level USART
     *   emulation. Each channel gets its own backend.
     * - Otherwise install the Phase-1 placeholder ("SIO") that
     *   treats all four-port-pairs as one console channel. This
     *   keeps existing CNFs working unchanged.
     *
     * Mixing both is rejected at startup — the placeholder claims
     * the same ports as the SIO-2 card and the result would be
     * confusing. The user must pick a side. */
    /* Resolve each card to "will install" up front:
     *   card_enabled AND at least one channel non-off
     * The card-level enable (SIO2 = off / SIO2B = off / SIO88 = off /
     * SIO88B = off) is a hard override that wins over any per-channel
     * spec. Writing SIO2 = off + SIO2_CHA = cmd still kills the card -
     * the rationale is that a profile composed by includes shouldn't
     * have its card-level decision silently re-enabled by a stray
     * channel spec further down. */
    /* Serial card instances (SIO2..SIO2D, SIO88..SIO88D): a card that is
     * switched on is fitted and answers its ports, like a real board on
     * the bus, even with nothing attached to its channels (they stay
     * idle). Base from <name>_BASE or the descriptor default (config_load
     * already rejected a missing one). */
    const card_desc_t *d_sio2  = card_desc_find("SIO2");
    const card_desc_t *d_sio88 = card_desc_find("SIO88");
    int install_sio2[CFG_UART_INSTANCES], install_sio88[CFG_UART_INSTANCES];
    int any_uart = 0;
    for (int i = 0; i < CFG_UART_INSTANCES; i++) {
        install_sio2[i]  = g_config.sio2[i].enabled &&
                           card_desc_effective_base(d_sio2, i) >= 0;
        install_sio88[i] = g_config.sio88[i].enabled &&
                           card_desc_effective_base(d_sio88, i) >= 0;
        any_uart |= install_sio2[i] | install_sio88[i];
    }
    /* TU-ARTs: TUARTxx = on fits one (the older TUARTxx = <backend> form
     * sets the same flag); TUARTxx_CHA attaches a backend. */
    int install_tuart0a = g_config.tuart0a_enabled;
    int install_tuart1a = g_config.tuart1a_enabled;
    int install_tuart1b = g_config.tuart1b_enabled;

    /* has_proper = any per-channel UART card or TU-ART will install.
     * Suppresses the SIO placeholder fallback so the user's chosen
     * card(s) don't fight the placeholder for ports. */
    int has_proper = any_uart ||
                     install_tuart0a || install_tuart1a || install_tuart1b;

    if (has_proper) {
        if (g_config.sio_backend_spec &&
            !spec_is_explicitly_off(g_config.sio_backend_spec)) {
            fprintf(stderr,
              "config: SIO_BACKEND ignored - SIO2_/SIO88_/TUART keys take precedence\n");
        }
        for (int i = 0; i < CFG_UART_INSTANCES; i++) {
            const cfg_uart_card_t *c = &g_config.sio2[i];
            if (!install_sio2[i]) continue;
            serial_backend_t *a = !spec_is_off(c->cha_spec) ? io_pick_backend(c->cha_spec) : NULL;
            serial_backend_t *b = !spec_is_off(c->chb_spec) ? io_pick_backend(c->chb_spec) : NULL;
            /* sio2.c counts from the first 8251 port (block + 2). */
            sio2_init((uint8_t)(card_desc_effective_base(d_sio2, i) + 2), a, b,
                      c->cha_baud, c->chb_baud);
        }
        for (int i = 0; i < CFG_UART_INSTANCES; i++) {
            const cfg_uart_card_t *c = &g_config.sio88[i];
            if (!install_sio88[i]) continue;
            serial_backend_t *a = !spec_is_off(c->cha_spec) ? io_pick_backend(c->cha_spec) : NULL;
            serial_backend_t *b = !spec_is_off(c->chb_spec) ? io_pick_backend(c->chb_spec) : NULL;
            sio88_init((uint8_t)card_desc_effective_base(d_sio88, i), a, b,
                       c->cha_baud, c->chb_baud);
        }
    } else if (g_config.vdm_enabled && g_config.vdm_kbd &&
               !g_config.sio_backend_spec) {
        /* The VDM card's keyboard is the machine's console keyboard
         * (VDM1_CARD.md section 8): no default console, whose ports
         * 02-05 would sit on the keyboard's 04/05. The cpmemu console
         * still types into the keyboard and reaches MON>. A profile that
         * wants the default console too names it with SIO_BACKEND. */
    } else if (!spec_is_explicitly_off(g_config.sio_backend_spec)) {
        /* Placeholder path. Absent key falls back to the host-console
         * CMD backend so the emulator always boots with a working
         * console — a typo doesn't lock the user out. SIO_BACKEND=off
         * explicitly suppresses even the placeholder. */
        g_sio_backend = io_pick_backend(g_config.sio_backend_spec);
        if (!g_sio_backend) g_sio_backend = serial_cmd_get();
        fprintf(stderr, "sio: backend = %s\n", g_sio_backend->name);
        s100_register(&sio_card, sio_ports, sizeof sio_ports, 0, 0);
    }

    /* Cromemco TU-ART cards. 0A at 0x00-0x09 (with timers), 1A at
     * 0x20-0x24, 1B at 0x50-0x54. Each independent: a Cromemco
     * profile installs whichever subset it needs. Counted in
     * has_proper above so any TUART install suppresses the SIO
     * fallback. Backend = NULL is legal (card registers, channel
     * reads as no-carrier). */
    /* No backend given = nothing attached (NULL), NOT the console:
     * io_pick_backend(NULL) would return cmd. */
    if (install_tuart0a)
        cromemco_tuart_0a_init(spec_is_off(g_config.tuart0a_spec) ? NULL
                               : io_pick_backend(g_config.tuart0a_spec));
    if (install_tuart1a)
        cromemco_tuart_1a_init(spec_is_off(g_config.tuart1a_spec) ? NULL
                               : io_pick_backend(g_config.tuart1a_spec));
    if (install_tuart1b)
        cromemco_tuart_1b_init(spec_is_off(g_config.tuart1b_spec) ? NULL
                               : io_pick_backend(g_config.tuart1b_spec));

    /* VT100/VT132 AUX-port relay. When CON_AUX names a backend, wire it
     * onto the console (CMD) backend: console TX bytes bracketed by the
     * VT132 AUX-redirect escapes (ESC[?38h .. ESC<ETX>) are diverted
     * there — typically a tcp-listen wire that tek-display attaches to,
     * standing in for a Tek 4010 on the VT's AUX port. Only meaningful
     * when the console is on the CMD backend; harmless otherwise (the
     * relay just never sees the escape stream). */
    if (!spec_is_off(g_config.con_aux_spec)) {
        serial_backend_t *aux = io_pick_backend(g_config.con_aux_spec);
        if (aux) {
            serial_cmd_set_aux(aux);
            fprintf(stderr, "con: aux port = %s\n", aux->name);
        }
    }

    /* Cromemco 4FDC/16FDC. Installs whenever CFDC=on, so the card shows
     * in MON> CARDS and its MON> CFDC command are consistent even before
     * any drive is mounted (drives can be mounted later via MON> CFDC
     * MOUNT). Matches how FIF and DCDD register when enabled. RDOS boot
     * ROM is loaded via the standard ROM= key; the FDC card itself is
     * just the WD1771/WD1793 register surface. */
    if (g_config.cfdc_enabled) {
        cromemco_fdc_card_init(g_config.cfdc_disks_dir,
                               g_config.cfdc_drive_path[0],
                               g_config.cfdc_drive_path[1],
                               g_config.cfdc_drive_path[2],
                               g_config.cfdc_drive_path[3]);
    } else {
        log_status("cfdc: disabled by config\n");
    }

    /* Tarbell 1011D (VDM1_CARD.md phase 4): ports F8-FC and the boot ROM
     * at 0000. Installs whenever TARBELL = on, drives or not. */
    if (g_config.tarbell_enabled) tarbell_init();
    if (g_config.cuts_enabled) cuts_init();

    /* Cromemco WDI-II hard-disk controller (ports E0-EF). Off by
     * default; opt-in via WDI=on. Shares the FDC's disks directory:
     * WDI_DISKS_DIR overrides, else CFDC_DISKS_DIR. Must install after
     * the FDC so a shared dsk_path() directory is already set. */
    if (g_config.wdi_enabled) {
        const char *wdir = g_config.wdi_disks_dir ? g_config.wdi_disks_dir
                                                   : g_config.cfdc_disks_dir;
        cromemco_wdi_card_init(wdir);
    }

    /* Cromemco D+7A I/O. Off by default; opt-in via D7A=on. Phase
     * C7.1 is loopback only - analog and digital reads return
     * whatever the CPU last wrote. */
    if (g_config.d7a_enabled) {
        cromemco_d7a_card_init(g_config.d7a_port_base);
    }

    /* Cromemco SDI colour-graphics card (ports 80h-83h). Off by
     * default; opt-in via SDI=on. S1 is the port surface + wall-clock
     * scan-timing status only; frame streaming to sdi-display arrives
     * in S2. */
    if (g_config.sdi_enabled) {
        cromemco_sdi_card_init(g_config.sdi_host, g_config.sdi_port_tcp,
                               g_config.sdi_48ktp);
    }

    /* Processor Technology VDM-1 (VDM1_CARD.md): 1K screen RAM at
     * VDM_BASE, port VDM_PORT (C8-CB). Off by default. */
    if (g_config.vdm_enabled) proctec_vdm_init();

    if (g_config.fif_enabled) {
        s100_register(&fif_card, fif_ports, sizeof fif_ports, 0, 0);
    } else log_status("fif: disabled by config\n");

    /* The CP-A board IS the IMSAI front panel, so FRONTPANEL = on brings
     * port FF with it (sense switches in, programmed output out) whether
     * or not CPA = on; on the Altair the panel's sense switches answer
     * IN FFh. One device on port FF either way (FRONT_PANEL.md section 5). */
    if (g_config.cpa_enabled || g_config.frontpanel_enabled) {
        s100_register(&cpa_card, cpa_ports, sizeof cpa_ports, 0, 0);
    } else log_status("cpa: disabled by config\n");

    if (g_config.cromemco_bank_enabled) {
        /* Cromemco banking claims port 40h, so it replaces the binary MMU.
         * Switch the memory core into 64K-bank + common mode. */
        g_cromemco_bank = 1;
        /* Port 40h is shared by design: every Cromemco bank-switched
         * memory board (and the SDI's 48KTP) listens to it. */
        s100_register_shared(&cromemco_bank_card, cromemco_bank_ports,
                             sizeof cromemco_bank_ports, 0, 0,
                             "cromemco-bank");
        log_status("cromemco-bank: on (64K banks, one-hot port 40h + common flag)\n");
        /* Cromemco banking deliberately replaces the binary MMU on port 40h;
         * MMU=on is the default, so this is normal, not worth a warning. */
    } else if (g_config.mmu_enabled) {
        s100_register(&mmu_card, mmu_ports, sizeof mmu_ports, 0, 0);
    } else log_status("mmu: disabled by config\n");

    if (g_config.rtc_enabled) rtc_init();
    else                       log_status("rtc: disabled by config\n");

    if (g_config.dcdd_enabled) dcdd_init();
    else                        log_status("dcdd: disabled by config\n");

    /* Am9511A APU floating-point coprocessor at ports A2h/A3h. */
    if (g_config.apu_enabled) am9511_card_init();
    else                       log_status("apu: disabled by config\n");

    /* PTR-300 line printer card. PTR300 = on fits it; with no
     * PTR300 key, a PTR300_BACKEND that isn't off fits it (the older
     * form). Fitted with no backend = no printer attached: the port
     * reads FF, which the BIOS takes as "no printer". */
    int has_ptr_backend = !spec_is_off(g_config.ptr300_backend_spec);
    int fit_ptr = g_config.ptr300_enabled == 1 ||
                  (g_config.ptr300_enabled == -1 && has_ptr_backend);
    if (fit_ptr) {
        serial_backend_t *pb = has_ptr_backend ? io_pick_backend(g_config.ptr300_backend_spec)
                                               : NULL;
        if (has_ptr_backend && !pb)
            fprintf(stderr, "ptr-300: backend spec '%s' failed; printer not installed\n",
                    g_config.ptr300_backend_spec);
        else
            ptr300_init(g_config.ptr300_port, pb, g_config.ptr300_idle_ms);
    }

    if (g_config.sound_enabled) {
        sound_init(g_config.sound_port,
                   g_config.sound_host,        /* NULL ⇒ default 127.0.0.1 */
                   g_config.sound_port_tcp);   /* 0    ⇒ default 13751     */

        /* Optional on-board MIDI UART (6850). Part of the sound board, so
         * only installed when the board is present AND the MIDI section is
         * "stuffed" (SOUND_MIDI = on). Default backend is the midi: sink. */
        if (g_config.sound_midi_enabled) {
            const char *spec = g_config.sound_midi_backend_spec
                             ? g_config.sound_midi_backend_spec : "midi:";
            serial_backend_t *mb = spec_is_off(spec) ? NULL : io_pick_backend(spec);
            if (mb) sound_midi_init(g_config.sound_midi_port, mb,
                                    g_config.sound_midi_baud);
            else fprintf(stderr,
                    "sound-midi: backend spec '%s' failed; MIDI UART not installed\n",
                    spec);
        }
    } else log_status("sound: disabled by config\n");
}
