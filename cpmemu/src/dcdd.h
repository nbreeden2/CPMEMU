#ifndef CPMEMU_DCDD_H
#define CPMEMU_DCDD_H

#include <stddef.h>

/* Altair 88-DCDD / FDC+ floppy disk controller card.
 *
 * Claims ports 08h, 09h, 0Ah. From the CP/M BIOS's perspective,
 * indistinguishable from a real 88-DCDD: streaming-style read,
 * sector-position polling, head-load and step commands. See
 * ALTAIR_FDC.md for the full spec.
 *
 * Up to 4 drive slots (A..D). Mount via CNF at startup or via
 * MON> DCDD MOUNT at runtime.
 */
void dcdd_init(void);

/* Number of drive slots the card supports. */
#define DCDD_NUM_DRIVES 4

/* Snapshot of one drive slot's state, for status display. */
typedef struct {
    int          mounted;          /* 0 if unmounted */
    const char  *path;             /* NULL if unmounted; aliased into card state - do NOT free */
    int          readonly;
    int          tracks_per_disk;
    int          current_track;
    int          head_loaded;
} dcdd_drive_info_t;

/* Fill `out` with the current state of drive slot `idx` (0..3 = A..D).
 * On out-of-range idx, `out` is zeroed. */
void dcdd_get_info(int idx, dcdd_drive_info_t *out);

/* The PATH= prefix currently in effect (set via CNF). NULL if unset.
 * Caller must NOT free; valid until config reload. */
const char *dcdd_get_path_prefix(void);

/* Display path for drive `idx`: image filename relative to the
 * configured PATH= prefix when it matches the start of the stored
 * full path, or the stored path verbatim otherwise. Returns NULL
 * for an unmounted slot or an out-of-range index. Caller must NOT
 * free; valid until the next mount/unmount on that slot. */
const char *dcdd_display_path(int idx);

/* Mount `path` (host filesystem path) on drive slot `idx`. If the
 * path lacks any separator and a PATH= prefix is set, the prefix is
 * prepended automatically. Returns 0 on success, -1 on error with
 * a human-readable explanation in err_buf (which may be NULL).
 *
 * Only canonical 77-track 8" floppy images are accepted; anything
 * else (Minidisks, 8MB HDDs, truncated/corrupt files) is rejected
 * with "illegal disk image format". If `force_readonly` is non-zero
 * the open is forced R/O. */
int dcdd_mount(int idx, const char *path,
               int force_readonly,
               char *err_buf, size_t err_len);

/* Unmount drive slot `idx`. Returns 0 on success, -1 on error
 * (with an explanation in err_buf if provided). Unmounting an
 * already-unmounted slot is a no-op success. */
int dcdd_unmount(int idx, char *err_buf, size_t err_len);

/* Rewrite the persistent mount-state file (the CNF that owns the
 * last [DCDD] section parsed - normally `DCDD.disks.cnf`). Called
 * by MON> DCDD MOUNT/UNMOUNT after a successful change. Silently
 * no-ops with a one-shot warning if no [DCDD] CNF was ever loaded
 * (so in-memory mounts work, but they vanish on next restart). */
void dcdd_persist(void);

#endif
