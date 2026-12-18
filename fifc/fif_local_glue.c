/* fif_local_glue.c — in-process FIF bridge (Path A). LOCAL USE ONLY. */

#include "fif_local_glue.h"
#include "fif_disk.h"
#include "fif_diskmap.h"
#include "fif_os.h"

#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>

/* DD layout in CP/M RAM (matches cpmemu fif.c / protocol.py parse_command). */
#define DD_CMD   0   /* unit nibble (low) + command nibble (high) */
#define DD_RES   1   /* result byte written back here */
#define DD_LTRK  3   /* track (low byte; the only one the wire uses) */
#define DD_SEC   4   /* sector */
#define DD_DMAL  5   /* DMA addr low */
#define DD_DMAH  6   /* DMA addr high */
#define DD_LEN   7

#define CMD_WRITE 0x1
#define CMD_READ  0x2

#define FIF_NOT_READY_BYTE 0xA1   /* FIF_A1_NOT_READY */

static fif_drivemap_t *g_dm = NULL;
static char g_diskmap_path[600] = "";   /* for reload-all / save           */
static char g_diskmap_base[512] = "";   /* its directory (relative anchor) */

int fif_local_init(const char *diskmap_path) {
    if (g_dm) fif_local_shutdown();
    g_dm = malloc(sizeof *g_dm);
    if (!g_dm) return -1;
    fif_drivemap_init(g_dm);

    /* remember the map path + its directory (mirrors fif_diskmap.c: drive
     * paths resolve relative to the diskmap's folder). */
    snprintf(g_diskmap_path, sizeof g_diskmap_path, "%s", diskmap_path);
    snprintf(g_diskmap_base, sizeof g_diskmap_base, "%s", diskmap_path);
    char *sep = strrchr(g_diskmap_base, '/');
    char *bsl = strrchr(g_diskmap_base, '\\');
    if (bsl && (!sep || bsl > sep)) sep = bsl;
    if (sep) *sep = '\0'; else g_diskmap_base[0] = '\0';

    return fif_drivemap_load_diskmap(g_dm, diskmap_path);   /* -1 if no map */
}

void fif_local_shutdown(void) {
    if (g_dm) {
        fif_drivemap_close(g_dm);
        free(g_dm);
        g_dm = NULL;
    }
}

int fif_local_active(void) { return g_dm != NULL; }

void fif_local_execute_dd(uint16_t dd_addr) {
    uint8_t dd[DD_LEN];
    for (int i = 0; i < DD_LEN; i++)
        dd[i] = fif_host_mem_read((uint16_t)(dd_addr + i));
    fif_local_execute_ddbytes(dd_addr, dd);
}

void fif_local_execute_ddbytes(uint16_t dd_addr, const uint8_t dd[7]) {
    if (!g_dm) {
        fif_host_mem_write((uint16_t)(dd_addr + DD_RES), FIF_NOT_READY_BYTE);
        return;
    }

    int      cmd  = dd[DD_CMD] >> 4;
    int      unit = dd[DD_CMD] & 0x0F;
    uint16_t dma  = (uint16_t)(dd[DD_DMAL] | ((uint16_t)dd[DD_DMAH] << 8));

    uint8_t wbuf[FIF_SEC_SZ];
    fif_command_t c = {
        .unit = unit, .cmd = cmd,
        .track = dd[DD_LTRK], .sector = dd[DD_SEC],
        .dma_addr = dma, .data = NULL, .data_len = 0,
    };
    if (cmd == CMD_WRITE) {
        for (int i = 0; i < FIF_SEC_SZ; i++)
            wbuf[i] = fif_host_mem_read((uint16_t)(dma + i));
        c.data = wbuf;
        c.data_len = FIF_SEC_SZ;
    }

    uint8_t resp[FIF_SEC_SZ];
    int rlen = 0, ou = 0;
    fif_result_t r = fif_execute_command(g_dm, &c, resp, &rlen, &ou);

    if (cmd == CMD_READ && rlen == FIF_SEC_SZ)
        for (int i = 0; i < FIF_SEC_SZ; i++)
            fif_host_mem_write((uint16_t)(dma + i), resp[i]);

    fif_host_mem_write((uint16_t)(dd_addr + DD_RES), (uint8_t)r);
}

/* Canonicalize "name.ext" to the padded directory key "NAME    .EXT" that
 * fif_format_filename(.., 0, ..) stores in fif_direntry_t.name (8 + '.' + 3,
 * uppercase, space-padded). Splits on the LAST '.'. */
static void dir_key(const char *in, char out[FIF_NAME_LEN]) {
    char base[9], ext[4];
    memset(base, ' ', 8); base[8] = '\0';
    memset(ext,  ' ', 3); ext[3]  = '\0';
    const char *dot = strrchr(in, '.');
    int bl; const char *es;
    if (dot && dot != in) { bl = (int)(dot - in); es = dot + 1; }
    else                  { bl = (int)strlen(in); es = ""; }
    for (int i = 0; i < bl && i < 8; i++) base[i] = (char)toupper((unsigned char)in[i]);
    for (int i = 0; es[i] && i < 3; i++) ext[i]  = (char)toupper((unsigned char)es[i]);
    snprintf(out, FIF_NAME_LEN, "%s.%s", base, ext);
}

int fif_local_file_exists(char letter, int user, const char *name) {
    if (!g_dm) return -1;
    int unit = fif_drive_letter_unit(letter);
    if (!unit) return -1;
    fif_drive_t *d = fif_drivemap_unit(g_dm, unit);
    if (!d || d->type != FIF_DT_DIR) return -1;     /* IMG / unmounted */

    char key[FIF_NAME_LEN];
    dir_key(name, key);
    for (int i = 0; i < d->dir.nent; i++)
        if (d->dir.ent[i].user == (uint8_t)user &&
            strcmp(d->dir.ent[i].name, key) == 0)
            return 1;
    return 0;
}

/* ---- mount control --------------------------------------------------- */

/* resolve `in` like a diskmap entry: absolute as-is, else under the map dir. */
static void resolve_path(const char *in, char *out, size_t outsz) {
    int absolute = (in[0] && in[1] == ':') || in[0] == '\\' || in[0] == '/';
    if (absolute || g_diskmap_base[0] == '\0')
        snprintf(out, outsz, "%s", in);
    else
        snprintf(out, outsz, "%s/%s", g_diskmap_base, in);
}

int fif_local_mount(char letter, const char *path, int write_protected) {
    if (!g_dm) return -1;
    int unit = fif_drive_letter_unit(letter);
    if (!unit) return -1;
    char resolved[600];
    resolve_path(path, resolved, sizeof resolved);
    struct stat st;
    if (fif_stat_ci(resolved, sizeof resolved, &st) != 0) return -2;
    fif_result_t r;
    if      (S_ISDIR(st.st_mode)) r = fif_mount_dir(g_dm, unit, resolved, write_protected);
    else if (S_ISREG(st.st_mode)) r = fif_mount_image(g_dm, unit, resolved, write_protected);
    else return -2;
    return (r == FIF_OK) ? 0 : -3;
}

int fif_local_unmount(char letter) {
    if (!g_dm) return -1;
    int unit = fif_drive_letter_unit(letter);
    if (!unit) return -1;
    fif_drive_t *d = fif_drivemap_unit(g_dm, unit);
    if (!d) return -1;
    fif_drive_unmount(d);
    return 0;
}

int fif_local_reload(char letter) {
    if (!g_dm) return -1;
    int unit = fif_drive_letter_unit(letter);
    if (!unit) return -1;
    fif_drive_t *d = fif_drivemap_unit(g_dm, unit);
    if (!d || d->type == FIF_DT_LOCAL) return -2;
    char path[260]; int wp = d->write_protected;
    snprintf(path, sizeof path, "%s", d->path);     /* copy: mount writes d->path */
    fif_result_t r = (d->type == FIF_DT_DIR)
                   ? fif_mount_dir(g_dm, unit, path, wp)
                   : fif_mount_image(g_dm, unit, path, wp);
    return (r == FIF_OK) ? 0 : -3;
}

int fif_local_reload_all(void) {
    if (!g_dm || g_diskmap_path[0] == '\0') return -1;
    return fif_drivemap_reload(g_dm, g_diskmap_path);
}

int fif_local_save(void) {
    if (!g_dm || g_diskmap_path[0] == '\0') return -1;
    return fif_drivemap_save(g_dm, g_diskmap_path);
}

int fif_local_drive_type(char letter) {
    if (!g_dm) return -1;
    int unit = fif_drive_letter_unit(letter);
    if (!unit) return -1;
    fif_drive_t *d = fif_drivemap_unit(g_dm, unit);
    if (!d) return -1;
    return (d->type == FIF_DT_DIR) ? 2 : (d->type == FIF_DT_IMG) ? 1 : 0;
}

int fif_local_drive_geom(int idx, char *letter, int *unit, int *type,
                         int *tracks, int *sectors, int *wp,
                         char *path, size_t pathsz) {
    if (pathsz) path[0] = '\0';
    if (!g_dm || idx < 0 || idx >= FIF_NUM_DRIVES) return -1;
    const fif_drive_t *d = &g_dm->drives[idx];
    *letter  = d->drive;
    *unit    = d->unit;
    *type    = (d->type == FIF_DT_DIR) ? 2 : (d->type == FIF_DT_IMG) ? 1 : 0;
    *tracks  = d->geom ? d->geom->tracks  : 0;
    *sectors = d->geom ? d->geom->sectors : 0;
    *wp      = d->write_protected;
    if (d->type != FIF_DT_LOCAL) snprintf(path, pathsz, "%s", d->path);
    return 0;
}

int fif_local_drive_path(char letter, char *out, size_t outsz) {
    if (outsz) out[0] = '\0';
    if (!g_dm) return -1;
    int unit = fif_drive_letter_unit(letter);
    if (!unit) return -1;
    fif_drive_t *d = fif_drivemap_unit(g_dm, unit);
    if (!d) return -1;
    if (d->type == FIF_DT_LOCAL) return -2;
    snprintf(out, outsz, "%s", d->path);
    return 0;
}

int fif_local_diskmap_dir(char *out, size_t outsz) {
    if (outsz) out[0] = '\0';
    if (!g_dm) return -1;
    snprintf(out, outsz, "%s", g_diskmap_base);   /* "" = current dir */
    return 0;
}

int fif_local_host_path(char letter, int user, const char *name,
                        char *out, size_t outsz) {
    if (!g_dm) return -1;
    int unit = fif_drive_letter_unit(letter);
    if (!unit) return -1;
    fif_drive_t *d = fif_drivemap_unit(g_dm, unit);
    if (!d || d->type != FIF_DT_DIR) return -1;
    char nm[64]; size_t i = 0;
    for (const char *p = name; *p && i < sizeof nm - 1; p++)
        nm[i++] = (char)toupper((unsigned char)*p);
    nm[i] = '\0';
    snprintf(out, outsz, "%s/%d/%s", d->path, user, nm);
    return 0;
}
