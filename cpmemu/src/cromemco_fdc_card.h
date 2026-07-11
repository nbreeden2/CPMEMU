#ifndef CPMEMU_CROMEMCO_FDC_CARD_H
#define CPMEMU_CROMEMCO_FDC_CARD_H

#include <stddef.h>   /* size_t */

/* Cromemco 4FDC / 16FDC S-100 card wrapper.
 *
 * Ports (canonical cromemcosim wiring):
 *   0x04  aux        (drive select / motor control bits)
 *   0x30  status (R) / cmd (W)
 *   0x31  track register
 *   0x32  sector register
 *   0x33  data register
 *   0x34  diskflags (R) / diskctl (W)
 *
 * Disk mount model:
 *   The upstream FDC chip code stores per-drive filenames in
 *   disks[0..3].fn and prefixes them with a single "disk directory"
 *   path (dsk_path() -> the diskd global). cromemco_fdc_card_init
 *   wires that: disks_dir is the host directory holding the
 *   images, and each drive_a..drive_d is a filename inside it
 *   (NULL = drive not installed).
 *
 *   Example for a Cromemco profile:
 *     disks_dir = "D:\\CPMEMU\\disks\\Cromemco"
 *     drive_a   = "cpm22.dsk"
 *     drive_b   = "dazzler_graphics.dsk"
 *
 * The boot ROM (RDOS) is loaded into normal CPU memory via the
 * existing ROM= CNF key (e.g. ROM = D:\\CPMEMU\\rom\\RDOS252.HEX);
 * the FDC card doesn't manage it. The upstream HAS_BANKED_ROM
 * code path is left undefined in our build, so fdc_rom_active
 * stays false throughout and the banked-ROM machinery is dead. */
void cromemco_fdc_card_init(const char *disks_dir,
                            const char *drive_a,
                            const char *drive_b,
                            const char *drive_c,
                            const char *drive_d);

/* Runtime disk management (MON> CFDC command). Mirrors the DCDD/FIF
 * mount API. Mounts are session-only - they are NOT persisted; a
 * restart reloads the CFDC_DRIVE_* images from the profile. */
#define CROMEMCO_FDC_NUM_DRIVES 4

/* The configured image directory (diskd), or NULL if none set. */
const char *cromemco_fdc_card_disks_dir(void);

/* Current image filename on drive idx (0..3), or NULL if unmounted. */
const char *cromemco_fdc_card_drive(int idx);

/* Mount `file` (a bare filename resolved against the disks dir) on drive
 * idx / unmount drive idx. Return 0 on success; on failure return -1 and
 * write a message into err. Takes effect on the next disk access (the FDC
 * re-opens by filename each operation - no reboot needed, though CDOS/CPM
 * may need a warm boot to re-read the directory). */
int cromemco_fdc_card_mount(int idx, const char *file, char *err, size_t errsz);
int cromemco_fdc_card_unmount(int idx, char *err, size_t errsz);

/* Rewrite the dedicated CFDC.disks.cnf (config's cfdc_state_file) with the
 * current drive state so mounts persist across restarts. Call after a
 * successful MOUNT/UNMOUNT. No-op + one-time warning if no dedicated CFDC
 * disks file was loaded. */
void cromemco_fdc_card_persist(void);

#endif
