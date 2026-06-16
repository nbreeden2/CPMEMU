/* fif_dirfs.c — directory-as-live-disk backend (DIR drive type), READ path.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/filesystem/dirfs.py (DirDisk read).
 * LOCAL USE ONLY (see README.md).
 */

#include "fif_dirfs.h"
#include "fif_directory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Byte offset into a host file for a logical sector, counting only the
 * preceding NON-ZERO blocks of the file (handles non-contiguous allocation).
 * Mirrors dirfs.py _file_offset. */
static long file_offset(int blk, int lsec, const uint16_t *data, int data_len,
                        int num_rec) {
    int blk_index = 0;
    for (int i = 0; i < data_len; i++) {
        if (data[i] == blk) break;
        if (data[i] != 0) blk_index++;
    }
    int sec_in_blk = lsec - (blk * num_rec);
    return (long)(blk_index * num_rec + sec_in_blk) * FIF_SEC_SZ;
}

fif_result_t fif_dirfs_load(fif_drive_t *d) {
    int dirbytes = 0, boot = 0;
    fif_build_result_t br = fif_build_directory(d->path, d->geom,
                                                /*write_sentinel=*/0, /*sentinel=*/0,
                                                d->dirdata, &dirbytes, &boot);
    if (br != FIF_BUILD_OK)
        return FIF_A1_NOT_READY;   /* DiskFull / DirFull / scan error */

    d->dirbytes = dirbytes;
    d->boot     = boot;
    fif_parse_dir(d->dirdata, dirbytes, fif_geom_blk_mode(d->geom), &d->dir);
    return FIF_OK;
}

fif_result_t fif_dirfs_read_sector(fif_drive_t *d, int trk, int sec,
                                   uint8_t out[FIF_SEC_SZ]) {
    const fif_geom_t *g = d->geom;
    char path[600];

    /* ---- boot tracks ------------------------------------------------ *
     * Boot sectors are raw/physical (NOT skew-translated), like an image. */
    if (trk < g->offset) {
        if (d->boot) {
            snprintf(path, sizeof path, "%s/$BOOT", d->path);
            FILE *f = fopen(path, "rb");
            if (!f) { memset(out, FIF_DEL_BYTE, FIF_SEC_SZ); return FIF_OK; }
            long pos = ((long)trk * g->sectors + sec - 1) * FIF_SEC_SZ;
            if (fseek(f, pos, SEEK_SET) != 0) { fclose(f); return FIF_H91_INOPERABLE; }
            size_t n = fread(out, 1, FIF_SEC_SZ, f);
            fclose(f);
            if (n < (size_t)FIF_SEC_SZ) memset(out + n, 0x00, (size_t)FIF_SEC_SZ - n);
        } else {
            memset(out, FIF_DEL_BYTE, FIF_SEC_SZ);   /* no boot record */
        }
        return FIF_OK;
    }

    /* logical sector numbering (skew undone for the directory/data area). */
    int lsec    = fif_geom_reverse_translate(g, sec);
    int num_rec = g->blksize / FIF_SEC_SZ;
    int linsec  = (trk - g->offset) * g->sectors + lsec;
    int blk     = linsec / num_rec;

    /* ---- directory area --------------------------------------------- */
    int dir_secs = (g->dirsize * FIF_EXT_SZ) / FIF_SEC_SZ;
    if (linsec < dir_secs) {
        long pos = (long)linsec * FIF_SEC_SZ;
        if (pos + FIF_SEC_SZ <= d->dirbytes)
            memcpy(out, d->dirdata + pos, FIF_SEC_SZ);
        else
            memset(out, FIF_DEL_BYTE, FIF_SEC_SZ);
        return FIF_OK;
    }

    /* ---- data blocks: find the file that owns `blk` ----------------- */
    for (int i = 0; i < d->dir.nent; i++) {
        fif_direntry_t *e = &d->dir.ent[i];
        const uint16_t *data = &d->dir.blockptrs[e->data_off];
        int owns = 0;
        for (int k = 0; k < e->data_len; k++)
            if (data[k] == blk) { owns = 1; break; }
        if (!owns) continue;

        char fn[FIF_NAME_LEN];
        fif_strip_filename(e->name, fn);
        snprintf(path, sizeof path, "%s/%d/%s", d->path, (int)e->user, fn);

        FILE *f = fopen(path, "rb");
        if (!f) return FIF_H91_INOPERABLE;   /* allocated but missing on host */
        long pos = file_offset(blk, linsec, data, e->data_len, num_rec);
        if (fseek(f, pos, SEEK_SET) != 0) { fclose(f); return FIF_H91_INOPERABLE; }
        size_t n = fread(out, 1, FIF_SEC_SZ, f);
        fclose(f);
        if (n < (size_t)FIF_SEC_SZ)
            memset(out + n, FIF_EOF_BYTE, (size_t)FIF_SEC_SZ - n);  /* short file */
        return FIF_OK;
    }

    /* no file owns this block -> empty sector */
    memset(out, FIF_DEL_BYTE, FIF_SEC_SZ);
    return FIF_OK;
}

/* ====================================================================== */
/* WRITE path (F5)                                                         */
/* ====================================================================== */

/* parsed view of one 32-byte directory extent (dirfs.py orig/new dicts). */
typedef struct {
    uint8_t  user;
    uint8_t  file[11];      /* name(8)+ext(3), high bits masked */
    int      xnum;          /* logical extent number */
    int      rc;            /* record count byte */
    uint16_t blocks[16];    /* this extent's block pointers */
    int      nblocks;       /* 8 (blk_mode) or 16 */
} ext_fields_t;

static void parse_ext(const uint8_t *ext, int blk_mode, ext_fields_t *f) {
    f->user = ext[0];
    for (int i = 0; i < 11; i++) f->file[i] = (uint8_t)(ext[1 + i] & 0x7F);
    f->xnum = ((ext[14] & 0x3F) << 5) | (ext[12] & 0x1F);
    f->rc   = ext[15];
    int bc;
    f->nblocks = fif_parse_blocks(ext, 16, blk_mode, f->blocks, &bc);
}

static int find_ent_dir(fif_dir_t *d, uint8_t user, const char *key) {
    for (int i = 0; i < d->nent; i++)
        if (d->ent[i].user == user && strcmp(d->ent[i].name, key) == 0)
            return i;
    return -1;
}

/* host path "<root>/<user>/<FILENAME.EXT>" from masked 11-byte name field. */
static void host_path(const fif_drive_t *d, int user, const uint8_t *file11,
                      char *out, size_t outsz) {
    char host[FIF_NAME_LEN];
    fif_format_filename(file11, 1, host);     /* stripped display form */
    snprintf(out, outsz, "%s/%d/%s", d->path, user, host);
}

static void pending_add(fif_drive_t *d, int lsec, int blk, const uint8_t *data) {
    if (d->nbuffer >= d->cap_buffer) {
        int nc = d->cap_buffer ? d->cap_buffer * 2 : 64;
        fif_pending_t *nb = realloc(d->buffer, (size_t)nc * sizeof *nb);
        if (!nb) return;                       /* OOM: best-effort drop */
        d->buffer = nb;
        d->cap_buffer = nc;
    }
    d->buffer[d->nbuffer].lsec = lsec;
    d->buffer[d->nbuffer].blk  = blk;
    memcpy(d->buffer[d->nbuffer].data, data, FIF_SEC_SZ);
    d->nbuffer++;
}

/* drop consumed (blk == -1) entries, keeping the rest in order. */
static void pending_compact(fif_drive_t *d) {
    int w = 0;
    for (int r = 0; r < d->nbuffer; r++)
        if (d->buffer[r].blk != -1) {
            if (w != r) d->buffer[w] = d->buffer[r];
            w++;
        }
    d->nbuffer = w;
}

/* Diff an incoming directory sector against the current one and reverse-map
 * each changed extent to a host operation. Mirrors dirfs.py _check_dir_sector.
 * `sec` is the logical linear directory-sector index. */
static fif_result_t check_dir_sector(fif_drive_t *d, int sec,
                                     const uint8_t *data) {
    const fif_geom_t *g = d->geom;
    int blk_mode = fif_geom_blk_mode(g);
    int num_rec  = g->blksize / FIF_SEC_SZ;
    int per_sec  = FIF_SEC_SZ / FIF_EXT_SZ;        /* extents per sector = 4 */

    long pos = (long)sec * FIF_SEC_SZ;
    const uint8_t *secdata = d->dirdata + pos;

    /* which extents in this sector changed? */
    int changed[FIF_SEC_SZ / FIF_EXT_SZ], nchanged = 0;
    for (int e = 0; e < per_sec; e++) {
        int diff = 0;
        for (int i = e * FIF_EXT_SZ; i < (e + 1) * FIF_EXT_SZ; i++)
            if (data[i] != secdata[i]) { diff = 1; break; }
        if (diff) changed[nchanged++] = e;
    }
    if (nchanged == 0) return FIF_OK;              /* nothing changed */

    for (int ci = 0; ci < nchanged; ci++) {
        int  ext    = changed[ci];
        int  lext   = ext + sec * per_sec;
        long extpos = (long)lext * FIF_EXT_SZ;

        ext_fields_t orig, neu;
        parse_ext(d->dirdata + extpos, blk_mode, &orig);
        parse_ext(data + ext * FIF_EXT_SZ, blk_mode, &neu);

        int dir_updated = 0;
        char path[600], newp[600];

        if (orig.user < 16 && neu.user == FIF_DEL_BYTE) {
            /* DELETE: whole file when this is logical extent 0. */
            if (neu.xnum == 0) {
                host_path(d, orig.user, orig.file, path, sizeof path);
                remove(path);
            }
        } else if (orig.user == FIF_DEL_BYTE && neu.user < 16) {
            /* CREATE: new file (xnum 0) -> create empty host file. */
            if (neu.xnum == 0) {
                host_path(d, neu.user, neu.file, path, sizeof path);
                FILE *probe = fopen(path, "rb");
                if (probe) fclose(probe);
                else { FILE *cf = fopen(path, "wb"); if (cf) fclose(cf); }
            }
        } else if (memcmp(neu.file, orig.file, 11) != 0) {
            /* RENAME: filename changed (host rename on logical extent 0). */
            if (neu.xnum == 0) {
                host_path(d, orig.user, orig.file, path, sizeof path);
                host_path(d, neu.user,  neu.file,  newp, sizeof newp);
                rename(path, newp);
            }
        } else {
            /* UPDATE EXTENT: same file gained blocks -> flush buffered data.
             * Update the directory FIRST so file_offset sees the new blocks. */
            memcpy(d->dirdata + extpos, data + ext * FIF_EXT_SZ, FIF_EXT_SZ);
            fif_parse_dir(d->dirdata, d->dirbytes, blk_mode, &d->dir);
            dir_updated = 1;

            char key[FIF_NAME_LEN];
            fif_format_filename(neu.file, 0, key);     /* unstripped dir key */
            int idx = find_ent_dir(&d->dir, neu.user, key);

            host_path(d, neu.user, neu.file, path, sizeof path);
            FILE *f = fopen(path, "r+b");
            if (f && idx >= 0) {
                fif_direntry_t *fe = &d->dir.ent[idx];
                const uint16_t *all = &d->dir.blockptrs[fe->data_off];
                for (int bi = 0; bi < neu.nblocks; bi++) {
                    int n = neu.blocks[bi];
                    if (n != orig.blocks[bi]) {        /* newly allocated */
                        for (int j = 0; j < d->nbuffer; j++) {
                            if (d->buffer[j].blk == n) {
                                long bpos = file_offset(d->buffer[j].blk,
                                                        d->buffer[j].lsec,
                                                        all, fe->data_len, num_rec);
                                if (fseek(f, bpos, SEEK_SET) == 0)
                                    fwrite(d->buffer[j].data, 1, FIF_SEC_SZ, f);
                                d->buffer[j].blk = -1;  /* consumed */
                            }
                        }
                    }
                }
            }
            if (f) fclose(f);
            pending_compact(d);
        }

        /* Branches other than UPDATE update the directory image after the
         * host op (UPDATE already did, before its flush). */
        if (!dir_updated) {
            memcpy(d->dirdata + extpos, data + ext * FIF_EXT_SZ, FIF_EXT_SZ);
            fif_parse_dir(d->dirdata, d->dirbytes, blk_mode, &d->dir);
        }
    }
    return FIF_OK;
}

fif_result_t fif_dirfs_write_sector(fif_drive_t *d, int trk, int sec,
                                    const uint8_t *data) {
    const fif_geom_t *g = d->geom;
    if (!data) return FIF_H91_INOPERABLE;
    char path[600];

    /* ---- boot tracks (raw/un-skewed, like an image) ----------------- */
    if (trk < g->offset) {
        long pos = ((long)trk * g->sectors + sec - 1) * FIF_SEC_SZ;
        snprintf(path, sizeof path, "%s/$BOOT", d->path);
        if (pos == 0) {                            /* create $BOOT if absent */
            FILE *probe = fopen(path, "rb");
            if (probe) fclose(probe);
            else { FILE *cf = fopen(path, "wb"); if (cf) fclose(cf); }
        }
        FILE *f = fopen(path, "r+b");
        if (!f) return FIF_H91_INOPERABLE;
        if (fseek(f, pos, SEEK_SET) != 0) { fclose(f); return FIF_H91_INOPERABLE; }
        fwrite(data, 1, FIF_SEC_SZ, f);
        fclose(f);
        d->boot = 1;
        return FIF_OK;
    }

    int lsec    = fif_geom_reverse_translate(g, sec);
    int num_rec = g->blksize / FIF_SEC_SZ;
    int linsec  = (trk - g->offset) * g->sectors + lsec;
    int blk     = linsec / num_rec;

    /* ---- directory sector ------------------------------------------- */
    int dir_secs = (g->dirsize * FIF_EXT_SZ) / FIF_SEC_SZ;
    if (linsec < dir_secs)
        return check_dir_sector(d, linsec, data);

    /* ---- data sector: write straight to the owning file ------------- */
    for (int i = 0; i < d->dir.nent; i++) {
        fif_direntry_t *e = &d->dir.ent[i];
        const uint16_t *bd = &d->dir.blockptrs[e->data_off];
        int owns = 0;
        for (int k = 0; k < e->data_len; k++)
            if (bd[k] == blk) { owns = 1; break; }
        if (!owns) continue;

        char fn[FIF_NAME_LEN];
        fif_strip_filename(e->name, fn);
        snprintf(path, sizeof path, "%s/%d/%s", d->path, (int)e->user, fn);
        FILE *f = fopen(path, "r+b");
        if (!f) return FIF_H91_INOPERABLE;
        long pos = file_offset(blk, linsec, bd, e->data_len, num_rec);
        if (fseek(f, pos, SEEK_SET) != 0) { fclose(f); return FIF_H91_INOPERABLE; }
        fwrite(data, 1, FIF_SEC_SZ, f);
        fclose(f);
        return FIF_OK;
    }

    /* ---- no owner yet: buffer until the directory extent arrives ----- */
    pending_add(d, linsec, blk, data);
    return FIF_OK;
}
