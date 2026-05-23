/* diskmanager.h shim. Upstream has a separate "disk manager"
 * subsystem that auto-discovers disk images and populates the
 * disks[] array from a diskmap file. We replace that with
 * CNF-driven mounts (CFDC_DRIVE_A = path, etc.) and supply
 * stubbed-out versions of the two upstream entry points the FDC
 * core calls:
 *   readDiskmap(path) - called from cromemco_fdc_reset(). No-op
 *                       here: our wrapper populates disks[] via
 *                       its own init function.
 *   reset_fdc_rom_map() - called from cromemco_fdc_reset() iff
 *                       R_flag is set. We hold R_flag = 0 so this
 *                       is never reached; declared so the linker
 *                       is happy if a Phase 4b ROM hot-swap path
 *                       ever decides to call it. */

#ifndef CPMEMU_CROMEMCO_FDC_DISKMANAGER_H
#define CPMEMU_CROMEMCO_FDC_DISKMANAGER_H

extern void readDiskmap(const char *path);
extern void reset_fdc_rom_map(void);

#endif
