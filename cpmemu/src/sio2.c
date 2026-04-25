#include "sio2.h"
#include "s100.h"

#include <stdio.h>

/* SIO-2 card: two 8251 USART channels per instance, up to two
 * instances per system (the typical Cromemco/IMSAI dual-board
 * layout — one card at port base 0x02, a second at 0x22).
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

#define MAX_SIO2_CARDS 2
#define CONTROL_PORT_OFFSET 6     /* base+6 = card-level control */

typedef struct {
    serial_backend_t *backend;
    uint8_t           pending_rx;
    int               has_pending;
    uint8_t           last_control;   /* per-channel control, diagnostic only */
} sio2_channel_t;

typedef struct {
    int             active;
    uint8_t         port_base;
    sio2_channel_t  chA;
    sio2_channel_t  chB;
    uint8_t         last_card_control;  /* base+6 writes; diagnostic only */
} sio2_instance_t;

static sio2_instance_t cards[MAX_SIO2_CARDS];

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
    /* TxRDY (bit 0) and TxEMPTY (bit 2) always set — backend has no
     * concept of a partially-full TX FIFO. RxRDY (bit 1) reflects
     * the holding register. */
    uint8_t s = 0x01 | 0x04;
    if (ch->has_pending) s |= 0x02;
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

static s100_card_t sio2_card = {
    .name     = "SIO-2",
    .port_in  = sio2_port_in,
    .port_out = sio2_port_out,
    .reset    = sio2_reset,
    .shutdown = sio2_shutdown,
    .tick     = sio2_tick,
};

/* ----- Public init -------------------------------------------------- */

void sio2_init(uint8_t port_base,
               serial_backend_t *cha,
               serial_backend_t *chb) {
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

    s->active            = 1;
    s->port_base         = port_base;
    s->chA.backend       = cha;
    s->chA.pending_rx    = 0;
    s->chA.has_pending   = 0;
    s->chB.backend       = chb;
    s->chB.pending_rx    = 0;
    s->chB.has_pending   = 0;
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

    fprintf(stderr, "sio-2 @ %02X: chA=%s chB=%s (control %02X)\n",
            port_base,
            cha ? cha->name : "(none)",
            chb ? chb->name : "(none)",
            port_base + CONTROL_PORT_OFFSET);
}
