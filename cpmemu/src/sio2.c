#include "sio2.h"
#include "s100.h"
#include "config.h"

#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

/* SIO-2 card: two 8251 USART channels per instance, up to four
 * instances per system (SIO2..SIO2D). Each sits in its jumpered
 * 16-port block; `port_base` here is the first 8251 port, block + 2
 * (SIO2 = 0x02, SIO2B = 0x22 by default).
 *
 * Each channel buffers one received byte in `pending_rx` (RxRDY in
 * the status byte reflects whether that byte is valid). The buffer
 * is filled lazily — on every status read, if no byte is buffered
 * and the backend has one ready, we pull it. CP/M software's typical
 * pattern is "poll status until RxRDY, then read data" — that works
 * cleanly with this lazy model and never blocks the CPU.
 *
 * Port dispatch shares one s100_card_t across all instances; the
 * handler finds its instance by port range (the port_base value
 * stored on each instance). s100_register's all_cards dedup means
 * registering the shared card_t once per instance still only fires
 * tick/reset/shutdown once per batch. */

#define MAX_SIO2_CARDS 4          /* = CFG_UART_INSTANCES (SIO2..SIO2D) */
#define CONTROL_PORT_OFFSET 6     /* base+6 = card-level control */

typedef struct {
    serial_backend_t *backend;
    uint8_t           pending_rx;
    int               has_pending;
    uint8_t           last_control;   /* per-channel control, diagnostic only */
    /* Optional TxRDY throttle. baud=0 ⇒ disabled. When enabled,
     * tx_ready_at holds the QPC tick at which TxRDY clears back to 1
     * after the most recent transmitted byte; channel_status returns
     * TxRDY=0 until QPC reaches that point. tx_interval is precomputed
     * to "QPC ticks per character at 10 bits per char". */
    int               baud;
    LONGLONG          tx_interval;    /* ticks per byte, 0 if baud=0 */
    LONGLONG          tx_ready_at;    /* tick at which TxRDY returns */
} sio2_channel_t;

typedef struct {
    int             active;
    uint8_t         port_base;
    sio2_channel_t  chA;
    sio2_channel_t  chB;
    uint8_t         last_card_control;  /* base+6 writes; diagnostic only */
} sio2_instance_t;

static sio2_instance_t cards[MAX_SIO2_CARDS];

/* QueryPerformanceCounter ticks per second, latched on first init.
 * Single value across all channels — QPC is system-wide on Win32. */
static LONGLONG qpf_ticks_per_sec = 0;

static LONGLONG qpc_now(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}

/* ----- Channel-level helpers ---------------------------------------- */

static void refresh_rx(sio2_channel_t *ch) {
    if (ch->has_pending) return;
    if (!ch->backend) return;
    if (ch->backend->rx_ready(ch->backend)) {
        ch->pending_rx  = ch->backend->rx(ch->backend);
        ch->has_pending = 1;
    }
}

static uint8_t channel_status(sio2_channel_t *ch) {
    refresh_rx(ch);
    /* RxRDY (bit 1) reflects the holding register. TxRDY/TxEMPTY are
     * normally pinned high (the backend has no partially-full FIFO).
     * If the channel has a baud throttle, TxRDY/TxEMPTY clear for one
     * character-time after each byte goes out, so the 8080's polling
     * loop blocks at a real-serial-line cadence. */
    uint8_t s = 0x00;
    if (ch->has_pending) s |= 0x02;
    if (ch->baud == 0 || qpc_now() >= ch->tx_ready_at) {
        s |= 0x01 | 0x04;
    }
    /* DSR (bit 7) reflects the backend's carrier signal when one is
     * exposed. NULL get_carrier ⇒ bit stays 0 (current behavior for
     * cmd:, tcp:, file:, com:); only the modem backend asserts it. */
    if (ch->backend && ch->backend->get_carrier &&
        ch->backend->get_carrier(ch->backend)) {
        s |= 0x80;
    }
    return s;
}

static uint8_t channel_data_in(sio2_channel_t *ch) {
    refresh_rx(ch);
    if (!ch->has_pending) return 0;
    uint8_t b = ch->pending_rx;
    ch->has_pending = 0;
    return b;
}

static void channel_data_out(sio2_channel_t *ch, uint8_t v) {
    if (ch->backend) ch->backend->tx(ch->backend, v);
    if (ch->baud > 0) {
        /* Schedule TxRDY-clear for one character-time. Use
         * max(now, tx_ready_at) so back-to-back bursts accumulate the
         * delay correctly: if the previous byte's window hasn't
         * elapsed, this byte's window starts where the last ended,
         * not where now is. That matches a real UART's serializer
         * draining one char at a time. */
        LONGLONG now = qpc_now();
        LONGLONG base = (now > ch->tx_ready_at) ? now : ch->tx_ready_at;
        ch->tx_ready_at = base + ch->tx_interval;
    }
}

/* ----- Instance lookup ----------------------------------------------- */

/* Returns the instance owning `port` (channel ports base..base+3 or
 * the card control port base+6), or NULL if no instance claims it. */
static sio2_instance_t *find_instance(uint8_t port) {
    for (int i = 0; i < MAX_SIO2_CARDS; i++) {
        sio2_instance_t *s = &cards[i];
        if (!s->active) continue;
        if (port < s->port_base) continue;
        uint8_t off = (uint8_t)(port - s->port_base);
        if (off <= 3 || off == CONTROL_PORT_OFFSET) return s;
    }
    return NULL;
}

/* ----- s100 card callbacks ------------------------------------------ */

static uint8_t sio2_port_in(uint8_t port) {
    sio2_instance_t *s = find_instance(port);
    if (!s) return 0xFF;
    uint8_t off = (uint8_t)(port - s->port_base);
    if (off == CONTROL_PORT_OFFSET) return 0;     /* card control read */
    sio2_channel_t *ch = (off >= 2) ? &s->chB : &s->chA;
    /* 8251 convention: A0=0 (even off) → data, A0=1 (odd off) → status. */
    if ((off & 1) == 0) return channel_data_in(ch);
    return channel_status(ch);
}

static void sio2_port_out(uint8_t port, uint8_t val) {
    sio2_instance_t *s = find_instance(port);
    if (!s) return;
    uint8_t off = (uint8_t)(port - s->port_base);
    if (off == CONTROL_PORT_OFFSET) {
        /* Card-level control. BIOS init writes carrier-detect bits
         * here; we don't act on them but stash for diagnostics. */
        s->last_card_control = val;
        return;
    }
    sio2_channel_t *ch = (off >= 2) ? &s->chB : &s->chA;
    if ((off & 1) == 0) {
        channel_data_out(ch, val);
    } else {
        /* Per-channel control word (8251 mode/command). The 8251 has
         * an init state machine — first write after reset is the
         * mode word, then command words. We don't need to track it:
         * software just polls status and reads/writes data. */
        ch->last_control = val;
    }
}

static void sio2_tick(void) {
    for (int i = 0; i < MAX_SIO2_CARDS; i++) {
        sio2_instance_t *s = &cards[i];
        if (!s->active) continue;
        if (s->chA.backend && s->chA.backend->tick) s->chA.backend->tick(s->chA.backend);
        if (s->chB.backend && s->chB.backend->tick) s->chB.backend->tick(s->chB.backend);
    }
}

static void sio2_shutdown(void) {
    for (int i = 0; i < MAX_SIO2_CARDS; i++) {
        sio2_instance_t *s = &cards[i];
        if (!s->active) continue;
        if (s->chA.backend && s->chA.backend->shutdown) s->chA.backend->shutdown(s->chA.backend);
        if (s->chB.backend && s->chB.backend->shutdown) s->chB.backend->shutdown(s->chB.backend);
    }
}

static void sio2_reset(void) {
    /* Drop buffered RX bytes — a real 8251 reset clears its receiver.
     * Backend-level state (TCP socket, COM handle) is deliberately
     * left alone: a CPU reset shouldn't drop the user's PuTTY
     * connection. */
    for (int i = 0; i < MAX_SIO2_CARDS; i++) {
        sio2_instance_t *s = &cards[i];
        if (!s->active) continue;
        s->chA.has_pending = 0;
        s->chB.has_pending = 0;
        if (s->chA.backend && s->chA.backend->reset) s->chA.backend->reset(s->chA.backend);
        if (s->chB.backend && s->chB.backend->reset) s->chB.backend->reset(s->chB.backend);
    }
}

/* Snapshot: per-active-card, per-channel RX-holding-register state
 * (pending_rx + has_pending) plus the diagnostic-only last_control
 * bytes. Backend connection state and the baud throttle's tx_ready_at
 * QPC tick are NOT saved - they're host-time-relative or rebound on
 * the next tick. On restore, only cards currently active here pick
 * up state from the corresponding snapshot slot; cards that were
 * active in the snapshot but aren't here are silently dropped. */
/* Version 1 = two fixed slots; version 2 = a slot-count byte, then that
 * many slots (four cards since PROFILE_EDITOR Phase 3). */
#define SIO2_SNAPSHOT_VERSION 2

static void sio2_serialize(FILE *f) {
    fputc(SIO2_SNAPSHOT_VERSION & 0xFF, f);
    fputc((SIO2_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(MAX_SIO2_CARDS, f);
    for (int i = 0; i < MAX_SIO2_CARDS; i++) {
        sio2_instance_t *s = &cards[i];
        fputc(s->active ? 1 : 0, f);
        fputc(s->port_base, f);
        fputc(s->last_card_control, f);
        fputc(s->chA.has_pending ? 1 : 0, f);
        fputc(s->chA.pending_rx, f);
        fputc(s->chA.last_control, f);
        fputc(s->chB.has_pending ? 1 : 0, f);
        fputc(s->chB.pending_rx, f);
        fputc(s->chB.last_control, f);
    }
}

static void sio2_deserialize(FILE *f) {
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
            "sio-2: snapshot version %d unsupported; state unchanged\n",
            version);
        return;
    }
    for (int i = 0; i < slots; i++) {
        int act = fgetc(f);
        int pb  = fgetc(f);
        int cc  = fgetc(f);
        int aP  = fgetc(f);
        int aRx = fgetc(f);
        int aLC = fgetc(f);
        int bP  = fgetc(f);
        int bRx = fgetc(f);
        int bLC = fgetc(f);
        if (bLC < 0) return;
        if (i >= MAX_SIO2_CARDS) continue;     /* more slots than we have */
        sio2_instance_t *s = &cards[i];
        /* Only apply if the card slot is active under the current
         * config; otherwise the snapshot may not match this profile. */
        if (s->active && act && s->port_base == (uint8_t)pb) {
            s->last_card_control = (uint8_t)cc;
            s->chA.has_pending   = aP ? 1 : 0;
            s->chA.pending_rx    = (uint8_t)aRx;
            s->chA.last_control  = (uint8_t)aLC;
            s->chB.has_pending   = bP ? 1 : 0;
            s->chB.pending_rx    = (uint8_t)bRx;
            s->chB.last_control  = (uint8_t)bLC;
            s->chA.tx_ready_at   = 0;
            s->chB.tx_ready_at   = 0;
        }
    }
}

static s100_card_t sio2_card = {
    .name        = "IMSAI SIO-2",
    .port_in     = sio2_port_in,
    .port_out    = sio2_port_out,
    .reset       = sio2_reset,
    .shutdown    = sio2_shutdown,
    .tick        = sio2_tick,
    .serialize   = sio2_serialize,
    .deserialize = sio2_deserialize,
};

/* ----- Public init -------------------------------------------------- */

void sio2_init(uint8_t port_base,
               serial_backend_t *cha,
               serial_backend_t *chb,
               int               baud_a,
               int               baud_b) {
    /* Find an empty slot. */
    sio2_instance_t *s = NULL;
    for (int i = 0; i < MAX_SIO2_CARDS; i++) {
        if (!cards[i].active) { s = &cards[i]; break; }
    }
    if (!s) {
        fprintf(stderr, "sio-2: too many cards (max %d), ignoring base=%02X\n",
                MAX_SIO2_CARDS, port_base);
        return;
    }

    /* Latch QPC frequency once. Required for the throttle math; cheap
     * enough to call every init (Windows caches the result internally). */
    if (qpf_ticks_per_sec == 0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        qpf_ticks_per_sec = f.QuadPart;
    }

    s->active            = 1;
    s->port_base         = port_base;
    s->chA.backend       = cha;
    s->chA.pending_rx    = 0;
    s->chA.has_pending   = 0;
    s->chA.baud          = (baud_a > 0) ? baud_a : 0;
    s->chA.tx_interval   = (baud_a > 0) ? (qpf_ticks_per_sec * 10 / baud_a) : 0;
    s->chA.tx_ready_at   = 0;
    s->chB.backend       = chb;
    s->chB.pending_rx    = 0;
    s->chB.has_pending   = 0;
    s->chB.baud          = (baud_b > 0) ? baud_b : 0;
    s->chB.tx_interval   = (baud_b > 0) ? (qpf_ticks_per_sec * 10 / baud_b) : 0;
    s->chB.tx_ready_at   = 0;
    s->last_card_control = 0;

    /* Claim five ports: four channel ports + the card-level control
     * at base+6. The s100 layer dedups all_cards so registering the
     * same sio2_card across multiple sio2_init calls still ticks
     * the card just once per batch. */
    uint8_t ports[5] = {
        port_base, port_base + 1, port_base + 2, port_base + 3,
        port_base + CONTROL_PORT_OFFSET
    };
    s100_register(&sio2_card, ports, sizeof ports, 0, 0);

    log_status("sio-2 @ %02X: chA=%s%s chB=%s%s (control %02X)\n",
            port_base,
            cha ? cha->name : "(none)",
            (baud_a > 0) ? " [baud-throttled]" : "",
            chb ? chb->name : "(none)",
            (baud_b > 0) ? " [baud-throttled]" : "",
            port_base + CONTROL_PORT_OFFSET);
    if (baud_a > 0)
        log_status("sio-2 @ %02X chA: TxRDY throttle = %d baud\n",
                port_base, baud_a);
    if (baud_b > 0)
        log_status("sio-2 @ %02X chB: TxRDY throttle = %d baud\n",
                port_base, baud_b);
}
