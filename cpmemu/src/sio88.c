#include "sio88.h"
#include "s100.h"
#include "config.h"

#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

/* 88-2SIO card: two 6850 ACIA channels per instance, up to four
 * instances per system (SIO88..SIO88D), each at a jumpered 4-port base. Same lazy-RX model as sio2.c — see comments
 * there. The differences from sio2 are exactly two: the bit layout
 * of the status byte (RDRF/TDRE swapped from the 8251) and the
 * data/status port address order (6850: status low, data high;
 * 8251: data low, status high). The 6850 has no card-level control
 * port — all configuration lives in the per-channel control bits. */

#define MAX_SIO88_CARDS 4         /* = CFG_UART_INSTANCES (SIO88..SIO88D) */

typedef struct {
    serial_backend_t *backend;
    uint8_t           pending_rx;
    int               has_pending;
    uint8_t           last_control;
    /* See sio2.c for the throttle model — same code, different bit
     * (TDRE = 0x02 here vs TxRDY = 0x01 on the 8251). */
    int               baud;
    LONGLONG          tx_interval;
    LONGLONG          tx_ready_at;
} sio88_channel_t;

typedef struct {
    int              active;
    uint8_t          port_base;
    sio88_channel_t  chA;
    sio88_channel_t  chB;
} sio88_instance_t;

static sio88_instance_t cards[MAX_SIO88_CARDS];

static LONGLONG qpf_ticks_per_sec = 0;

static LONGLONG qpc_now(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}

static void refresh_rx(sio88_channel_t *ch) {
    if (ch->has_pending) return;
    if (!ch->backend) return;
    if (ch->backend->rx_ready(ch->backend)) {
        ch->pending_rx  = ch->backend->rx(ch->backend);
        ch->has_pending = 1;
    }
}

static uint8_t channel_status(sio88_channel_t *ch) {
    refresh_rx(ch);
    /* 6850: RDRF=bit 0, TDRE=bit 1. TDRE pinned high unless a baud
     * throttle is active and we're inside the post-TX character window. */
    uint8_t s = 0x00;
    if (ch->has_pending) s |= 0x01;
    if (ch->baud == 0 || qpc_now() >= ch->tx_ready_at) s |= 0x02;
    /* DCD (bit 2) on the 6850 is active LOW: bit set ⇒ carrier lost.
     * We leave it clear ("carrier present") unless the backend exposes
     * get_carrier and reports no carrier — preserves current behavior
     * for non-modem backends, which never had a way to signal loss. */
    if (ch->backend && ch->backend->get_carrier &&
        !ch->backend->get_carrier(ch->backend)) {
        s |= 0x04;
    }
    return s;
}

static uint8_t channel_data_in(sio88_channel_t *ch) {
    refresh_rx(ch);
    if (!ch->has_pending) return 0;
    uint8_t b = ch->pending_rx;
    ch->has_pending = 0;
    return b;
}

static void channel_data_out(sio88_channel_t *ch, uint8_t v) {
    if (ch->backend) ch->backend->tx(ch->backend, v);
    if (ch->baud > 0) {
        LONGLONG now = qpc_now();
        LONGLONG base = (now > ch->tx_ready_at) ? now : ch->tx_ready_at;
        ch->tx_ready_at = base + ch->tx_interval;
    }
}

static sio88_instance_t *find_instance(uint8_t port) {
    for (int i = 0; i < MAX_SIO88_CARDS; i++) {
        sio88_instance_t *s = &cards[i];
        if (!s->active) continue;
        if (port < s->port_base) continue;
        uint8_t off = (uint8_t)(port - s->port_base);
        if (off <= 3) return s;
    }
    return NULL;
}

static uint8_t sio88_port_in(uint8_t port) {
    sio88_instance_t *s = find_instance(port);
    if (!s) return 0xFF;
    uint8_t off = (uint8_t)(port - s->port_base);
    sio88_channel_t *ch = (off >= 2) ? &s->chB : &s->chA;
    /* 6850 convention: RS=0 (even off) → control/status,
     * RS=1 (odd off) → data. */
    if ((off & 1) == 0) return channel_status(ch);
    return channel_data_in(ch);
}

static void sio88_port_out(uint8_t port, uint8_t val) {
    sio88_instance_t *s = find_instance(port);
    if (!s) return;
    uint8_t off = (uint8_t)(port - s->port_base);
    sio88_channel_t *ch = (off >= 2) ? &s->chB : &s->chA;
    if ((off & 1) == 0) {
        /* 6850 control: bits 0-1 clock divide, 2-4 framing,
         * 5-6 TX control, 7 RX interrupt enable. We don't act on
         * any of these; software setting an unsupported baud or
         * format won't cause an error, it just doesn't change
         * anything we can observe. */
        ch->last_control = val;
    } else {
        channel_data_out(ch, val);
    }
}

static void sio88_tick(void) {
    for (int i = 0; i < MAX_SIO88_CARDS; i++) {
        sio88_instance_t *s = &cards[i];
        if (!s->active) continue;
        if (s->chA.backend && s->chA.backend->tick) s->chA.backend->tick(s->chA.backend);
        if (s->chB.backend && s->chB.backend->tick) s->chB.backend->tick(s->chB.backend);
    }
}

static void sio88_shutdown(void) {
    for (int i = 0; i < MAX_SIO88_CARDS; i++) {
        sio88_instance_t *s = &cards[i];
        if (!s->active) continue;
        if (s->chA.backend && s->chA.backend->shutdown) s->chA.backend->shutdown(s->chA.backend);
        if (s->chB.backend && s->chB.backend->shutdown) s->chB.backend->shutdown(s->chB.backend);
    }
}

static void sio88_reset(void) {
    for (int i = 0; i < MAX_SIO88_CARDS; i++) {
        sio88_instance_t *s = &cards[i];
        if (!s->active) continue;
        s->chA.has_pending = 0;
        s->chB.has_pending = 0;
        if (s->chA.backend && s->chA.backend->reset) s->chA.backend->reset(s->chA.backend);
        if (s->chB.backend && s->chB.backend->reset) s->chB.backend->reset(s->chB.backend);
    }
}

/* Snapshot mirrors the SIO-2 approach: per-active-card, per-channel
 * RX-holding-register state + diagnostic last_control. Backend
 * connection state and the QPC-relative tx_ready_at are not saved. */
/* Version 1 = two fixed slots; version 2 = a slot-count byte, then that
 * many slots (four cards since PROFILE_EDITOR Phase 3). */
#define SIO88_SNAPSHOT_VERSION 2

static void sio88_serialize(FILE *f) {
    fputc(SIO88_SNAPSHOT_VERSION & 0xFF, f);
    fputc((SIO88_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(MAX_SIO88_CARDS, f);
    for (int i = 0; i < MAX_SIO88_CARDS; i++) {
        sio88_instance_t *s = &cards[i];
        fputc(s->active ? 1 : 0, f);
        fputc(s->port_base, f);
        fputc(s->chA.has_pending ? 1 : 0, f);
        fputc(s->chA.pending_rx, f);
        fputc(s->chA.last_control, f);
        fputc(s->chB.has_pending ? 1 : 0, f);
        fputc(s->chB.pending_rx, f);
        fputc(s->chB.last_control, f);
    }
}

static void sio88_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    int slots;
    if (version == 1) {
        slots = 2;
    } else if (version == 2) {
        slots = fgetc(f);
        if (slots < 0) return;
    } else {
        fprintf(stderr,
            "88-2sio: snapshot version %d unsupported; state unchanged\n",
            version);
        return;
    }
    for (int i = 0; i < slots; i++) {
        int act = fgetc(f);
        int pb  = fgetc(f);
        int aP  = fgetc(f);
        int aRx = fgetc(f);
        int aLC = fgetc(f);
        int bP  = fgetc(f);
        int bRx = fgetc(f);
        int bLC = fgetc(f);
        if (bLC < 0) return;
        if (i >= MAX_SIO88_CARDS) continue;    /* more slots than we have */
        sio88_instance_t *s = &cards[i];
        if (s->active && act && s->port_base == (uint8_t)pb) {
            s->chA.has_pending  = aP ? 1 : 0;
            s->chA.pending_rx   = (uint8_t)aRx;
            s->chA.last_control = (uint8_t)aLC;
            s->chB.has_pending  = bP ? 1 : 0;
            s->chB.pending_rx   = (uint8_t)bRx;
            s->chB.last_control = (uint8_t)bLC;
            s->chA.tx_ready_at  = 0;
            s->chB.tx_ready_at  = 0;
        }
    }
}

static s100_card_t sio88_card = {
    .name        = "Altair 88-2SIO",
    .port_in     = sio88_port_in,
    .port_out    = sio88_port_out,
    .reset       = sio88_reset,
    .shutdown    = sio88_shutdown,
    .tick        = sio88_tick,
    .serialize   = sio88_serialize,
    .deserialize = sio88_deserialize,
};

void sio88_init(uint8_t port_base,
                serial_backend_t *cha,
                serial_backend_t *chb,
                int               baud_a,
                int               baud_b) {
    sio88_instance_t *s = NULL;
    for (int i = 0; i < MAX_SIO88_CARDS; i++) {
        if (!cards[i].active) { s = &cards[i]; break; }
    }
    if (!s) {
        fprintf(stderr, "88-2sio: too many cards (max %d), ignoring base=%02X\n",
                MAX_SIO88_CARDS, port_base);
        return;
    }

    if (qpf_ticks_per_sec == 0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        qpf_ticks_per_sec = f.QuadPart;
    }

    s->active           = 1;
    s->port_base        = port_base;
    s->chA.backend      = cha;
    s->chA.pending_rx   = 0;
    s->chA.has_pending  = 0;
    s->chA.baud         = (baud_a > 0) ? baud_a : 0;
    s->chA.tx_interval  = (baud_a > 0) ? (qpf_ticks_per_sec * 10 / baud_a) : 0;
    s->chA.tx_ready_at  = 0;
    s->chB.backend      = chb;
    s->chB.pending_rx   = 0;
    s->chB.has_pending  = 0;
    s->chB.baud         = (baud_b > 0) ? baud_b : 0;
    s->chB.tx_interval  = (baud_b > 0) ? (qpf_ticks_per_sec * 10 / baud_b) : 0;
    s->chB.tx_ready_at  = 0;

    uint8_t ports[4] = {
        port_base, port_base + 1, port_base + 2, port_base + 3
    };
    s100_register(&sio88_card, ports, sizeof ports, 0, 0);

    log_status("88-2sio @ %02X: chA=%s%s chB=%s%s\n",
            port_base,
            cha ? cha->name : "(none)",
            (baud_a > 0) ? " [baud-throttled]" : "",
            chb ? chb->name : "(none)",
            (baud_b > 0) ? " [baud-throttled]" : "");
    if (baud_a > 0)
        log_status("88-2sio @ %02X chA: TDRE throttle = %d baud\n",
                port_base, baud_a);
    if (baud_b > 0)
        log_status("88-2sio @ %02X chB: TDRE throttle = %d baud\n",
                port_base, baud_b);
}
