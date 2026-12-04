#include "disk_timing.h"
#include "disk_activity.h"
#include "config.h"
#include "cpu.h"

#include <stdio.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* The model of DISK_DISPLAY.md section 8. Times are microseconds of model
 * time (dt_now). */

/* ---- drive parameters (8.4) ----------------------------------------------
 * One generic drive per kind, from Neil's recall of the Shugart 800/801.
 * Settle is part of the step time. Change them here. */
typedef struct {
    const char *what;
    int rpm;
    int step_us;        /* per track, settle included */
    int load_us;        /* head load; 0 = no head-load solenoid */
} drive_par_t;

static const drive_par_t P_8IN   = { "8\" floppy",       360, 10000, 25000 };
static const drive_par_t P_525   = { "5.25\" floppy",    300, 10000, 25000 };
static const drive_par_t P_FIFHD = { "FIF hard disk",   3000,  1000,     0 };
static const drive_par_t P_FDCP  = { "FDC+ 8 MB drive", 3000,  1000,     0 };
static const drive_par_t P_WDI   = { "WDI-II hard disk",3600,  3000,     0 };

/* ---- state -------------------------------------------------------------- */

typedef struct {
    int      used;          /* the model has seen this drive */
    int      cyl;
    int      loaded;        /* head down */
    uint64_t epoch;         /* model time of an index pulse */
    int      kind;          /* DA_KIND_*, cached from the controller's lister */
    uint64_t kind_at;       /* wall ms of that lookup */
} dt_drive_t;

static dt_drive_t  g_drv[DA_NCTRL][DA_MAX_UNITS];
static int         g_on[DA_NCTRL];
static dt_flush_fn g_flush[DA_NCTRL];

static const char *const k_names[DA_NCTRL] = { "FIF", "DCDD", "CFDC", "WDI" };

const char *dt_ctrl_name(int ctrl) {
    return ctrl >= 0 && ctrl < DA_NCTRL ? k_names[ctrl] : "?";
}

int dt_ctrl_by_name(const char *name) {
    for (int c = 0; c < DA_NCTRL; c++)
        if (_stricmp(name, k_names[c]) == 0) return c;
    return -1;
}

static int ok(int ctrl, int unit) {
    return ctrl >= 0 && ctrl < DA_NCTRL && unit >= 0 && unit < DA_MAX_UNITS;
}

/* ---- clock (8.2) ---------------------------------------------------------- */

static int g_clock_mhz = -1;           /* CPU_SPEED the clock was set up for */

static uint64_t wall_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000ull +
           (uint64_t)(c.QuadPart % f.QuadPart) * 1000000ull / (uint64_t)f.QuadPart;
}

static uint64_t raw_now(int mhz) {
    return mhz > 0 ? cpu.cycles / (uint64_t)mhz : wall_us();
}

uint64_t dt_now(void) {
    int mhz = g_config.cpu_speed_mhz;
    if (mhz != g_clock_mhz) {
        /* A different clock: rotations restart from now; heads stay. */
        g_clock_mhz = mhz;
        uint64_t now = raw_now(mhz);
        for (int c = 0; c < DA_NCTRL; c++)
            for (int u = 0; u < DA_MAX_UNITS; u++) g_drv[c][u].epoch = now;
    }
    return raw_now(mhz);
}

/* ---- drives -------------------------------------------------------------- */

/* The drive's kind, from its controller's lister (cached for a second:
 * the 16FDC's lister looks at the image files). */
static int kind_of(int ctrl, int unit) {
    dt_drive_t *d = &g_drv[ctrl][unit];
    uint64_t ms = GetTickCount64();
    if (d->kind && ms - d->kind_at < 1000) return d->kind;
    da_drive_t list[DA_MAX_UNITS];
    int n = da_drives(ctrl, list, DA_MAX_UNITS);
    d->kind = DA_KIND_8IN;
    for (int i = 0; i < n; i++)
        if (list[i].unit == unit && list[i].kind) d->kind = list[i].kind;
    d->kind_at = ms;
    return d->kind;
}

static const drive_par_t *par(int ctrl, int unit) {
    switch (kind_of(ctrl, unit)) {
    case DA_KIND_525:  return &P_525;
    case DA_KIND_HARD: return ctrl == DA_WDI  ? &P_WDI
                            : ctrl == DA_DCDD ? &P_FDCP : &P_FIFHD;
    default:           return &P_8IN;
    }
}

static uint64_t rev_us(const drive_par_t *p) { return 60000000ull / (uint64_t)p->rpm; }

/* First sight of a drive: the head where the controller has it, the disk
 * spinning from now, the head up. */
static dt_drive_t *drive(int ctrl, int unit, uint64_t now) {
    dt_drive_t *d = &g_drv[ctrl][unit];
    if (!d->used) {
        int h = da_head(ctrl, unit);
        d->used = 1;
        d->cyl = h < 0 ? 0 : h;
        d->loaded = 0;
        d->epoch = now;
    }
    return d;
}

static uint64_t steps(const drive_par_t *p, int from, int to) {
    int n = from > to ? from - to : to - from;
    return (uint64_t)n * (uint64_t)p->step_us;
}

uint64_t dt_seek(int ctrl, int unit, int cyl) {
    if (!ok(ctrl, unit)) return 0;
    uint64_t now = dt_now();
    dt_drive_t *d = drive(ctrl, unit, now);
    uint64_t t = steps(par(ctrl, unit), d->cyl, cyl);
    d->cyl = cyl;
    return t;
}

uint64_t dt_step_us(int ctrl, int unit) {
    return ok(ctrl, unit) ? (uint64_t)par(ctrl, unit)->step_us : 0;
}

uint64_t dt_head_load(int ctrl, int unit) {
    if (!ok(ctrl, unit)) return 0;
    dt_drive_t *d = drive(ctrl, unit, dt_now());
    const drive_par_t *p = par(ctrl, unit);
    if (d->loaded || !p->load_us) { d->loaded = 1; return 0; }
    d->loaded = 1;
    return (uint64_t)p->load_us;
}

void dt_head_unload(int ctrl, int unit) {
    if (ok(ctrl, unit)) g_drv[ctrl][unit].loaded = 0;
}

uint64_t dt_access(int ctrl, int unit, int cyl, int sec, int spt) {
    if (!ok(ctrl, unit)) return 0;
    if (spt < 1) spt = 1;
    uint64_t now = dt_now();
    dt_drive_t *d = drive(ctrl, unit, now);
    const drive_par_t *p = par(ctrl, unit);
    uint64_t rev = rev_us(p);

    uint64_t t = steps(p, d->cyl, cyl);                     /* t_step   */
    if (!d->loaded && p->load_us) t += (uint64_t)p->load_us; /* t_load   */
    d->cyl = cyl;
    d->loaded = 1;

    /* Where the disk will be when the head is ready, and how much further
     * it must turn to bring the start of the sector round. */
    uint64_t arrive = now + t;
    uint64_t pos = (arrive - d->epoch) % rev;               /* 0..rev   */
    uint64_t target = (uint64_t)(sec % spt) * rev / (uint64_t)spt;
    uint64_t t_rot = (target + rev - pos) % rev;
    return t + t_rot + rev / (uint64_t)spt;                 /* + the sector */
}

int dt_sector_under_head(int ctrl, int unit, int spt) {
    if (!ok(ctrl, unit) || spt < 1) return 0;
    uint64_t now = dt_now();
    dt_drive_t *d = drive(ctrl, unit, now);
    uint64_t rev = rev_us(par(ctrl, unit));
    return (int)(((now - d->epoch) % rev) * (uint64_t)spt / rev);
}

int dt_angle(int ctrl, int unit) {
    if (!ok(ctrl, unit) || !g_on[ctrl]) return -1;
    uint64_t now = dt_now();
    dt_drive_t *d = drive(ctrl, unit, now);
    uint64_t rev = rev_us(par(ctrl, unit));
    return (int)(((now - d->epoch) % rev) * 65536ull / rev);
}

int dt_rpm(int ctrl, int unit) {
    return ok(ctrl, unit) ? par(ctrl, unit)->rpm : 0;
}

/* ---- the switches --------------------------------------------------------- */

int dt_available(int ctrl) {
    return ctrl >= 0 && ctrl < DA_NCTRL && da_registered(ctrl);
}

int dt_enabled(int ctrl) { return ctrl >= 0 && ctrl < DA_NCTRL && g_on[ctrl]; }

int dt_any_enabled(void) {
    for (int c = 0; c < DA_NCTRL; c++) if (g_on[c]) return 1;
    return 0;
}

void dt_register_flush(int ctrl, dt_flush_fn fn) {
    if (ctrl >= 0 && ctrl < DA_NCTRL) g_flush[ctrl] = fn;
}

void dt_flush_all(void) {
    for (int c = 0; c < DA_NCTRL; c++)
        if (g_flush[c]) g_flush[c]();
}

int dt_set(int ctrl, int on) {
    if (!dt_available(ctrl)) return -1;
    on = on ? 1 : 0;
    if (g_on[ctrl] == on) return 0;
    if (!on && g_flush[ctrl]) g_flush[ctrl]();        /* nothing left pending */
    if (on) {
        /* From the next operation: heads where the controller has them,
         * the disks spinning from now. */
        uint64_t now = dt_now();
        for (int u = 0; u < DA_MAX_UNITS; u++) {
            dt_drive_t *d = &g_drv[ctrl][u];
            int h = da_head(ctrl, u);
            d->used = 1;
            d->cyl = h < 0 ? 0 : h;
            d->loaded = 0;
            d->epoch = now;
        }
    }
    g_on[ctrl] = on;
    return 0;
}

void dt_init(void) {
    const int want[DA_NCTRL] = { g_config.fif_timing, g_config.dcdd_timing,
                                 g_config.cfdc_timing, g_config.wdi_timing };
    for (int c = 0; c < DA_NCTRL; c++)
        if (want[c] && dt_available(c)) dt_set(c, 1);
}
