#ifndef CPMEMU_BPIO_H
#define CPMEMU_BPIO_H

#include <stdint.h>

/* Per-port I/O breakpoints with optional value-set filter.
 *
 * Each (port, direction) slot is independent. Three modes:
 *   BPIO_OFF  no break on this port+dir
 *   BPIO_ANY  break on any access regardless of value
 *   BPIO_SET  break only when the byte value is in the set
 *
 * Storage per slot is a 256-bit bitmap of values (one bit per byte
 * value) plus a mode byte. Match is O(1) — one bit test, no scan.
 * The hot path is gated by g_bpio_active so the no-watches case
 * skips the check entirely.
 *
 * Cap: 16 distinct values per slot in BPIO_SET mode, enforced at
 * the parser. Internal storage allows more, but the cap keeps the
 * `BPIO {R|W} pp v..` command line under 80 columns and defends
 * against rogue paste.
 *
 * Triggering: bpio_check is called from io_in/io_out (CPU path
 * only — direct s100_port_in/_out from MCP / monitor inspection
 * does NOT fire BPIO). On match, g_bpio_hit is set; main.c's run
 * loop checks it after each cpu_step and drops to the monitor at
 * the next instruction boundary.
 */

#define BPIO_DIR_R   0
#define BPIO_DIR_W   1
#define BPIO_DIR_ALL 2     /* used by clear ops to mean "both directions" */

#define BPIO_OFF     0
#define BPIO_ANY     1
#define BPIO_SET     2

#define BPIO_MAX_VALUES   16

/* Number of (port,dir) slots currently in any non-OFF state. Hot-path
 * guard so io_in/io_out can skip the bpio_check call entirely when
 * no watches are set. */
extern int g_bpio_active;

/* Set when a port access matched a watch. Trigger info is stashed so
 * the monitor banner can print port/value/PC. monitor_enter clears
 * the flag after consuming it. */
extern volatile int      g_bpio_hit;
extern volatile uint8_t  g_bpio_hit_dir;     /* BPIO_DIR_R / BPIO_DIR_W */
extern volatile uint8_t  g_bpio_hit_port;
extern volatile uint8_t  g_bpio_hit_value;
extern volatile uint16_t g_bpio_hit_pc;      /* cpu.pc at trigger time
                                              * (one past the IN/OUT) */

/* Initialize all slots to OFF. Called from s100_init. */
void bpio_init(void);

/* Replace the watch on (port, dir).
 *   mode == BPIO_OFF: clears the slot (values/nvalues ignored).
 *   mode == BPIO_ANY: any access fires (values/nvalues ignored).
 *   mode == BPIO_SET: fires only on values in the supplied list.
 *                     nvalues must be 1..BPIO_MAX_VALUES.
 * Returns 0 on success, -1 on bad args. dir must be 0 or 1. */
int  bpio_set(uint8_t port, uint8_t dir, uint8_t mode,
              const uint8_t *values, int nvalues);

/* Clear all watches in one direction (BPIO_DIR_R / BPIO_DIR_W) or
 * both (BPIO_DIR_ALL). Returns the number of slots cleared. */
int  bpio_clear_dir(int dir);

/* Clear watches on a single port, in one direction or both. Returns
 * the number of slots cleared. */
int  bpio_clear_port(uint8_t port, int dir);

/* Reflection accessors for the BPIO list command. */
uint8_t bpio_mode  (uint8_t port, uint8_t dir);
int     bpio_values(uint8_t port, uint8_t dir, uint8_t *out, int cap);

/* Hot-path check, called from io_in/io_out after the byte is known.
 * Caller is expected to gate on g_bpio_active first; this function
 * also short-circuits internally so a stray call is harmless. */
void bpio_check(uint8_t port, uint8_t dir, uint8_t value);

#endif
