#include "sound_midi.h"
#include "s100.h"
#include "config.h"

#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

/* On-board MIDI port of the sound card: a single Motorola 6850 ACIA -
 * the same UART period MIDI interfaces used (e.g. the Atari ST's 68B50).
 * One instance, modeled on sio88.c's 6850 channel but single-channel and
 * TX-only (MIDI OUT). RX (MIDI IN) is a future addition.
 *
 * 6850 register layout (RS = address bit 0):
 *   even offset (RS=0): read = Status Register, write = Control Register
 *   odd  offset (RS=1): read = Receive Data,    write = Transmit Data
 * Status bits: 0 = RDRF (rx full), 1 = TDRE (tx empty/ready). */

static struct {
    int               active;
    uint8_t           port_base;
    serial_backend_t *backend;
    uint8_t           last_control;     /* diagnostic; we act on none of it */
    int               baud;             /* >0 = TDRE throttle (MIDI 31250) */
    LONGLONG          tx_interval;
    LONGLONG          tx_ready_at;
} card;

static LONGLONG qpf_ticks_per_sec = 0;

static LONGLONG qpc_now(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}

static uint8_t status_in(void) {
    /* TX-only: RDRF (bit 0) never set (no MIDI IN yet). TDRE (bit 1)
     * high unless a baud throttle is active inside the post-TX window -
     * exactly the sio88.c 6850 model. */
    uint8_t s = 0x00;
    if (card.baud == 0 || qpc_now() >= card.tx_ready_at) s |= 0x02;
    return s;
}

static void data_out(uint8_t v) {
    if (card.backend) card.backend->tx(card.backend, v);
    if (card.baud > 0) {
        LONGLONG now = qpc_now();
        LONGLONG base = (now > card.tx_ready_at) ? now : card.tx_ready_at;
        card.tx_ready_at = base + card.tx_interval;
    }
}

static uint8_t sm_port_in(uint8_t port) {
    if (!card.active) return 0xFF;
    uint8_t off = (uint8_t)(port - card.port_base);
    if ((off & 1) == 0) return status_in();   /* RS=0: status */
    return 0;                                  /* RS=1: data - no MIDI IN yet */
}

static void sm_port_out(uint8_t port, uint8_t val) {
    if (!card.active) return;
    uint8_t off = (uint8_t)(port - card.port_base);
    if ((off & 1) == 0) {
        /* 6850 control register. We accept the standard MIDI init
         * sequence (master reset 0x03, then a divide/format byte like
         * 0x15) but act on none of it - MIDI's clock lives on the wire,
         * not here. Storing it keeps a driver's read-back sane. */
        card.last_control = val;
    } else {
        data_out(val);
    }
}

static void sm_tick(void) {
    if (card.active && card.backend && card.backend->tick)
        card.backend->tick(card.backend);
}

static void sm_reset(void) {
    if (card.active && card.backend && card.backend->reset)
        card.backend->reset(card.backend);
}

static void sm_shutdown(void) {
    if (card.active && card.backend && card.backend->shutdown)
        card.backend->shutdown(card.backend);
}

static const char *sm_status(void) {
    static char buf[80];
    if (!card.active) return "[not installed]";
    snprintf(buf, sizeof buf, "[6850 MIDI @ %02X -> %s]",
             card.port_base, card.backend ? card.backend->name : "(none)");
    return buf;
}

static s100_card_t sound_midi_card = {
    .name     = "cpmemu SOUND MIDI UART",
    .port_in  = sm_port_in,
    .port_out = sm_port_out,
    .reset    = sm_reset,
    .shutdown = sm_shutdown,
    .tick     = sm_tick,
    .status   = sm_status,
    /* serialize / deserialize: NULL - TX-only, no persistent state. */
};

void sound_midi_init(uint8_t port_base, serial_backend_t *backend, int baud) {
    if (qpf_ticks_per_sec == 0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        qpf_ticks_per_sec = f.QuadPart;
    }

    card.active       = 1;
    card.port_base    = port_base;
    card.backend      = backend;
    card.last_control = 0;
    card.baud         = (baud > 0) ? baud : 0;
    card.tx_interval  = (baud > 0) ? (qpf_ticks_per_sec * 10 / baud) : 0;
    card.tx_ready_at  = 0;

    uint8_t ports[2] = { port_base, (uint8_t)(port_base + 1) };
    s100_register(&sound_midi_card, ports, sizeof ports, 0, 0);

    if (baud > 0)
        log_status("sound-midi @ %02X: 6850 MIDI UART -> %s [%d baud]\n",
                port_base, backend ? backend->name : "(none)", baud);
    else
        log_status("sound-midi @ %02X: 6850 MIDI UART -> %s [unthrottled]\n",
                port_base, backend ? backend->name : "(none)");
}
