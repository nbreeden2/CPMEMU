#ifndef CPMEMU_DISK_ACTIVITY_H
#define CPMEMU_DISK_ACTIVITY_H

/* Controller-neutral record of what the disks are doing (DISK_DISPLAY.md
 * section 5). The disk controllers whose disk work happens inside cpmemu -
 * FIF = internal, 88-DCDD, Cromemco 16FDC and WDI-II - call the da_*()
 * hooks; MON> DISK, and later the disk-display companion, read it back.
 *
 * Cheap by design: each hook is a few stores into fixed tables and a ring.
 * No allocation, no I/O, nothing that changes what the machine does. */

#include <stdint.h>

/* Controllers. */
enum { DA_FIF = 0, DA_DCDD, DA_CFDC, DA_WDI, DA_TARBELL, DA_NCTRL };

/* Operations. */
enum { DA_READ = 1, DA_WRITE = 2, DA_FORMAT = 3 };

/* Drive kinds. */
enum { DA_KIND_8IN = 1, DA_KIND_525 = 2, DA_KIND_HARD = 3 };

#define DA_MAX_UNITS 16   /* unit numbers 0..15 (FIF uses 1,2,4,8,15) */
#define DA_RING      256  /* recent accesses kept */

/* One drive, as its controller describes it. */
typedef struct {
    char label[8];      /* "A:", "hd0" ...                          */
    int  unit;          /* the unit number the hooks use            */
    int  kind;          /* DA_KIND_*                                */
    int  cyls;          /* cylinders (tracks per side)              */
    int  heads;         /* sides / heads                            */
    int  spt;           /* sectors per track (data tracks)          */
    int  secsize;       /* bytes per sector                         */
    int  mounted;
    int  ro;
    char name[96];      /* image or folder name, "" when empty      */
} da_drive_t;

/* A controller's drive lister: fill up to `max` entries, return how many. */
typedef int (*da_list_fn)(da_drive_t *out, int max);

/* Register a controller (once, from its init). `title` is shown by MON>
 * DISK, e.g. "IMSAI FIF (internal)". Registering again replaces it. */
void da_register(int ctrl, const char *title, da_list_fn list);
int  da_registered(int ctrl);
int  da_any_registered(void);

/* ---- hooks ------------------------------------------------------------ */

/* The CPU selected a drive. */
void da_select(int ctrl, int unit);

/* The head of `unit` arrived at cylinder `cyl`. */
void da_seek(int ctrl, int unit, int cyl);

/* One sector moved. dma = host address, or -1 for programmed-I/O
 * controllers. result = the controller's own status code (0 when it has
 * none worth showing). Also moves the head to `cyl`. */
void da_access(int ctrl, int unit, int op, int cyl, int head, int sec,
               int dma, int result);

/* ---- readers ----------------------------------------------------------- */

typedef struct {
    uint64_t cycles;    /* cpu.cycles when it happened */
    uint8_t  ctrl, unit, op, head, result;
    uint16_t cyl, sec;
    int32_t  dma;       /* -1 = none */
} da_rec_t;

/* Copy the newest `max` records (oldest first) into out; returns count. */
int  da_recent(da_rec_t *out, int max);

/* Accesses recorded since start-up; a reader's cursor for da_since. */
uint64_t da_seq(void);

/* The accesses after cursor *seq, oldest first: at most `max` of them, the
 * newest ones. *seq moves to da_seq(); returns the count copied and adds
 * to *dropped the ones skipped (too many, or already out of the ring). */
int  da_since(uint64_t *seq, da_rec_t *out, int max, uint32_t *dropped);

/* The controller the CPU used last (select or access), -1 = none yet. */
int  da_last_ctrl(void);

/* Changes whenever a selection or a head position changes. */
uint32_t da_state_gen(void);

/* Running totals since start-up. */
typedef struct {
    uint64_t reads, writes, formats, seeks;
} da_totals_t;
void da_get_totals(da_totals_t *t);

/* Head cylinder of a unit (-1 = never moved). */
int  da_head(int ctrl, int unit);

/* Selected unit of a controller (-1 = none yet). */
int  da_selected(int ctrl);

/* Controller title and drive list (via its lister). */
const char *da_title(int ctrl);
int  da_drives(int ctrl, da_drive_t *out, int max);

/* Text report for MON> DISK: each registered controller's drives, the
 * totals and the last `n` accesses. `out` receives lines ending "\r\n". */
void da_report(void (*out)(const char *s), int n);

#endif /* CPMEMU_DISK_ACTIVITY_H */
