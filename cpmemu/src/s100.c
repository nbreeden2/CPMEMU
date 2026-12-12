#include "s100.h"
#include "memory.h"
#include "bpio.h"

#include <stdio.h>
#include <string.h>

#define MAX_CARDS 16

/* Per-port list of every card that decodes the port. A real S-100 bus
 * lets several boards answer one address: every selected board sees an
 * OUT, and an IN returns the wire-AND of everything driving the data
 * lines (low wins; idle lines are pulled up to FF). Almost every port
 * has zero or one owner, so the dispatch keeps a direct path for that
 * case and only loops on a shared port.
 *
 * `group` names a share-by-design group (e.g. "cromemco-bank" for the
 * Cromemco bank-select port 40h, which every banked memory board and the
 * 48KTP listen to). A port whose owners all carry the same non-NULL
 * group is expected to be shared; any other multi-owner port is reported
 * by s100_check_overlaps() as a configuration overlap. */
typedef struct {
    s100_card_t *card;
    const char  *group;
} port_owner_t;

static port_owner_t port_owners[256][S100_MAX_SHARE];
static uint8_t      port_nowners[256];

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
    memset(port_owners, 0, sizeof port_owners);
    memset(port_nowners, 0, sizeof port_nowners);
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
    s100_register_shared(card, ports, nports, mem_base, mem_size, NULL);
}

void s100_register_shared(s100_card_t *card,
                          const uint8_t *ports, int nports,
                          uint16_t mem_base, uint16_t mem_size,
                          const char *group) {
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

    /* Claim ports. A card is listed once per port even if it registers
     * that port again (the SIO-2 driver shares one card_t across its
     * instances and demuxes by port); a later registration with a group
     * updates the group. Further cards on the same port join the list. */
    for (int i = 0; i < nports; i++) {
        uint8_t p = ports[i];
        int k, n = port_nowners[p];
        for (k = 0; k < n; k++) {
            if (port_owners[p][k].card == card) {
                if (group) port_owners[p][k].group = group;
                break;
            }
        }
        if (k < n) continue;
        if (n >= S100_MAX_SHARE) {
            fprintf(stderr, "bus: port %02X has more than %d cards - '%s' "
                            "not attached\n", p, S100_MAX_SHARE,
                    card->name ? card->name : "(unnamed)");
            continue;
        }
        port_owners[p][n].card  = card;
        port_owners[p][n].group = group;
        port_nowners[p] = (uint8_t)(n + 1);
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
    /* Unmapped ports float high (0xFF). A shared port returns the
     * wire-AND of every decoding card: each card's port_in runs (read
     * side effects happen on every board, as on the real bus) and low
     * bits win. A card with no port_in leaves the bus at 0xFF. */
    int n = port_nowners[port];
    uint8_t v = 0xFF;
    if (n == 1) {
        s100_card_t *c = port_owners[port][0].card;
        if (c->port_in) v = c->port_in(port);
    } else {
        for (int k = 0; k < n; k++) {
            s100_card_t *c = port_owners[port][k].card;
            if (c->port_in) v &= c->port_in(port);
        }
    }
    g_port_last_read[port] = (uint16_t)(0x100u | v);
    return v;
}

void s100_port_out(uint8_t port, uint8_t val) {
    g_port_last_write[port] = (uint16_t)(0x100u | val);
    /* Every card that decodes the port sees the write strobe. Writes
     * to unmapped ports are silently dropped. */
    int n = port_nowners[port];
    for (int k = 0; k < n; k++) {
        s100_card_t *c = port_owners[port][k].card;
        if (c->port_out) c->port_out(port, val);
    }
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

const char *s100_card_label(const s100_card_t *c) {
    const char *s = (c && c->label) ? c->label() : NULL;
    if (s && *s) return s;
    return (c && c->name) ? c->name : "(unnamed)";
}

const s100_card_t *s100_card_at(int idx) {
    if (idx < 0 || idx >= all_count) return NULL;
    return all_cards[idx];
}

int s100_port_owner_count(uint8_t port) {
    return port_nowners[port];
}

int s100_port_owner_at(uint8_t port, int k) {
    if (k < 0 || k >= port_nowners[port]) return -1;
    s100_card_t *c = port_owners[port][k].card;
    for (int i = 0; i < all_count; i++) {
        if (all_cards[i] == c) return i;
    }
    return -1;     /* unreachable: every claimed port's owner is in all_cards */
}

int s100_port_owned_by(uint8_t port, int idx) {
    for (int k = 0; k < port_nowners[port]; k++) {
        if (s100_port_owner_at(port, k) == idx) return 1;
    }
    return 0;
}

int s100_port_shared_by_design(uint8_t port) {
    int n = port_nowners[port];
    if (n < 2) return 0;
    const char *g = port_owners[port][0].group;
    if (!g) return 0;
    for (int k = 1; k < n; k++) {
        const char *gk = port_owners[port][k].group;
        if (!gk || strcmp(gk, g) != 0) return 0;
    }
    return 1;
}

/* Same owner set (order-insensitive) on two ports? Used to collapse a
 * run of overlapping ports into one warning line. */
static int same_owners(uint8_t a, uint8_t b) {
    if (port_nowners[a] != port_nowners[b]) return 0;
    for (int i = 0; i < port_nowners[a]; i++) {
        int found = 0;
        for (int j = 0; j < port_nowners[b]; j++) {
            if (port_owners[a][i].card == port_owners[b][j].card) {
                found = 1; break;
            }
        }
        if (!found) return 0;
    }
    return 1;
}

int s100_check_overlaps(void) {
    int warned = 0;
    int p = 0;
    while (p < 256) {
        if (port_nowners[p] < 2 || s100_port_shared_by_design((uint8_t)p)) {
            p++;
            continue;
        }
        int end = p;
        while (end + 1 < 256 && port_nowners[end + 1] >= 2 &&
               !s100_port_shared_by_design((uint8_t)(end + 1)) &&
               same_owners((uint8_t)p, (uint8_t)(end + 1))) {
            end++;
        }
        if (end == p) fprintf(stderr, "bus: port %02X decoded by", p);
        else          fprintf(stderr, "bus: ports %02X-%02X decoded by", p, end);
        for (int k = 0; k < port_nowners[p]; k++) {
            const s100_card_t *c = port_owners[p][k].card;
            fprintf(stderr, "%s %s", k == 0 ? "" :
                    (k == port_nowners[p] - 1 ? " and" : ","),
                    c->name ? c->name : "(unnamed)");
        }
        fprintf(stderr, " (reads wire-AND, writes reach every card)\n");
        warned++;
        p = end + 1;
    }
    return warned;
}

void s100_mem_write_notify(uint16_t addr, uint8_t val) {
    for (int i = 0; i < watch_count; i++) {
        watch_entry_t *w = &watch_entries[i];
        if ((uint32_t)addr >= w->base && (uint32_t)addr < w->end) {
            w->card->mem_write(addr, val);
        }
    }
}
