#ifndef CPMEMU_HEX_H
#define CPMEMU_HEX_H

#include <stdint.h>

/* Load an Intel HEX file into a 64KB memory array.
 * Returns 0 on success, non-zero on error (message to stderr).
 * If the HEX contains a start-address record (type 03 or 05),
 * *start_addr is set; otherwise *start_addr is left untouched. */
int hex_load(const char *path, uint8_t *mem64k, uint16_t *start_addr);

#endif
