/* Storage and stubs for the symbols cromemco-fdc.c reaches into.
 * See simglb.h / diskmanager.h for why each one is here.
 *
 * Phase C4a: all storage zeroed / stubs no-op. Phase C4b populates
 * diskd via the CNF and wires the disks[] mounts via a per-drive
 * helper called from the FDC wrapper. */

#include "simglb.h"
#include "diskmanager.h"

#include <stddef.h>   /* NULL */

int   F_flag        = 0;       /* 0 = no frontpanel; use fp_port */
int   address_switch = 0;
int   fp_port       = 0;
int   R_flag        = 0;       /* 0 = skip reset_fdc_rom_map */
char *diskdir       = NULL;    /* NULL = no -d override */
char  diskd[MAX_LFN] = { 0 };

void readDiskmap(const char *path) {
    /* Phase C4a no-op: our wrapper populates disks[] from CNF
     * keys (CFDC_DRIVE_A = path) rather than from a diskmap
     * file. */
    (void)path;
}

void reset_fdc_rom_map(void) {
    /* R_flag is held at 0, so this is never actually reached on
     * the cromemco_fdc_reset() path. Linker needs the symbol;
     * leaving a no-op body is fine. */
}
