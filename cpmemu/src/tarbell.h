#ifndef CPMEMU_TARBELL_H
#define CPMEMU_TARBELL_H

/* Tarbell 1011D single-density floppy controller (VDM1_CARD.md phase 4).
 * An FD1771 at TARBELL_BASE..+3, the wait / drive-select port at +4, and a
 * 32-byte boot ROM that shows at 0000-001F after power-on or reset, until
 * the CPU reads above 001F. Four 8-inch SSSD drives (77 x 26 x 128). */

#include <stddef.h>
#include <stdint.h>

#define TARBELL_NUM_DRIVES 4

void tarbell_init(void);

/* Is the boot ROM fitted (TARBELL = on and TARBELL_ROM = on)? */
int  tarbell_rom_fitted(void);
/* Show the boot ROM at 0000 again (machine reset). */
void tarbell_rom_arm(void);

/* MON> TARBELL. */
const char *tarbell_disks_dir(void);
const char *tarbell_drive(int idx);              /* NULL when unmounted */
int  tarbell_mount(int idx, const char *file, char *err, size_t errsz);
int  tarbell_unmount(int idx, char *err, size_t errsz);
void tarbell_persist(void);

#endif
