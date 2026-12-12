#ifndef CPMEMU_S100_H
#define CPMEMU_S100_H

#include <stdint.h>
#include <stdio.h>

/* S-100 card registry.
 *
 * A "card" in this emulator is any device that wants to claim one or
 * more I/O ports and/or a range of memory addresses. Cards are
 * registered at startup via s100_register; after that the CPU's I/O
 * and memory paths dispatch to them automatically.
 *
 * Callbacks a card may supply (any may be NULL):
 *   reset      — called on system RESET (R command or power-on)
 *   shutdown   — called at emulator exit (after cpu stops)
 *   port_in    — read the named port. Required if any port claimed.
 *   port_out   — write the named port. Required if any port claimed.
 *   mem_write  — called when an address in the card's watched range is
 *                written. Required if mem_size > 0 at registration.
 *
 * Cards do not see memory READS — the CPU reads directly from g_mem,
 * matching real DMA behavior where the card pulls RAM at its own
 * clock. Cards that need to present their own read-only region
 * (e.g. a ROM card) should do so by loading their bytes into g_mem
 * and marking them via the ROM bitmap in memory.h.
 */
typedef struct s100_card {
    const char *name;
    void    (*reset)    (void);
    void    (*shutdown) (void);
    uint8_t (*port_in)  (uint8_t port);
    void    (*port_out) (uint8_t port, uint8_t val);
    void    (*mem_write)(uint16_t addr, uint8_t val);
    /* Periodic callback invoked from the main run loop. Called
     * roughly once per CPU batch (~1ms at typical speeds). Cards that
     * need their own pacing (DAZZLER's 30Hz frame emit, retry timers,
     * etc.) check wall time inside and decide whether to do work. Not
     * called while the monitor is active — the display stays static,
     * matching a paused CPU. */
    void    (*tick)     (void);
    /* Optional one-line status string for MON> CARDS to print after the
     * port list. Pointer must remain valid for the duration of the
     * call (typically a static const string). Return NULL or leave
     * the slot NULL to skip — most cards don't need this. */
    const char *(*status)(void);
    /* Optional snapshot hooks (MON> SAVE / RESTORE). serialize writes
     * the card's internal state to the file; deserialize reads it
     * back. Both NULL = the card has no state worth preserving.
     * Format is per-card; convention is to begin with a 2-byte
     * little-endian version word so each card can evolve its own
     * snapshot format without invalidating snapshots of unrelated
     * cards. Cards may return early on a version they don't know
     * (with a warning) rather than failing the whole restore. */
    void    (*serialize)  (FILE *f);
    void    (*deserialize)(FILE *f);
    /* Optional name for MON> CARDS when it should differ from `name`.
     * `name` stays fixed because SAVE files and the startup checks key
     * on it; label() can follow the configuration (the port FF card
     * reads "Sense switches" under an Altair panel). NULL = use name. */
    const char *(*label)(void);
} s100_card_t;

/* Prepare the registry. Called once at startup before any cards. */
void s100_init(void);

/* Most cards one I/O port may have (a real bus allows any number; four
 * covers every configuration we model). */
#define S100_MAX_SHARE 4

/* Register a card. ports is an array of port numbers claimed by this
 * card (may be NULL if nports==0). mem_base/mem_size describes a
 * memory range to watch for writes (may be 0/0 to opt out).
 *
 * Several cards may claim the same port, as on a real S-100 bus: an OUT
 * reaches every one, an IN returns the AND of their values (low wins,
 * an idle bus reads FF). */
void s100_register(s100_card_t *card,
                   const uint8_t *ports, int nports,
                   uint16_t mem_base, uint16_t mem_size);

/* As s100_register, but marks these ports as shared by design under
 * `group` (e.g. "cromemco-bank"). A port whose owners all carry the same
 * group is not reported as an overlap. */
void s100_register_shared(s100_card_t *card,
                          const uint8_t *ports, int nports,
                          uint16_t mem_base, uint16_t mem_size,
                          const char *group);

/* Warn on stderr about every port claimed by more than one card that is
 * not shared by design (one line per run of ports with the same owner
 * set). Call once after all cards register. Returns the warning count. */
int  s100_check_overlaps(void);

/* Broadcast reset / shutdown / tick to every registered card, in
 * registration order. */
void s100_reset_all   (void);
void s100_shutdown_all(void);
void s100_tick_all    (void);

/* Enumeration accessors used by the monitor's `A` (cards) command.
 * Order matches s100_register call order. */
int                  s100_card_count(void);
const s100_card_t   *s100_card_at(int idx);
/* The name MON> CARDS shows: label() when the card has one, else name. */
const char          *s100_card_label(const s100_card_t *c);
/* Cards claiming `port`: how many, the card index (0..count-1) of the
 * k-th one (-1 if none), whether card `idx` is among them, and whether
 * the port is shared by design (all owners in one share group). */
int                  s100_port_owner_count(uint8_t port);
int                  s100_port_owner_at(uint8_t port, int k);
int                  s100_port_owned_by(uint8_t port, int idx);
int                  s100_port_shared_by_design(uint8_t port);

/* CPU I/O entry points — used by io.c's io_in/io_out. Unmapped ports
 * read as 0xFF and discard writes. */
uint8_t s100_port_in (uint8_t port);
void    s100_port_out(uint8_t port, uint8_t val);

/* mem_write's slow path calls this when g_watch_bits marks the address.
 * Iterates registered watchers and dispatches to whichever cards claim
 * the address. Declared here for convenience; also re-declared in
 * memory.h so the inline mem_write can call it without pulling in
 * this whole header. */
void s100_mem_write_notify(uint16_t addr, uint8_t val);

/* Per-port last-value log. Each CPU IN/OUT (mapped or not) records
 * the byte just read or written. Returned uint16: bit 8 = touched
 * (1 = port has been accessed since the last clear), bits 0..7 =
 * the byte value. A return of 0 means "never touched"; bit 8 set
 * with bits 0..7 == 0 means "last value was 0x00". Survives system
 * RESET — only s100_port_log_clear (driven by MON> PORTS C) zeroes
 * the log. The MON> PORTS command renders this as a 16x16 grid for
 * "what did this program touch and with what?" diagnostics. */
uint16_t s100_port_last_read (uint8_t port);
uint16_t s100_port_last_write(uint8_t port);
void     s100_port_log_clear(void);

#endif
