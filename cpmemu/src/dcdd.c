#include "dcdd.h"
#include "s100.h"
#include "config.h"
#include "trace.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

#define DCDD_NUM_DRIVES   4
#define DCDD_SECTORS_PER  32
#define DCDD_SECTOR_BYTES 137
#define DCDD_TRACK_BYTES  (DCDD_SECTORS_PER * DCDD_SECTOR_BYTES)
#define DCDD_FLOPPY_TRACKS 77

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

static uint8_t dcdd_port_in(uint8_t port) {
    if (g_selected < 0) return 0xFF;
    dcdd_drive_t *d = &g_drv[g_selected];

    switch (port) {
    case 0x08: {  /* DRVSTAT */
        if (!d->mounted) return 0xFF;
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
        if (!d->mounted || !d->head_loaded) return 0xFF;
        /* Pulse model: bit 0 (sNEWSEC) is HIGH for 3/4 of polls and
         * LOW for 1/4, simulating the brief sector-boundary pulse.
         * The BIOS waits for HIGH then LOW (rising-then-falling edge);
         * we advance sector_counter on each HIGH->LOW transition so
         * the BIOS sees a fresh sector number every cycle. */
        d->phase = (d->phase + 1) & 0x03;
        if (d->phase == 0) {
            /* About to report LOW (boundary) - new sector under head. */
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
        if (val & 0x80) {
            g_selected = -1;
        } else {
            int n = val & 0x0F;
            if (n < DCDD_NUM_DRIVES) g_selected = n;
            else                     g_selected = -1;
        }
        return;
    case 0x09: {  /* DRVCMD */
        if (g_selected < 0) return;
        dcdd_drive_t *d = &g_drv[g_selected];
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

        if (d->data_offset == DCDD_SECTOR_BYTES) {
            /* Sector complete - flush the 137 bytes to file.
             * cWRTEN stays armed (sticky) so the BIOS can stream more
             * sectors without re-issuing the command. */
            long off = (long)d->current_track * DCDD_TRACK_BYTES
                     + sec * DCDD_SECTOR_BYTES;
            if (fseek(d->fp, off, SEEK_SET) == 0) {
                size_t w = fwrite(d->track_buf + sec * DCDD_SECTOR_BYTES,
                                  1, DCDD_SECTOR_BYTES, d->fp);
                if (w != DCDD_SECTOR_BYTES) {
                    trace_printf("DCDD: drive %d track %d sec %d "
                                 "short write (%zu/%d)",
                                 g_selected, d->current_track, sec,
                                 w, DCDD_SECTOR_BYTES);
                }
                fflush(d->fp);
            } else {
                trace_printf("DCDD: drive %d track %d sec %d seek failed",
                             g_selected, d->current_track, sec);
            }
        }
        return;
    }
    }
}

static void dcdd_reset(void) {
    g_selected = -1;
    g_interrupts_enabled = 0;
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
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
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        if (g_drv[i].fp) { fclose(g_drv[i].fp); g_drv[i].fp = NULL; }
        free(g_drv[i].path);
        g_drv[i].path = NULL;
        g_drv[i].mounted = 0;
    }
}

static s100_card_t dcdd_card = {
    .name     = "DCDD",
    .reset    = dcdd_reset,
    .shutdown = dcdd_shutdown,
    .port_in  = dcdd_port_in,
    .port_out = dcdd_port_out,
};

static void mount_drive(int idx, const char *path, int readonly) {
    dcdd_drive_t *d = &g_drv[idx];

    /* Same image already mounted on a different drive? CP/M and the
     * BIOS happily walk DPHs assuming each drive points at distinct
     * media; mounting one file twice corrupts whichever drive is
     * written first. Refuse the second mount, leave the prior one. */
    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        if (i == idx) continue;
        if (g_drv[i].mounted && g_drv[i].path &&
            strcmp(g_drv[i].path, path) == 0) {
            fprintf(stderr,
                    "dcdd: drive %c: '%s' is already mounted on drive %c; "
                    "drive %c left unmounted\n",
                    'A' + idx, path, 'A' + i, 'A' + idx);
            return;
        }
    }

    const char *mode = readonly ? "rb" : "r+b";
    d->fp = fopen(path, mode);
    if (!d->fp && !readonly) {
        /* Fall back to read-only if read/write open failed. */
        d->fp = fopen(path, "rb");
        readonly = 1;
    }
    if (!d->fp) {
        fprintf(stderr,
                "dcdd: drive %c: cannot open '%s'; drive unmounted\n",
                'A' + idx, path);
        return;
    }

    /* Derive geometry from file size. Floppy = 77 tracks (337,408
     * bytes), 8MB HDD = 2048 tracks (8,978,432 bytes). The on-disk
     * stride is uniform 32 sectors x 137 bytes per track for both. */
    fseek(d->fp, 0, SEEK_END);
    long size = ftell(d->fp);
    fseek(d->fp, 0, SEEK_SET);
    int tracks = (int)(size / DCDD_TRACK_BYTES);
    if (tracks < 1) {
        fprintf(stderr,
                "dcdd: drive %c: '%s' too small (%ld bytes); unmounted\n",
                'A' + idx, path, size);
        fclose(d->fp);
        d->fp = NULL;
        return;
    }

    /* HDD images use a different BIOS write protocol than 8" floppies
     * (134-byte sector writes for system tracks; a logical-vs-physical
     * track mapping we don't yet model). Forcing R/O on HDD images
     * keeps boot+read working without risking write corruption. Lift
     * once HDD writes are properly implemented. */
    if (tracks > DCDD_FLOPPY_TRACKS && !readonly) {
        fprintf(stderr,
                "dcdd: drive %c: '%s' looks like an HDD image "
                "(%d tracks); forcing R/O - writes deferred to a "
                "future phase\n",
                'A' + idx, path, tracks);
        fclose(d->fp);
        d->fp = fopen(path, "rb");
        if (!d->fp) {
            fprintf(stderr, "dcdd: drive %c: could not reopen R/O\n",
                    'A' + idx);
            return;
        }
        readonly = 1;
    }

    d->tracks_per_disk = tracks;
    d->readonly = readonly;
    d->mounted = 1;
    free(d->path);
    d->path = _strdup(path);

    log_status("dcdd: drive %c: mounted '%s' (%d tracks)%s\n",
               'A' + idx, path, tracks, readonly ? " [R/O]" : "");
}

void dcdd_init(void) {
    static const uint8_t dcdd_ports[] = { 0x08, 0x09, 0x0A };
    s100_register(&dcdd_card, dcdd_ports, sizeof dcdd_ports, 0, 0);

    for (int i = 0; i < DCDD_NUM_DRIVES; i++) {
        if (!g_config.dcdd_drive_path[i]) continue;
        int ro = (g_config.dcdd_readonly_mask >> i) & 1;
        mount_drive(i, g_config.dcdd_drive_path[i], ro);
    }
}
