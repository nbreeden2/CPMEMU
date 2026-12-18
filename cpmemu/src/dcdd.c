#include "dcdd.h"
#include "s100.h"
#include "config.h"
#include "trace.h"
#include "disk_activity.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "plat.h"

/* Altair 88-DCDD / FDC+ floppy disk controller.
 *
 * Spec: ALTAIR_FDC.md
 * Ports: 08h (drive select / status), 09h (command / sector pos),
 *        0Ah (data stream).
 *
 * Streaming model: we don't model platter rotation against wall-clock
 * time. The sector counter advances on each DRVSEC poll, so the BIOS's
 * "wait for sector N" loop terminates in N polls. NRDA stays asserted
 * (active-low = 0) once head is loaded so the BIOS never spins on it.
 * SimH's Altair model uses the same shortcut. */

#define DCDD_SECTORS_PER  32
#define DCDD_SECTOR_BYTES 137
#define DCDD_TRACK_BYTES  (DCDD_SECTORS_PER * DCDD_SECTOR_BYTES)
#define DCDD_FLOPPY_TRACKS 77
#define DCDD_8MB_TRACKS    2048   /* FDC+ "8Mb Altair 8 inch" drive */

/* Status bits (port 08h IN). All active-LOW: 0 = condition true. */
#define ST_ENWD   (1u << 0)   /* enter new write data (write path) */
#define ST_MOVEOK (1u << 1)   /* ok to move head */
#define ST_HDSTAT (1u << 2)   /* head loaded */
#define ST_DSKEN  (1u << 3)   /* disk selected and enabled */
#define ST_INTEN  (1u << 5)   /* interrupts enabled */
#define ST_TRACK0 (1u << 6)   /* on track 0 */
#define ST_NRDA   (1u << 7)   /* new read data available */

/* Command bits (port 09h OUT). Active-HIGH; each is a one-shot
 * triggered by the rising edge of the OUT instruction. */
#define CMD_STEPI   (1u << 0)
#define CMD_STEPO   (1u << 1)
#define CMD_HDLOAD  (1u << 2)
#define CMD_HDUNLD  (1u << 3)
#define CMD_INTEN   (1u << 4)
#define CMD_INTDIS  (1u << 5)
#define CMD_HCSON   (1u << 6)   /* head current reduction; ignored */
#define CMD_WRTEN   (1u << 7)

typedef struct {
    FILE   *fp;
    char   *path;              /* heap-owned; freed in dcdd_shutdown */
    int     readonly;
    int     mounted;
    int     tracks_per_disk;   /* derived from file size at mount */
    int     current_track;     /* 0..tracks_per_disk-1 */
    int     head_loaded;
    int     sector_counter;    /* 0..31 */
    int     phase;             /* 0..3, drives the sNEWSEC pulse model */
    int     data_offset;       /* 0..136 within current sector */
    int     write_enabled;     /* mirror of last cWRTEN */
    int     track_loaded;      /* track_buf matches current_track */
    int     dirty_sec;         /* sector written but not yet flushed, or -1 */
    uint8_t track_buf[DCDD_TRACK_BYTES];
} dcdd_drive_t;

static dcdd_drive_t g_drv[DCDD_NUM_DRIVES];
static int          g_selected = -1;       /* -1 = none */
static int          g_interrupts_enabled = 0;

/* Lazy-load the current track of the selected drive into the buffer.
 * Returns 1 on success, 0 on failure (no drive, no file, seek/read
 * error). */
static int ensure_track_loaded(dcdd_drive_t *d) {
    if (d->track_loaded) return 1;
    if (!d->mounted || !d->fp) return 0;

    long offset = (long)d->current_track * DCDD_TRACK_BYTES;
    if (fseek(d->fp, offset, SEEK_SET) != 0) {
        trace_printf("DCDD: drive %d track %d seek failed",
                     (int)(d - g_drv), d->current_track);
        return 0;
    }
    size_t got = fread(d->track_buf, 1, DCDD_TRACK_BYTES, d->fp);
    if (got != DCDD_TRACK_BYTES) {
        trace_printf("DCDD: drive %d track %d short read (%zu/%d)",
                     (int)(d - g_drv), d->current_track, got, DCDD_TRACK_BYTES);
        /* Pad short reads with 0xFF so the BIOS gets a deterministic
         * checksum failure rather than uninitialized garbage. */
        memset(d->track_buf + got, 0xFF, DCDD_TRACK_BYTES - got);
    }
    d->track_loaded = 1;
    return 1;
}

/* Write the pending (partially or fully) written sector back to the
 * image. A sector's write ends when the head leaves it, not at a fixed
 * byte count: data-track sectors are 137 bytes, but the 8MB BIOS
 * writes system-format sectors (track & 7Fh < 6, every 128 tracks) as
 * 133 bytes + a trailing zero, so a fixed 137-byte trigger never fired
 * for them. Called on sector advance, head unload, step, deselect,
 * unmount, snapshot and shutdown. */
static void flush_sector(dcdd_drive_t *d) {
    int sec = d->dirty_sec;
    if (sec < 0) return;
    d->dirty_sec = -1;
    if (!d->fp) return;
    long off = (long)d->current_track * DCDD_TRACK_BYTES
             + sec * DCDD_SECTOR_BYTES;
    if (fseek(d->fp, off, SEEK_SET) == 0) {
        size_t w = fwrite(d->track_buf + sec * DCDD_SECTOR_BYTES,
                          1, DCDD_SECTOR_BYTES, d->fp);
        da_access(DA_DCDD, (int)(d - g_drv), DA_WRITE, d->current_track,
                  0, sec, -1, 0);
        if (w != DCDD_SECTOR_BYTES) {
            trace_printf("DCDD: drive %d track %d sec %d "
                         "short write (%zu/%d)",
                         (int)(d - g_drv), d->current_track, sec,
                         w, DCDD_SECTOR_BYTES);
        }
        fflush(d->fp);
    } else {
        trace_printf("DCDD: drive %d track %d sec %d seek failed",
                     (int)(d - g_drv), d->current_track, sec);
    }
}

static void flush_all(void) {
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) flush_sector(&g_drv[i]);
}

static uint8_t dcdd_port_in(uint8_t port) {
    if (g_selected < 0) return 0xFF;
    dcdd_drive_t *d = &g_drv[g_selected];

    switch (port) {
    case 0x08: {  /* DRVSTAT */
        if (!d->mounted) {
            /* Selected drive has no media. On real Altair hardware
             * this hangs the BIOS - the drive electronics never
             * assert "selected" so the DSKEN bit (3) never clears
             * and the BIOS's tight poll at BCF1-BCFE in the cpm48k
             * BIOS has no timeout. We deliberately return all bits
             * clear so the BIOS exits its DSKEN poll, proceeds to
             * read sector data (which returns 0xFF garbage from
             * port 0A below), fails its checksum, and bails to
             * BDOS with "Bdos Err On X:" instead of locking the
             * system. The user can still produce the real-hardware
             * hang by stepping into an unmounted drive with the
             * BIOS port-08 logic; we just don't propagate it. */
            return 0x00;
        }
        uint8_t s = 0xFF;
        s &= (uint8_t)~ST_MOVEOK;            /* head motion instant */
        if (d->head_loaded)         s &= (uint8_t)~ST_HDSTAT;
        s &= (uint8_t)~ST_DSKEN;             /* drive selected */
        if (g_interrupts_enabled)   s &= (uint8_t)~ST_INTEN;
        if (d->current_track == 0)  s &= (uint8_t)~ST_TRACK0;
        if (d->head_loaded)         s &= (uint8_t)~ST_NRDA;
        /* sENWD: write-data ready. Asserted (active-low = 0) whenever
         * cWRTEN is armed; the BIOS writes 138 bytes per sector (137
         * payload + 1 trailing byte that the on-disk format doesn't
         * store), so we can't gate on data_offset < 137 - that would
         * starve the BIOS on the trailer byte. The port_out(0A) path
         * silently discards bytes past 137 instead. */
        if (d->head_loaded && d->write_enabled) {
            s &= (uint8_t)~ST_ENWD;
        }
        return s;
    }
    case 0x09: {  /* DRVSEC */
        if (!d->mounted) {
            /* Unmounted drive: run the same pulse model so any
             * sector-position polling loop terminates rather than
             * hanging after the DSKEN trick lets the BIOS in. The
             * BIOS will see a plausible-looking sector pulse and
             * proceed to read; the read returns 0xFF garbage that
             * fails the BIOS's checksum verify. */
            d->phase = (d->phase + 1) & 0x03;
            if (d->phase == 0) {
                d->sector_counter = (d->sector_counter + 1) & 0x1F;
                d->data_offset = 0;
            }
            uint8_t v = (uint8_t)((d->sector_counter << 1) & 0x3E);
            if (d->phase != 0) v |= 0x01;
            return v;
        }
        if (!d->head_loaded) return 0xFF;
        /* Pulse model: bit 0 (sNEWSEC) is HIGH for 3/4 of polls and
         * LOW for 1/4, simulating the brief sector-boundary pulse.
         * The BIOS waits for HIGH then LOW (rising-then-falling edge);
         * we advance sector_counter on each HIGH->LOW transition so
         * the BIOS sees a fresh sector number every cycle. */
        d->phase = (d->phase + 1) & 0x03;
        if (d->phase == 0) {
            /* About to report LOW (boundary) - new sector under head. */
            flush_sector(d);
            d->sector_counter = (d->sector_counter + 1) & 0x1F;
            d->data_offset = 0;
        }
        uint8_t v = (uint8_t)((d->sector_counter << 1) & 0x3E);
        if (d->phase != 0) v |= 0x01;     /* between boundaries: HIGH */
        return v;
    }
    case 0x0A: {  /* DRVDATA */
        if (!d->mounted || !d->head_loaded) return 0xFF;
        if (!ensure_track_loaded(d)) return 0xFF;
        int sec = d->sector_counter;
        if (d->data_offset >= DCDD_SECTOR_BYTES) return 0xFF;
        if (d->data_offset == 0)        /* first byte: a sector read starts */
            da_access(DA_DCDD, g_selected, DA_READ, d->current_track,
                      0, sec, -1, 0);
        uint8_t b = d->track_buf[sec * DCDD_SECTOR_BYTES + d->data_offset];
        d->data_offset++;
        return b;
    }
    }
    return 0xFF;
}

static void dcdd_port_out(uint8_t port, uint8_t val) {
    switch (port) {
    case 0x08:  /* DRVSLCT */
        flush_all();
        if (val & 0x80) {
            g_selected = -1;
        } else {
            int n = val & 0x0F;
            if (n < DCDD_NUM_DRIVES) g_selected = n;
            else                     g_selected = -1;
            if (g_selected >= 0) da_select(DA_DCDD, g_selected);
        }
        return;
    case 0x09: {  /* DRVCMD */
        if (g_selected < 0) return;
        dcdd_drive_t *d = &g_drv[g_selected];
        if (val & (CMD_STEPI | CMD_STEPO | CMD_HDUNLD)) flush_sector(d);
        if (val & CMD_STEPI) {
            if (d->tracks_per_disk > 0 &&
                d->current_track < d->tracks_per_disk - 1) {
                d->current_track++;
                d->track_loaded = 0;
            }
        }
        if (val & CMD_STEPO) {
            if (d->current_track > 0) {
                d->current_track--;
                d->track_loaded = 0;
            }
        }
        if (val & (CMD_STEPI | CMD_STEPO))
            da_seek(DA_DCDD, g_selected, d->current_track);
        if (val & CMD_HDLOAD) { d->head_loaded = 1; }
        if (val & CMD_HDUNLD) {
            d->head_loaded = 0;
            d->sector_counter = 0;
            d->data_offset = 0;
        }
        if (val & CMD_INTEN)  g_interrupts_enabled = 1;
        if (val & CMD_INTDIS) g_interrupts_enabled = 0;
        /* CMD_HCSON: head current reduction at track >=43, ignored */
        if (val & CMD_WRTEN)  d->write_enabled = 1;
        return;
    }
    case 0x0A: {  /* DRVDATA write */
        if (g_selected < 0) return;
        dcdd_drive_t *d = &g_drv[g_selected];
        if (!d->mounted || !d->head_loaded || !d->write_enabled) return;
        if (d->readonly) {
            /* Silently swallow on R/O drives. One trace line per attempt
             * is enough to surface "why didn't my write land" without
             * spamming the console. */
            trace_printf("DCDD: drive %d write ignored (R/O)", g_selected);
            return;
        }
        /* Make sure the surrounding 31 sectors are in our track buffer
         * before we modify this one; without this we'd flush garbage
         * (uninitialized track_buf bytes) for the sectors we didn't
         * touch. */
        if (!ensure_track_loaded(d)) return;
        if (d->data_offset >= DCDD_SECTOR_BYTES) return;     /* overrun */

        int sec = d->sector_counter;
        d->track_buf[sec * DCDD_SECTOR_BYTES + d->data_offset] = val;
        d->data_offset++;
        d->dirty_sec = sec;

        /* A full 137-byte sector can go out now; shorter writes (8MB
         * system-format sectors) are flushed when the head moves on.
         * cWRTEN stays armed (sticky) so the BIOS can stream more
         * sectors without re-issuing the command. */
        if (d->data_offset == DCDD_SECTOR_BYTES) flush_sector(d);
        return;
    }
    }
}

static void dcdd_reset(void) {
    flush_all();
    g_selected = -1;
    g_interrupts_enabled = 0;
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        g_drv[i].dirty_sec = -1;
        g_drv[i].current_track = 0;
        g_drv[i].head_loaded = 0;
        g_drv[i].sector_counter = 0;
        g_drv[i].phase = 0;
        g_drv[i].data_offset = 0;
        g_drv[i].write_enabled = 0;
        g_drv[i].track_loaded = 0;
    }
}

static void dcdd_shutdown(void) {
    flush_all();
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        if (g_drv[i].fp) { fclose(g_drv[i].fp); g_drv[i].fp = NULL; }
        free(g_drv[i].path);
        g_drv[i].path = NULL;
        g_drv[i].mounted = 0;
    }
}

/* ---- Snapshot save/restore ------------------------------------------- */
/* Per-drive state preserved across MON> SAVE / RESTORE. Includes both
 * mount state (which disk image is loaded on each drive, R/O flag)
 * AND runtime state (head position, sector counter, etc.) so a snapshot
 * captures the complete drive subsystem, not just what was happening
 * mid-instruction. The track buffer (cached sector data) is NOT
 * snapshotted - it's invalidated on restore and lazy-reloaded from
 * the host file on the next port access. */

#define DCDD_SNAPSHOT_VERSION 2

/* Helpers for length-prefixed string I/O in the snapshot. Length is
 * a little-endian u16; 0 means "no string" (drive not mounted). */
static void put_lpstr(FILE *f, const char *s) {
    uint16_t n = (s && *s) ? (uint16_t)strlen(s) : 0;
    fputc(n & 0xFF, f);
    fputc((n >> 8) & 0xFF, f);
    if (n > 0) fwrite(s, 1, n, f);
}

static int get_lpstr(FILE *f, char *buf, size_t cap) {
    int lo = fgetc(f);
    int hi = fgetc(f);
    if (lo < 0 || hi < 0) return -1;
    uint16_t n = (uint16_t)(lo | (hi << 8));
    if (n >= cap) {
        /* Read and discard the oversize string so the stream stays
         * aligned, then signal failure. */
        for (uint16_t i = 0; i < n; i++) (void)fgetc(f);
        buf[0] = 0;
        return -1;
    }
    if (n > 0 && fread(buf, 1, n, f) != n) return -1;
    buf[n] = 0;
    return (int)n;
}

static void dcdd_serialize(FILE *f) {
    flush_all();   /* the image file must hold everything the snapshot implies */
    /* Header: version (LE uint16) + global state. */
    fputc(DCDD_SNAPSHOT_VERSION & 0xFF, f);
    fputc((DCDD_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    /* g_selected is -1..3; store as unsigned byte, 0xFF for -1. */
    fputc((g_selected < 0) ? 0xFF : (g_selected & 0xFF), f);
    fputc(g_interrupts_enabled ? 1 : 0, f);
    /* Per-drive block (variable size because of the mount path):
     *   u8           mounted
     *   u8           readonly
     *   lpstr        full host path (or empty if not mounted)
     *   u16          current_track
     *   u8           head_loaded
     *   u8           sector_counter
     *   u8           phase
     *   u8           data_offset
     *   u8           write_enabled
     */
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        dcdd_drive_t *d = &g_drv[i];
        fputc(d->mounted  ? 1 : 0, f);
        fputc(d->readonly ? 1 : 0, f);
        put_lpstr(f, d->mounted ? d->path : "");
        fputc(d->current_track & 0xFF, f);
        fputc((d->current_track >> 8) & 0xFF, f);
        fputc(d->head_loaded ? 1 : 0, f);
        fputc(d->sector_counter & 0xFF, f);
        fputc(d->phase & 0xFF, f);
        fputc(d->data_offset & 0xFF, f);
        fputc(d->write_enabled ? 1 : 0, f);
    }
}

static void dcdd_deserialize(FILE *f) {
    int lo = fgetc(f);
    int hi = fgetc(f);
    if (lo < 0 || hi < 0) {
        fprintf(stderr, "dcdd: snapshot truncated reading version\n");
        return;
    }
    int version = lo | (hi << 8);
    if (version != DCDD_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "dcdd: snapshot version %d unsupported (this build knows %d); "
            "drive state left unchanged\n",
            version, DCDD_SNAPSHOT_VERSION);
        return;
    }
    int sel = fgetc(f);
    int ien = fgetc(f);
    if (sel < 0 || ien < 0) return;
    g_selected = (sel == 0xFF) ? -1 : (sel & 0x07);
    g_interrupts_enabled = ien ? 1 : 0;
    int mount_changed = 0;
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        int mnt = fgetc(f);
        int ro  = fgetc(f);
        if (mnt < 0 || ro < 0) {
            fprintf(stderr,
                "dcdd: snapshot truncated at drive %c\n", 'A' + i);
            return;
        }
        char path[1024];
        if (get_lpstr(f, path, sizeof path) < 0) {
            fprintf(stderr,
                "dcdd: bad mount path for drive %c (too long or short)\n",
                'A' + i);
            return;
        }
        int t_lo = fgetc(f);
        int t_hi = fgetc(f);
        int hl   = fgetc(f);
        int sc   = fgetc(f);
        int ph   = fgetc(f);
        int doff = fgetc(f);
        int we   = fgetc(f);
        if (we < 0) {
            fprintf(stderr,
                "dcdd: snapshot truncated at drive %c\n", 'A' + i);
            return;
        }

        /* Reconcile mount state with what the snapshot wants. */
        dcdd_drive_t *d = &g_drv[i];
        if (!mnt) {
            /* Snapshot says unmounted - ensure current state matches. */
            if (d->mounted) {
                char err[256];
                if (dcdd_unmount(i, err, sizeof err) == 0) mount_changed = 1;
                else fprintf(stderr, "dcdd: drive %c: %s\n", 'A' + i, err);
            }
        } else {
            /* Snapshot says mounted to `path`. If currently mounted to
             * something else, unmount first; then mount the snapshot's
             * image. If already mounted to the same path, skip the
             * mount churn. */
            int need_mount = 1;
            if (d->mounted && d->path && strcmp(d->path, path) == 0
                && (d->readonly ? 1 : 0) == (ro ? 1 : 0)) {
                need_mount = 0;
            }
            if (need_mount) {
                if (d->mounted) {
                    char err[256];
                    (void)dcdd_unmount(i, err, sizeof err);
                }
                char err[256];
                if (dcdd_mount(i, path, ro, err, sizeof err) != 0) {
                    fprintf(stderr,
                        "dcdd: drive %c: mount '%s' failed: %s\n",
                        'A' + i, path, err);
                    /* Keep going - the runtime fields below will be
                     * applied only if the drive ends up mounted, so a
                     * mount failure leaves the drive empty and the
                     * later block-state writes are silently dropped. */
                } else {
                    mount_changed = 1;
                }
            }
        }

        /* Runtime state - only apply if the drive ended up mounted
         * (mount could have failed above, leaving d->mounted == 0). */
        if (d->mounted) {
            flush_sector(d);   /* pending write belongs to the pre-restore position */
            d->current_track  = (t_lo | (t_hi << 8)) & 0x7FF;
            d->head_loaded    = hl ? 1 : 0;
            d->sector_counter = sc & 0x1F;
            d->phase          = ph & 0x03;
            d->data_offset    = doff & 0xFF;
            d->write_enabled  = we ? 1 : 0;
            d->track_loaded   = 0;
        }
    }
    /* Sync the persisted DCDD.disks.cnf with the post-restore mount
     * state so a later cpmemu restart matches what's in memory. */
    if (mount_changed) dcdd_persist();
}

static s100_card_t dcdd_card = {
    .name        = "Altair 88-DCDD",
    .reset       = dcdd_reset,
    .shutdown    = dcdd_shutdown,
    .port_in     = dcdd_port_in,
    .port_out    = dcdd_port_out,
    .serialize   = dcdd_serialize,
    .deserialize = dcdd_deserialize,
};

/* Snprintf-into-buffer helper that's safe with a NULL buffer. */
static void set_err(char *buf, size_t len, const char *fmt, ...) {
    if (!buf || !len) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, len, fmt, ap);
    va_end(ap);
}

int dcdd_mount(int idx, const char *path,
               int force_readonly,
               char *err_buf, size_t err_len) {
    if (idx < 0 || idx >= DCDD_NUM_DRIVES) {
        set_err(err_buf, err_len, "bad drive index %d", idx);
        return -1;
    }
    if (!path || !*path) {
        set_err(err_buf, err_len, "empty path");
        return -1;
    }

    /* Resolve a bare filename against the configured PATH prefix. */
    char *full_path = NULL;
    int has_sep = strchr(path, '\\') || strchr(path, '/') ||
                  (path[0] && path[1] == ':');
    if (!has_sep && g_config.dcdd_path_prefix) {
        size_t plen = strlen(g_config.dcdd_path_prefix);
        size_t vlen = strlen(path);
        full_path = (char *)malloc(plen + vlen + 1);
        if (!full_path) { set_err(err_buf, err_len, "out of memory"); return -1; }
        memcpy(full_path, g_config.dcdd_path_prefix, plen);
        memcpy(full_path + plen, path, vlen + 1);
    } else {
        full_path = _strdup(path);
        if (!full_path) { set_err(err_buf, err_len, "out of memory"); return -1; }
    }

    /* Duplicate-mount detection: same image on another slot? */
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        if (i == idx) continue;
        if (g_drv[i].mounted && g_drv[i].path &&
            strcmp(g_drv[i].path, full_path) == 0) {
            set_err(err_buf, err_len,
                    "'%s' already mounted on drive %c",
                    full_path, 'A' + i);
            free(full_path);
            return -1;
        }
    }

    /* If something is already on this slot, close it first. */
    dcdd_drive_t *d = &g_drv[idx];
    flush_sector(d);
    d->dirty_sec = -1;
    if (d->fp) { fclose(d->fp); d->fp = NULL; }
    free(d->path); d->path = NULL;
    d->mounted = 0;
    d->track_loaded = 0;
    d->current_track = 0;
    d->head_loaded = 0;

    int readonly = force_readonly;
    const char *mode = readonly ? "rb" : "r+b";
    d->fp = fopen(full_path, mode);
    if (!d->fp && !readonly) {
        /* Fall back to read-only if read/write open failed. */
        d->fp = fopen(full_path, "rb");
        readonly = 1;
    }
    if (!d->fp) {
        set_err(err_buf, err_len, "cannot open '%s'", full_path);
        free(full_path);
        return -1;
    }

    /* Validate geometry. Each track is 32 sectors x 137 bytes = 4,384
     * bytes. Accepted:
     *   - 77-track 8" floppy: 337,568 bytes (FDC+ images in the wild
     *     carry a 96-byte trailer, 337,664, which still truncates to 77)
     *   - 2048-track FDC+ "8Mb Altair 8 inch" drive: 8,978,432 bytes.
     *     Same sector formats as the floppy; system-format sectors
     *     recur wherever (track & 7Fh) < 6. 8Mb CP/M expects these on
     *     drives A/B and floppies on C/D - not enforced here, matching
     *     real hardware (the BIOS's DPH decides).
     * Minidisks (75K) and corrupt/truncated images fail this check. */
    fseek(d->fp, 0, SEEK_END);
    long size = ftell(d->fp);
    fseek(d->fp, 0, SEEK_SET);
    int tracks = (int)(size / DCDD_TRACK_BYTES);
    if (tracks != DCDD_FLOPPY_TRACKS && tracks != DCDD_8MB_TRACKS) {
        set_err(err_buf, err_len,
                "'%s': illegal disk image format "
                "(%ld bytes, %d tracks; expected %d-track 8\" floppy "
                "or %d-track 8Mb drive)",
                full_path, size, tracks, DCDD_FLOPPY_TRACKS, DCDD_8MB_TRACKS);
        fclose(d->fp); d->fp = NULL;
        free(full_path);
        return -1;
    }

    d->tracks_per_disk = tracks;
    d->readonly = readonly;
    d->mounted = 1;
    d->path = full_path;       /* take ownership */
    return 0;
}

int dcdd_unmount(int idx, char *err_buf, size_t err_len) {
    if (idx < 0 || idx >= DCDD_NUM_DRIVES) {
        set_err(err_buf, err_len, "bad drive index %d", idx);
        return -1;
    }
    dcdd_drive_t *d = &g_drv[idx];
    if (!d->mounted) return 0;     /* already unmounted, no-op */

    flush_sector(d);

    if (d->fp) { fclose(d->fp); d->fp = NULL; }
    free(d->path); d->path = NULL;
    d->mounted = 0;
    d->track_loaded = 0;
    d->tracks_per_disk = 0;
    d->current_track = 0;
    d->head_loaded = 0;
    d->sector_counter = 0;
    d->phase = 0;
    d->data_offset = 0;
    d->write_enabled = 0;
    return 0;
}

void dcdd_get_info(int idx, dcdd_drive_info_t *out) {
    if (!out) return;
    if (idx < 0 || idx >= DCDD_NUM_DRIVES) {
        memset(out, 0, sizeof *out);
        return;
    }
    dcdd_drive_t *d = &g_drv[idx];
    out->mounted         = d->mounted;
    out->path            = d->mounted ? d->path : NULL;
    out->readonly        = d->readonly;
    out->tracks_per_disk = d->tracks_per_disk;
    out->current_track   = d->current_track;
    out->head_loaded     = d->head_loaded;
}

const char *dcdd_get_path_prefix(void) {
    return g_config.dcdd_path_prefix;
}

const char *dcdd_display_path(int idx) {
    if (idx < 0 || idx >= DCDD_NUM_DRIVES) return NULL;
    dcdd_drive_t *d = &g_drv[idx];
    if (!d->mounted || !d->path) return NULL;
    const char *p = d->path;
    const char *prefix = g_config.dcdd_path_prefix;
    if (prefix && *prefix) {
        size_t plen = strlen(prefix);
        if (strncmp(p, prefix, plen) == 0) p += plen;
    }
    return p;
}

void dcdd_persist(void) {
    if (!g_config.dcdd_state_file) {
        static int warned = 0;
        if (!warned) {
            fprintf(stderr,
                    "dcdd: no [DCDD] entries in any loaded CNF; "
                    "MOUNT/UNMOUNT changes are in-memory only and "
                    "will not survive a cpmemu restart.\n");
            warned = 1;
        }
        return;
    }

    FILE *f = fopen(g_config.dcdd_state_file, "w");
    if (!f) {
        fprintf(stderr,
                "dcdd: cannot rewrite '%s' for persistence\n",
                g_config.dcdd_state_file);
        return;
    }

    fputs("# DCDD disk mount state - autogenerated by cpmemu's MON> DCDD\n", f);
    fputs("# commands. Manual comments and formatting will be lost on the\n", f);
    fputs("# next MOUNT/UNMOUNT. All disk image files must live in the\n", f);
    fputs("# PATH= folder below; DRIVE_X values are bare filenames.\n", f);
    fputs("\n", f);
    fputs("[DCDD]\n", f);

    if (g_config.dcdd_path_prefix && *g_config.dcdd_path_prefix) {
        fprintf(f, "PATH    = %s\n", g_config.dcdd_path_prefix);
    }

    /* Drive lines. PATH= prefix stripping is done by dcdd_display_path
     * so the file lists bare filenames (matches the user's "all images
     * in one folder" convention). */
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        const char *p = dcdd_display_path(i);
        if (p) fprintf(f, "DRIVE_%c = %s\n", 'A' + i, p);
    }

    /* Comma-separated R/O list. */
    char ro[16] = "";
    int rolen = 0;
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        dcdd_drive_info_t info;
        dcdd_get_info(i, &info);
        if (info.mounted && info.readonly) {
            if (rolen > 0) ro[rolen++] = ',';
            ro[rolen++] = (char)('A' + i);
        }
    }
    if (rolen > 0) {
        ro[rolen] = 0;
        fprintf(f, "READONLY = %s\n", ro);
    }

    fclose(f);
}

/* Drive list for the disk activity view (DISK_DISPLAY.md section 5). */
static int dcdd_da_list(da_drive_t *out, int max) {
    int n = 0;
    for (int i = 0; i < DCDD_NUM_DRIVES && n < max; i++) {
        dcdd_drive_t *d = &g_drv[i];
        da_drive_t *o = &out[n++];
        memset(o, 0, sizeof *o);
        snprintf(o->label, sizeof o->label, "%c:", 'A' + i);
        o->unit    = i;
        o->kind    = (d->tracks_per_disk > DCDD_FLOPPY_TRACKS) ? DA_KIND_HARD
                                                               : DA_KIND_8IN;
        o->cyls    = d->mounted ? d->tracks_per_disk : DCDD_FLOPPY_TRACKS;
        o->heads   = 1;
        o->spt     = DCDD_SECTORS_PER;
        o->secsize = DCDD_SECTOR_BYTES;
        o->mounted = d->mounted;
        o->ro      = d->readonly;
        const char *p = dcdd_display_path(i);
        snprintf(o->name, sizeof o->name, "%s", p ? p : "");
    }
    return n;
}

void dcdd_init(void) {
    static const uint8_t dcdd_ports[] = { 0x08, 0x09, 0x0A };
    s100_register(&dcdd_card, dcdd_ports, sizeof dcdd_ports, 0, 0);
    da_register(DA_DCDD, "MITS 88-DCDD", dcdd_da_list);

    for (int i = 0; i < DCDD_NUM_DRIVES; i++) g_drv[i].dirty_sec = -1;

    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        if (!g_config.dcdd_drive_path[i]) continue;
        int ro = (g_config.dcdd_readonly_mask >> i) & 1;
        char err[256];
        if (dcdd_mount(i, g_config.dcdd_drive_path[i], ro, err, sizeof err) == 0) {
            dcdd_drive_info_t info;
            dcdd_get_info(i, &info);
            log_status("dcdd: drive %c: mounted '%s' (%d tracks)%s\n",
                       'A' + i, dcdd_display_path(i), info.tracks_per_disk,
                       info.readonly ? " [R/O]" : "");
        } else {
            fprintf(stderr, "dcdd: drive %c: %s\n", 'A' + i, err);
        }
    }

    if (g_config.dcdd_state_file) {
        log_status("dcdd: persistence file = %s\n",
                   g_config.dcdd_state_file);
    }
}
