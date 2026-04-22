#ifndef CPMEMU_HEX_H
#define CPMEMU_HEX_H

#include <stdint.h>

/* Load mode for hex_load.
 *   HEX_MODE_ROM — write directly into g_mem and mark each byte as ROM.
 *                  Used for the boot ROM; those addresses become read-only.
 *   HEX_MODE_RAM — go through mem_write; ROM-marked bytes are silently
 *                  skipped but counted. Used by the monitor's L command. */
typedef enum {
    HEX_MODE_ROM = 0,
    HEX_MODE_RAM = 1,
} hex_mode_t;

/* Populated by hex_load. Addresses are only meaningful when any_loaded is
 * nonzero. skipped_rom counts bytes that were discarded because their
 * target address was already ROM (HEX_MODE_RAM only). */
typedef struct {
    uint32_t bytes_loaded;
    uint32_t skipped_rom;
    uint16_t first_addr;
    uint16_t last_addr;
    int      any_loaded;
} hex_result_t;

/* Parse an Intel HEX file and load it into the current 64K memory map
 * using the given mode. On success returns 0 and fills *result (if not
 * NULL). On I/O or parse error returns non-zero; *result may be partially
 * populated. If the HEX file supplies a start-address record (type 03/05),
 * *start_addr is set; otherwise it is left untouched. */
int hex_load(const char *path, hex_mode_t mode,
             uint16_t *start_addr, hex_result_t *result);

#endif
