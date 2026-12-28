/* tarbell.c - Tarbell 1011D single-density floppy controller
 * (VDM1_CARD.md phase 4).
 *
 * Modelled on z80pack's iodevices/tarbell_fdc.c (Copyright (C) 2014-2019
 * Udo Munk, MIT licence; bug fixes by Mike Douglas), which the z80pack
 * Tarbell CP/M disks are known to boot with. The ports, from TARBELL_BASE
 * (F8):
 *   +0  in: FD1771 status          out: command
 *   +1  in/out: track register
 *   +2  in/out: sector register
 *   +3  in/out: data
 *   +4  in: wait - bit 7 = 1 while a read or write wants data (DRQ),
 *           0 when the command is done
 *       out: extended command - bits 4-5, inverted, pick the drive
 * The 1771 is modelled at the level the BIOSes use: restore, seek, step,
 * read and write one sector, read address, write (format) track, force
 * interrupt. Data moves at once; there is no index pulse or head timing.
 *
 * Disks are 256,256-byte images (77 tracks x 26 sectors x 128 bytes) in
 * TARBELL_DISKS_DIR, opened for each sector. A file the host will not let
 * us write reads as write-protected (status 40). Format writes the sectors
 * of a track into the image; track 0 starts a new image.
 *
 * The boot ROM (32 bytes, the same as z80pack's) shows at 0000-001F after
 * power-on and every reset until the CPU reads an address above 001F
 * (memory.h g_tarbell_rom). It reads track 0 sector 1 of drive A into
 * 0000 and jumps to 007D. */

#include "tarbell.h"
#include "s100.h"
#include "memory.h"
#include "config.h"
#include "disk_activity.h"
#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#endif
#include "plat.h"

#define T_SECSZ   128
#define T_SPT     26
#define T_TRK     77
#define T_IMGSZ   (T_TRK * T_SPT * T_SECSZ)       /* 256256 */

#define T_IDLE    0
#define T_READ    1
#define T_WRITE   2
#define T_READADR 3
#define T_WRTTRK  4

#define TARBELL_SNAPSHOT_VERSION 1

/* z80pack's bootstrap ROM. */
static const uint8_t k_boot_rom[32] = {
    0xdb, 0xfc, 0xaf, 0x6f, 0x67, 0x3c, 0xd3, 0xfa,
    0x3e, 0x8c, 0xd3, 0xf8, 0xdb, 0xfc, 0xb7, 0xf2,
    0x19, 0x00, 0xdb, 0xfb, 0x77, 0x23, 0xc3, 0x0c,
    0x00, 0xdb, 0xf8, 0xb7, 0xca, 0x7d, 0x00, 0x76
};

static struct {
    uint8_t  base;
    int      rom;                   /* TARBELL_ROM */
    uint8_t  stat, track, sec;
    int      disk;                  /* 0-3 */
    int      state;
    int      dcnt;
    int      stepdir;
    uint8_t  buf[T_SECSZ];
    FILE    *f;                     /* open during a sector write / format */
    int      wrtstat, bcnt, secs;   /* format track */
    char     dir[520];
    char    *drive[TARBELL_NUM_DRIVES];
} tb;

/* ------------------------------------------------------------ files */

static void image_path(int d, char *out, size_t n) {
    if (tb.dir[0]) snprintf(out, n, "%s/%s", tb.dir, tb.drive[d]);
    else           snprintf(out, n, "%s", tb.drive[d]);
}

/* Open drive d's image for a sector at the current track/sector. Sets the
 * status and returns NULL on failure. */
static FILE *open_sector(int d, int write) {
    if (tb.track >= T_TRK || tb.sec < 1 || tb.sec > T_SPT) {
        tb.stat = 0x10;                       /* record not found */
        return NULL;
    }
    if (d < 0 || d >= TARBELL_NUM_DRIVES || !tb.drive[d]) {
        tb.stat = 0x80;                       /* not ready */
        return NULL;
    }
    char path[600];
    image_path(d, path, sizeof path);
    FILE *f = fopen(path, write ? "r+b" : "rb");
    if (!f) {
        FILE *r = write ? fopen(path, "rb") : NULL;
        if (r) { fclose(r); tb.stat = 0x40; } /* write protected */
        else   tb.stat = 0x80;                /* not ready */
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0 || ftell(f) != T_IMGSZ) {
        fclose(f);
        tb.stat = 0x80;                       /* not an 8" SSSD image */
        return NULL;
    }
    long pos = ((long)tb.track * T_SPT + tb.sec - 1) * T_SECSZ;
    if (fseek(f, pos, SEEK_SET) != 0) {
        fclose(f);
        tb.stat = 0x10;
        return NULL;
    }
    return f;
}

static void close_file(void) {
    if (tb.f) { fclose(tb.f); tb.f = NULL; }
}

/* ------------------------------------------------------------ the 1771 */

static void type1_status(void) {
    tb.stat = tb.track < T_TRK ? 0x00 : 0x10; /* seek error */
    if (tb.track == 0) tb.stat |= 0x04;       /* track 0 */
    da_seek(DA_TARBELL, tb.disk, tb.track);
}

static void cmd_out(uint8_t v) {
    close_file();                             /* a new command ends the last */
    if ((v & 0xF0) == 0x00) {                 /* restore */
        if (tb.track != 0) tb.stepdir = -1;
        tb.track = 0;
        tb.state = T_IDLE;
        type1_status();
    } else if ((v & 0xF0) == 0x10) {          /* seek: the track is in data */
        tb.state = T_IDLE;
        type1_status();
    } else if ((v & 0xE0) == 0x20) {          /* step, last direction */
        tb.track = (uint8_t)(tb.track + tb.stepdir);
        tb.state = T_IDLE;
        type1_status();
    } else if ((v & 0xE0) == 0x40) {          /* step in */
        tb.stepdir = 1;
        if (v & 0x10) tb.track++;
        tb.state = T_IDLE;
        type1_status();
    } else if ((v & 0xE0) == 0x60) {          /* step out */
        tb.stepdir = -1;
        if (v & 0x10) tb.track--;
        tb.state = T_IDLE;
        type1_status();
    } else if ((v & 0xF0) == 0x80) {          /* read one sector */
        tb.state = T_READ; tb.dcnt = 0; tb.stat = 0;
    } else if ((v & 0xF0) == 0xA0) {          /* write one sector */
        tb.state = T_WRITE; tb.dcnt = 0; tb.stat = 0;
    } else if (v == 0xC4) {                   /* read address */
        tb.state = T_READADR; tb.dcnt = 0; tb.stat = 0;
    } else if ((v & 0xF0) == 0xF0) {          /* write track */
        tb.state = T_WRTTRK; tb.dcnt = 0; tb.stat = 0;
    } else if ((v & 0xF0) == 0xD0) {          /* force interrupt */
        tb.state = T_IDLE; tb.stat = 0;
    } else {
        /* Read / write multiple sectors and read track are not modelled
         * (z80pack's BIOSes do not use them): record not found. */
        trace_printf("TARBELL: command %02X not modelled", v);
        tb.state = T_IDLE;
        tb.stat = ((v & 0xF0) == 0x90 || (v & 0xF0) == 0xB0 ||
                   (v & 0xF0) == 0xE0) ? 0x10 : 0x08;
    }
}

static uint8_t data_in(void) {
    switch (tb.state) {
    case T_READ:
        if (tb.dcnt == 0) {
            FILE *f = open_sector(tb.disk, 0);
            if (!f) { tb.state = T_IDLE; return 0; }
            size_t got = fread(tb.buf, 1, T_SECSZ, f);
            fclose(f);
            if (got != T_SECSZ) { tb.state = T_IDLE; tb.stat = 0x10; return 0; }
            da_access(DA_TARBELL, tb.disk, DA_READ, tb.track, 0, tb.sec, -1, 0);
        }
        if (tb.dcnt == T_SECSZ - 1) { tb.state = T_IDLE; tb.stat = 0; }
        return tb.buf[tb.dcnt++];
    case T_READADR:
        if (tb.dcnt == 0) {
            memset(tb.buf, 0, 6);
            tb.buf[0] = tb.track;
            tb.buf[2] = tb.sec;
        }
        if (tb.dcnt == 5) { tb.state = T_IDLE; tb.stat = 0; }
        return tb.buf[tb.dcnt++];
    default:
        return 0;
    }
}

static void data_out(uint8_t v) {
    switch (tb.state) {
    case T_WRITE:
        if (tb.dcnt == 0) {
            tb.f = open_sector(tb.disk, 1);
            if (!tb.f) { tb.state = T_IDLE; return; }
        }
        tb.buf[tb.dcnt++] = v;
        if (tb.dcnt == T_SECSZ) {
            tb.state = T_IDLE;
            tb.stat = fwrite(tb.buf, 1, T_SECSZ, tb.f) == T_SECSZ ? 0 : 0x20;
            close_file();
            da_access(DA_TARBELL, tb.disk, DA_WRITE, tb.track, 0, tb.sec, -1, tb.stat);
        }
        break;

    case T_WRTTRK:
        if (tb.dcnt == 0) {
            if (tb.disk < 0 || tb.disk >= TARBELL_NUM_DRIVES || !tb.drive[tb.disk]) {
                tb.state = T_IDLE; tb.stat = 0x80; return;
            }
            char path[600];
            image_path(tb.disk, path, sizeof path);
            /* Track 0 starts a new image, as z80pack does. */
            tb.f = fopen(path, tb.track == 0 ? "w+b" : "r+b");
            if (!tb.f) {
                FILE *r = fopen(path, "rb");
                if (r) { fclose(r); tb.stat = 0x40; } else tb.stat = 0x80;
                tb.state = T_IDLE;
                return;
            }
            if (fseek(tb.f, (long)tb.track * T_SPT * T_SECSZ, SEEK_SET) != 0) {
                close_file(); tb.state = T_IDLE; tb.stat = 0x10; return;
            }
            tb.wrtstat = 1;
            tb.secs = 0;
        }
        tb.dcnt++;
        if (tb.wrtstat == 1) {                /* wait for the data mark */
            if (v == 0xFB) { tb.wrtstat = 2; tb.bcnt = 0; }
            return;
        }
        if (tb.wrtstat == 2) {
            if (v != 0xF7) {                  /* sector data until the CRC */
                if (tb.bcnt < T_SECSZ) tb.buf[tb.bcnt++] = v;
                return;
            }
            tb.secs++;
            tb.stat = fwrite(tb.buf, 1, (size_t)tb.bcnt, tb.f) == (size_t)tb.bcnt ? 0 : 0x20;
            tb.wrtstat = 1;
        }
        if (tb.secs == T_SPT) {
            tb.state = T_IDLE;
            close_file();
            da_access(DA_TARBELL, tb.disk, DA_FORMAT, tb.track, 0, 1, -1, tb.stat);
        }
        break;

    default:                                  /* the track number for a seek */
        if (tb.track != v) tb.stepdir = v < tb.track ? -1 : 1;
        tb.track = v;
        break;
    }
}

/* ------------------------------------------------------------ bus */

static uint8_t tb_port_in(uint8_t port) {
    switch ((uint8_t)(port - tb.base)) {
    case 0: return tb.stat;
    case 1: return tb.track;
    case 2: return tb.sec;
    case 3: return data_in();
    case 4: return tb.state == T_IDLE ? 0x00 : 0x80;
    default: return 0xFF;
    }
}

static void tb_port_out(uint8_t port, uint8_t v) {
    switch ((uint8_t)(port - tb.base)) {
    case 0: cmd_out(v); break;
    case 1: tb.track = v; break;
    case 2: tb.sec = v; break;
    case 3: data_out(v); break;
    case 4:
        tb.disk = (~v >> 4) & 3;
        da_select(DA_TARBELL, tb.disk);
        break;
    default: break;
    }
}

int tarbell_rom_fitted(void) { return g_config.tarbell_enabled && tb.rom; }

void tarbell_rom_arm(void) {
    if (tarbell_rom_fitted()) g_tarbell_rom = k_boot_rom;
}

static void tb_reset(void) {
    close_file();
    tb.stat = tb.track = tb.sec = 0;
    tb.disk = 0;
    tb.state = T_IDLE;
    tb.dcnt = 0;
    tarbell_rom_arm();
}

static const char *tb_status_line(void) {
    static char buf[200];
    snprintf(buf, sizeof buf, "drive %c, track %d, sector %d, status %02X%s; "
             "boot ROM %s",
             'A' + tb.disk, tb.track, tb.sec, tb.stat,
             tb.state == T_IDLE ? "" : " (busy)",
             !tb.rom ? "off" : g_tarbell_rom ? "showing at 0000" : "off until reset");
    return buf;
}

/* Snapshot: the registers, the drive and whether the boot ROM shows. The
 * mounts are the profile's; a command in progress is dropped. */
static void tb_serialize(FILE *f) {
    fputc(TARBELL_SNAPSHOT_VERSION & 0xFF, f);
    fputc((TARBELL_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(tb.stat, f);
    fputc(tb.track, f);
    fputc(tb.sec, f);
    fputc(tb.disk, f);
    fputc(tb.stepdir < 0 ? 0 : 1, f);
    fputc(g_tarbell_rom ? 1 : 0, f);
}

static void tb_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    if ((lo | (hi << 8)) != TARBELL_SNAPSHOT_VERSION) {
        fprintf(stderr, "tarbell: snapshot version %d unsupported; state unchanged\n",
                lo | (hi << 8));
        return;
    }
    int s = fgetc(f), t = fgetc(f), sc = fgetc(f), d = fgetc(f), dir = fgetc(f),
        rom = fgetc(f);
    if (s < 0 || t < 0 || sc < 0 || d < 0 || dir < 0 || rom < 0) return;
    close_file();
    tb.stat = (uint8_t)s; tb.track = (uint8_t)t; tb.sec = (uint8_t)sc;
    tb.disk = d & 3;
    tb.stepdir = dir ? 1 : -1;
    tb.state = T_IDLE;
    tb.dcnt = 0;
    g_tarbell_rom = (rom && tb.rom) ? k_boot_rom : NULL;
}

static s100_card_t tb_card = {
    .name        = "Tarbell 1011D",
    .reset       = tb_reset,
    .port_in     = tb_port_in,
    .port_out    = tb_port_out,
    .status      = tb_status_line,
    .serialize   = tb_serialize,
    .deserialize = tb_deserialize,
};

/* ------------------------------------------------------------ disk view */

static int tb_da_list(da_drive_t *out, int max) {
    int n = 0;
    for (int i = 0; i < TARBELL_NUM_DRIVES && n < max; i++) {
        da_drive_t *o = &out[n++];
        memset(o, 0, sizeof *o);
        snprintf(o->label, sizeof o->label, "%c:", 'A' + i);
        o->unit = i; o->kind = DA_KIND_8IN;
        o->cyls = T_TRK; o->heads = 1; o->spt = T_SPT; o->secsize = T_SECSZ;
        if (!tb.drive[i]) continue;
        snprintf(o->name, sizeof o->name, "%s", tb.drive[i]);
        char path[600];
        image_path(i, path, sizeof path);
        if (_access(path, 0) != 0) continue;   /* listed, not mounted */
        o->mounted = 1;
        o->ro = _access(path, 2) != 0;
    }
    return n;
}

/* ------------------------------------------------------------ init + MON> */

static void set_drive(int i, const char *file) {
    free(tb.drive[i]);
    tb.drive[i] = (file && *file) ? _strdup(file) : NULL;
}

void tarbell_init(void) {
    memset(&tb, 0, sizeof tb);
    tb.base = g_config.tarbell_base;
    tb.rom = g_config.tarbell_rom;
    tb.stepdir = -1;
    if (g_config.tarbell_disks_dir) {
        snprintf(tb.dir, sizeof tb.dir, "%s", g_config.tarbell_disks_dir);
        size_t n = strlen(tb.dir);
        while (n > 0 && (tb.dir[n - 1] == '/' || tb.dir[n - 1] == '\\')) tb.dir[--n] = 0;
    }
    for (int i = 0; i < TARBELL_NUM_DRIVES; i++) set_drive(i, g_config.tarbell_drive_path[i]);

    uint8_t ports[5];
    for (int i = 0; i < 5; i++) ports[i] = (uint8_t)(tb.base + i);
    s100_register(&tb_card, ports, 5, 0, 0);
    da_register(DA_TARBELL, "Tarbell 1011D", tb_da_list);
    tarbell_rom_arm();                        /* power-on: the ROM shows */

    log_status("tarbell: ports %02X-%02X, boot ROM %s, disks_dir=%s "
               "drives=[%s,%s,%s,%s]\n", tb.base, tb.base + 4,
               tb.rom ? "on" : "off", tb.dir[0] ? tb.dir : "(none)",
               tb.drive[0] ? tb.drive[0] : "-", tb.drive[1] ? tb.drive[1] : "-",
               tb.drive[2] ? tb.drive[2] : "-", tb.drive[3] ? tb.drive[3] : "-");
}

const char *tarbell_disks_dir(void) { return tb.dir[0] ? tb.dir : NULL; }

const char *tarbell_drive(int idx) {
    return (idx >= 0 && idx < TARBELL_NUM_DRIVES) ? tb.drive[idx] : NULL;
}

int tarbell_mount(int idx, const char *file, char *err, size_t errsz) {
    if (idx < 0 || idx >= TARBELL_NUM_DRIVES) { snprintf(err, errsz, "bad drive"); return -1; }
    if (!file || !*file) { snprintf(err, errsz, "no filename"); return -1; }
    char path[600];
    if (tb.dir[0]) snprintf(path, sizeof path, "%s/%s", tb.dir, file);
    else           snprintf(path, sizeof path, "%s", file);
    if (_access(path, 0) != 0) { snprintf(err, errsz, "no such image: %s", path); return -1; }
    set_drive(idx, file);
    return 0;
}

int tarbell_unmount(int idx, char *err, size_t errsz) {
    if (idx < 0 || idx >= TARBELL_NUM_DRIVES) { snprintf(err, errsz, "bad drive"); return -1; }
    set_drive(idx, NULL);
    return 0;
}

/* Rewrite the dedicated TARBELL.disks.cnf so MON> TARBELL mounts survive a
 * restart (as CFDC.disks.cnf). In memory only, with a warning, when the
 * Tarbell keys are mixed into a larger profile. */
void tarbell_persist(void) {
    if (!g_config.tarbell_state_file) {
        static int warned = 0;
        if (!warned) {
            fprintf(stderr, "tarbell: no dedicated TARBELL.disks.cnf loaded; MON> "
                    "TARBELL MOUNT/UNMOUNT changes are in memory only. Move "
                    "TARBELL_DISKS_DIR / TARBELL_DRIVE_* into a TARBELL.disks.cnf "
                    "and INCLUDE it from the profile.\n");
            warned = 1;
        }
        return;
    }
    FILE *f = fopen(g_config.tarbell_state_file, "w");
    if (!f) {
        fprintf(stderr, "tarbell: cannot rewrite '%s'\n", g_config.tarbell_state_file);
        return;
    }
    fputs("# Tarbell 1011D disk mount state - written by cpmemu's MON> TARBELL\n", f);
    fputs("# commands. Comments and layout are lost on the next MOUNT/UNMOUNT.\n", f);
    fputs("# DRIVE_* values are bare filenames inside TARBELL_DISKS_DIR.\n\n", f);
    if (tb.dir[0]) fprintf(f, "TARBELL_DISKS_DIR = %s\n", tb.dir);
    for (int i = 0; i < TARBELL_NUM_DRIVES; i++)
        if (tb.drive[i]) fprintf(f, "TARBELL_DRIVE_%c   = %s\n", 'A' + i, tb.drive[i]);
    fclose(f);
}
