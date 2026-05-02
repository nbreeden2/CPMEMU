#include "s100.h"
#include "memory.h"
#include "bpio.h"

#include <string.h>

#define MAX_CARDS 16

/* Per-port owning card; NULL means the port is unmapped. */
static s100_card_t *port_cards[256];

/* List of every registered card, in registration order. */
static s100_card_t *all_cards[MAX_CARDS];
static int          all_count = 0;

/* Watchers: cards that registered a memory range. Each entry carries
 * the range so the slow-path mem_write notify can filter. */
typedef struct {
    s100_card_t *card;
    uint32_t     base;   /* inclusive, 0..0xFFFF */
    uint32_t     end;    /* exclusive, 1..0x10000 */
} watch_entry_t;

static watch_entry_t watch_entries[MAX_CARDS];
static int           watch_count = 0;

/* Per-address bit: 1 = at least one card watches this address. mem_write
 * ANDs this with its inline check; the slow path only runs for watched
 * addresses, so idle cards are free. */
uint8_t g_watch_bits[0x10000 / 8];

/* Per-port last-byte log, updated on every s100_port_in / _out.
 * Bit 8 = touched flag, bits 0..7 = last value read or written.
 * A zero entry means "never touched since clear"; bit 8 set with
 * bits 0..7 == 0 means "last value was 0x00". Survives RESET —
 * only zeroed by s100_init at startup or s100_port_log_clear
 * driven by MON> PORTS C. */
static uint16_t g_port_last_read [256];
static uint16_t g_port_last_write[256];

void s100_init(void) {
    memset(port_cards, 0, sizeof port_cards);
    memset(all_cards, 0, sizeof all_cards);
    memset(watch_entries, 0, sizeof watch_entries);
    memset(g_watch_bits, 0, sizeof g_watch_bits);
    memset(g_port_last_read,  0, sizeof g_port_last_read);
    memset(g_port_last_write, 0, sizeof g_port_last_write);
    all_count   = 0;
    watch_count = 0;
    bpio_init();
}

void s100_register(s100_card_t *card,
                   const uint8_t *ports, int nports,
                   uint16_t mem_base, uint16_t mem_size) {
    if (!card) return;

    /* Add to the broadcast list (tick/reset/shutdown). De-dup so a
     * card that claims multiple disjoint port sets across several
     * s100_register calls (e.g. two SIO-2 instances sharing one
     * card_t with port-range demux) only fires its lifecycle hooks
     * once per call. */
    int already = 0;
    for (int i = 0; i < all_count; i++) {
        if (all_cards[i] == card) { already = 1; break; }
    }
    if (!already && all_count < MAX_CARDS) {
        all_cards[all_count++] = card;
    }

    /* Claim ports. Last registration for a given port wins, which
     * lets tests or optional cards override defaults. */
    for (int i = 0; i < nports; i++) {
        port_cards[ports[i]] = card;
    }

    /* Set watch bits for the claimed memory range and record the card
     * for later dispatch. */
    if (mem_size > 0 && card->mem_write) {
        uint32_t end = (uint32_t)mem_base + mem_size;
        if (end > 0x10000) end = 0x10000;
        for (uint32_t a = mem_base; a < end; a++) {
            g_watch_bits[a >> 3] |= (uint8_t)(1u << (a & 7));
        }
        if (watch_count < MAX_CARDS) {
            watch_entries[watch_count].card = card;
            watch_entries[watch_count].base = mem_base;
            watch_entries[watch_count].end  = end;
            watch_count++;
        }
    }
}

void s100_reset_all(void) {
    for (int i = 0; i < all_count; i++) {
        if (all_cards[i]->reset) all_cards[i]->reset();
    }
}

void s100_shutdown_all(void) {
    for (int i = 0; i < all_count; i++) {
        if (all_cards[i]->shutdown) all_cards[i]->shutdown();
    }
}

void s100_tick_all(void) {
    for (int i = 0; i < all_count; i++) {
        if (all_cards[i]->tick) all_cards[i]->tick();
    }
}

uint8_t s100_port_in(uint8_t port) {
    s100_card_t *c = port_cards[port];
    uint8_t v = (c && c->port_in) ? c->port_in(port) : 0xFF;
    g_port_last_read[port] = (uint16_t)(0x100u | v);
    return v;          /* unmapped ports float high (0xFF) */
}

void s100_port_out(uint8_t port, uint8_t val) {
    g_port_last_write[port] = (uint16_t)(0x100u | val);
    s100_card_t *c = port_cards[port];
    if (c && c->port_out) c->port_out(port, val);
    /* writes to unmapped ports are silently dropped */
}

uint16_t s100_port_last_read (uint8_t port) { return g_port_last_read [port]; }
uint16_t s100_port_last_write(uint8_t port) { return g_port_last_write[port]; }

void s100_port_log_clear(void) {
    memset(g_port_last_read,  0, sizeof g_port_last_read);
    memset(g_port_last_write, 0, sizeof g_port_last_write);
}

int s100_card_count(void) {
    return all_count;
}

const s100_card_t *s100_card_at(int idx) {
    if (idx < 0 || idx >= all_count) return NULL;
    return all_cards[idx];
}

int s100_port_owner(uint8_t port) {
    s100_card_t *c = port_cards[port];
    if (!c) return -1;
    for (int i = 0; i < all_count; i++) {
        if (all_cards[i] == c) return i;
    }
    return -1;     /* unreachable: every claimed port's owner is in all_cards */
}

void s100_mem_write_notify(uint16_t addr, uint8_t val) {
    for (int i = 0; i < watch_count; i++) {
        watch_entry_t *w = &watch_entries[i];
        if ((uint32_t)addr >= w->base && (uint32_t)addr < w->end) {
            w->card->mem_write(addr, val);
        }
    }
}
