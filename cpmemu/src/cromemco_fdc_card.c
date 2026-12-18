#include "cromemco_fdc_card.h"
#include "s100.h"
#include "config.h"
#include "io.h"          /* io_get_switches - we mirror CP-A switches into fp_port */
#include "disk_activity.h"

/* sim.h before cromemco-fdc.h - the upstream header uses BYTE in
 * its prototypes but doesn't include sim.h itself. */
#include "cromemco_fdc/sim.h"
#include "cromemco_fdc/simglb.h"
#include "cromemco_fdc/cromemco-fdc.h"

#include <stdio.h>
#include <stdlib.h>   /* malloc/free - missing this on MSVC silently
                       * truncates the 64-bit pointer return to 32 bits
                       * with sign-extension (implicit-int rule). */
#include <string.h>
#ifdef _WIN32
#include <io.h>       /* _access - existence check for CFDC MOUNT */
#endif
#include "plat.h"
#include <sys/types.h>
#include <sys/stat.h> /* _stat - image size for the disk activity view */

/* Thin s100 wrapper over the vendored Cromemco 4FDC/16FDC chip
 * code. The chip itself owns its state in file-scope globals
 * (disks[], fdc_flags, dtype, ...); we just route CPU port I/O
 * to the right entry point. Disk mounts are stored as plain
 * strdup'd buffers so they outlive io_init's stack frame. */

static uint8_t fdc_port_in(uint8_t port) {
    switch (port) {
        case 0x04:
            /* The aux register exposes Cromemco "boot switches" 4-7
             * (baud-detect / floppy-vs-HDD / drive-select) inverted
             * from fp_port bits 4-7. Mirror the CP-A switch register
             * into fp_port on every aux read so MON> K xx affects
             * RDOS's boot decisions live, without needing a reboot. */
            fp_port = io_get_switches();
            return cromemco_fdc_aux_in();
        case 0x30: return cromemco_fdc_status_in();
        case 0x31: return cromemco_fdc_track_in();
        case 0x32: return cromemco_fdc_sector_in();
        case 0x33: return cromemco_fdc_data_in();
        case 0x34: return cromemco_fdc_diskflags_in();
        default:   return 0xFF;
    }
}

static void fdc_port_out(uint8_t port, uint8_t val) {
    switch (port) {
        case 0x04: cromemco_fdc_aux_out      (val); break;
        case 0x30: cromemco_fdc_cmd_out      (val); break;
        case 0x31: cromemco_fdc_track_out    (val); break;
        case 0x32: cromemco_fdc_sector_out   (val); break;
        case 0x33: cromemco_fdc_data_out     (val); break;
        case 0x34: cromemco_fdc_diskctl_out  (val); break;
        default: break;
    }
}

static void fdc_reset(void) {
    cromemco_fdc_reset();
}

static s100_card_t cromemco_fdc_card = {
    .name     = "Cromemco 16FDC",
    .port_in  = fdc_port_in,
    .port_out = fdc_port_out,
    .reset    = fdc_reset,
};

static const uint8_t cromemco_fdc_ports[] = {
    0x04, 0x30, 0x31, 0x32, 0x33, 0x34,
};

/* Storage that survives io_init - the upstream FDC keeps pointers
 * into these via disks[i].fn. */
static char *g_drive_fn[4];

static void set_drive(int idx, const char *filename) {
    free(g_drive_fn[idx]);
    g_drive_fn[idx] = NULL;
    disks[idx].fn = NULL;
    if (filename && *filename) {
        size_t n = strlen(filename) + 1;
        g_drive_fn[idx] = (char *)malloc(n);
        if (g_drive_fn[idx]) {
            memcpy(g_drive_fn[idx], filename, n);
            disks[idx].fn = g_drive_fn[idx];
        }
    }
}

/* Drive list for the disk activity view (DISK_DISPLAY.md section 5).
 * Geometry from the image size, the same table the vendored config_disk()
 * uses (it only runs on a disk access, so disks[] may not know yet). */
static const struct { long size; int kind, heads, spt, secsize; } k_cfdc_fmt[] = {
    {   92160, DA_KIND_525, 1, 18, 128 },   /* 5.25" SS SD */
    {  184320, DA_KIND_525, 2, 18, 128 },   /* 5.25" DS SD */
    {  201984, DA_KIND_525, 1, 10, 512 },   /* 5.25" SS DD */
    {  406784, DA_KIND_525, 2, 10, 512 },   /* 5.25" DS DD */
    {  256256, DA_KIND_8IN, 1, 26, 128 },   /* 8" SS SD    */
    {  512512, DA_KIND_8IN, 2, 26, 128 },   /* 8" DS SD    */
    {  625920, DA_KIND_8IN, 1, 16, 512 },   /* 8" SS DD    */
    { 1256704, DA_KIND_8IN, 2, 16, 512 },   /* 8" DS DD    */
    { 1261568, DA_KIND_8IN, 2, 16, 512 },   /* 8" DS DD, no SD track 0 */
};

static int cfdc_da_list(da_drive_t *out, int max) {
    int n = 0;
    for (int i = 0; i < 4 && n < max; i++) {
        da_drive_t *o = &out[n++];
        memset(o, 0, sizeof *o);
        snprintf(o->label, sizeof o->label, "%c:", 'A' + i);
        o->unit    = i;
        o->kind    = DA_KIND_8IN;
        o->cyls    = 77;
        o->heads   = 1;
        o->spt     = 26;
        o->secsize = 128;
        if (!g_drive_fn[i]) continue;
        snprintf(o->name, sizeof o->name, "%s", g_drive_fn[i]);
        char path[600];
        if (diskd[0]) snprintf(path, sizeof path, "%s/%s", diskd, g_drive_fn[i]);
        else          snprintf(path, sizeof path, "%s", g_drive_fn[i]);
        struct _stat st;
        if (_stat(path, &st) != 0) continue;          /* listed, not mounted */
        o->mounted = 1;
        o->ro      = (_access(path, 2) != 0);
        for (size_t f = 0; f < sizeof k_cfdc_fmt / sizeof k_cfdc_fmt[0]; f++)
            if (k_cfdc_fmt[f].size == (long)st.st_size) {
                o->kind    = k_cfdc_fmt[f].kind;
                o->heads   = k_cfdc_fmt[f].heads;
                o->spt     = k_cfdc_fmt[f].spt;
                o->secsize = k_cfdc_fmt[f].secsize;
                o->cyls    = (o->kind == DA_KIND_525) ? 40 : 77;
            }
    }
    return n;
}

void cromemco_fdc_card_init(const char *disks_dir,
                            const char *drive_a,
                            const char *drive_b,
                            const char *drive_c,
                            const char *drive_d) {
    /* Point the upstream dsk_path() at the configured directory.
     * dsk_path() concatenates "diskd/disks[i].fn" with a literal
     * '/' separator - on Windows that yields a mixed-slash path
     * which the OS accepts. Strip any trailing slash on diskd to
     * avoid "...Cromemco\\/cpm22.dsk". */
    if (disks_dir && *disks_dir) {
        size_t n = strlen(disks_dir);
        if (n >= MAX_LFN) n = MAX_LFN - 1;
        memcpy(diskd, disks_dir, n);
        while (n > 0 && (diskd[n - 1] == '/' || diskd[n - 1] == '\\')) n--;
        diskd[n] = 0;
        /* Set diskdir so dsk_path() takes the "use user-supplied
         * directory" branch instead of falling through to ./disks
         * and then DISKSDIR. The pointer value just needs to be
         * non-NULL; the actual string read is from diskd. */
        diskdir = diskd;
    } else {
        diskdir = NULL;
        diskd[0] = 0;
    }

    set_drive(0, drive_a);
    set_drive(1, drive_b);
    set_drive(2, drive_c);
    set_drive(3, drive_d);

    /* Reset the controller to a known state. cromemco_fdc_reset()
     * also calls readDiskmap() (our no-op stub), so it's safe to
     * call after disks[] is populated. */
    cromemco_fdc_reset();

    s100_register(&cromemco_fdc_card,
                  cromemco_fdc_ports, sizeof cromemco_fdc_ports,
                  0, 0);
    da_register(DA_CFDC, "Cromemco 16FDC", cfdc_da_list);

    log_status("cfdc: disks_dir=%s drives=[%s,%s,%s,%s]\n",
               (diskd[0] ? diskd : "(none)"),
               drive_a ? drive_a : "-",
               drive_b ? drive_b : "-",
               drive_c ? drive_c : "-",
               drive_d ? drive_d : "-");
}

/* ---- Runtime disk management (MON> CFDC) ---------------------------- */

const char *cromemco_fdc_card_disks_dir(void) {
    return diskd[0] ? diskd : NULL;
}

const char *cromemco_fdc_card_drive(int idx) {
    if (idx < 0 || idx >= 4) return NULL;
    return g_drive_fn[idx];   /* NULL when unmounted */
}

int cromemco_fdc_card_mount(int idx, const char *file, char *err, size_t errsz) {
    if (idx < 0 || idx >= 4) { snprintf(err, errsz, "bad drive"); return -1; }
    if (!file || !*file)      { snprintf(err, errsz, "no filename"); return -1; }

    /* The FDC stores just the bare filename and re-joins the disks dir on
     * every access, so a mounted name must not carry its own path. Resolve
     * against diskd only to verify the image exists up front. */
    char path[600];
    if (diskd[0]) snprintf(path, sizeof path, "%s/%s", diskd, file);
    else          snprintf(path, sizeof path, "%s", file);
    if (_access(path, 0) != 0) {
        snprintf(err, errsz, "no such image: %s", path);
        return -1;
    }

    set_drive(idx, file);
    return 0;
}

int cromemco_fdc_card_unmount(int idx, char *err, size_t errsz) {
    if (idx < 0 || idx >= 4) { snprintf(err, errsz, "bad drive"); return -1; }
    set_drive(idx, NULL);
    return 0;
}

/* Rewrite the CFDC-pure CNF (cfdc_state_file) with the current disks dir
 * and drive filenames, so MON> CFDC mounts survive a restart. Mirrors
 * dcdd_persist(). No-op (with a one-time warning) if no dedicated
 * CFDC.disks.cnf was loaded - i.e. the CFDC keys are mixed into a larger
 * profile, which we won't clobber on a wholesale rewrite. */
void cromemco_fdc_card_persist(void) {
    if (!g_config.cfdc_state_file) {
        static int warned = 0;
        if (!warned) {
            fprintf(stderr,
                    "cfdc: no dedicated CFDC.disks.cnf loaded; MON> CFDC "
                    "MOUNT/UNMOUNT changes are in-memory only and will not "
                    "survive a restart. Move CFDC_DISKS_DIR / CFDC_DRIVE_* "
                    "into a CFDC.disks.cnf and INCLUDE it from the profile.\n");
            warned = 1;
        }
        return;
    }

    FILE *f = fopen(g_config.cfdc_state_file, "w");
    if (!f) {
        fprintf(stderr, "cfdc: cannot rewrite '%s' for persistence\n",
                g_config.cfdc_state_file);
        return;
    }

    fputs("# CFDC (Cromemco 16FDC) disk mount state - autogenerated by\n", f);
    fputs("# cpmemu's MON> CFDC commands. Manual comments and formatting\n", f);
    fputs("# are lost on the next MOUNT/UNMOUNT. DRIVE_* values are bare\n", f);
    fputs("# filenames inside the CFDC_DISKS_DIR folder. INCLUDE this file\n", f);
    fputs("# from a machine profile (see cromemco.cnf / cdos.cnf).\n\n", f);

    if (diskd[0]) fprintf(f, "CFDC_DISKS_DIR = %s\n", diskd);
    for (int i = 0; i < 4; i++) {
        if (g_drive_fn[i]) fprintf(f, "CFDC_DRIVE_%c   = %s\n", 'A' + i, g_drive_fn[i]);
    }

    fclose(f);
}
