/* fif_directory.c — CP/M directory build/parse + filename helpers.
 *
 * Ported from fifDirSrv 0.2.0  fdc/disk/filesystem/directory.py.
 * LOCAL USE ONLY (see README.md).
 *
 * NOTE on ordering: build_directory walks user dirs 0..15 numerically and
 * files name-sorted (case-insensitive), which is deterministic and matches
 * what NTFS/scandir hands the Python reference on Windows. Iteration order
 * only affects which block numbers land where, never functional correctness
 * (the data files round-trip identically regardless of block layout).
 */

#include "fif_directory.h"
#include "fif_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>          /* _findfirst/_findnext (MSVC + MinGW) */
#else
#include "plat.h"        /* _findfirst/_findnext over opendir (common/) */
#endif

/* ---- small string helpers -------------------------------------------- */

static char up(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static int ci_strcmp(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = up(*a), y = up(*b);
        if (x != y) return (x < y) ? -1 : 1;
    }
    return (*a == *b) ? 0 : (*a ? 1 : -1);
}

static void rstrip(char *s) {
    int n = (int)strlen(s);
    while (n > 0 && s[n - 1] == ' ') s[--n] = '\0';
}

/* ---- filename formatting --------------------------------------------- */

void fif_format_filename(const uint8_t *b, int strip, char *out) {
    char name[9], ext[4];
    for (int i = 0; i < 8; i++) name[i] = (char)(b[i] & 0x7F);
    name[8] = '\0';
    for (int i = 0; i < 3; i++) ext[i] = (char)(b[8 + i] & 0x7F);
    ext[3] = '\0';
    if (strip) { rstrip(name); rstrip(ext); }
    snprintf(out, FIF_NAME_LEN, "%s.%s", name, ext);
}

void fif_strip_filename(const char *name, char *out) {
    /* split on the first '.', strip spaces from both ends of each part. */
    char base[16] = {0}, ext[16] = {0};
    const char *dot = strchr(name, '.');
    if (dot) {
        size_t bl = (size_t)(dot - name);
        if (bl >= sizeof base) bl = sizeof base - 1;
        memcpy(base, name, bl); base[bl] = '\0';
        snprintf(ext, sizeof ext, "%s", dot + 1);
    } else {
        snprintf(base, sizeof base, "%s", name);
    }
    /* strip both ends */
    char *p;
    for (p = base; *p == ' '; ) memmove(p, p + 1, strlen(p));
    rstrip(base);
    for (p = ext; *p == ' '; ) memmove(p, p + 1, strlen(p));
    rstrip(ext);
    snprintf(out, FIF_NAME_LEN, "%s.%s", base, ext);
}

/* ---- block-map parsing ----------------------------------------------- */

int fif_parse_blocks(const uint8_t *buf, int offset, int blk_mode,
                     uint16_t blocks_out[16], int *blkcount) {
    int bc = 0;
    if (blk_mode) {
        for (int b = 0; b < 8; b++) {
            uint16_t bp = (uint16_t)(buf[offset + b * 2] |
                                     (buf[offset + 1 + b * 2] << 8));
            if (bp) bc++;
            blocks_out[b] = bp;
        }
        if (blkcount) *blkcount = bc;
        return 8;
    }
    for (int a = 0; a < 16; a++) {
        uint16_t bp = buf[offset + a];
        if (bp) bc++;
        blocks_out[a] = bp;
    }
    if (blkcount) *blkcount = bc;
    return 16;
}

/* ---- directory parsing ----------------------------------------------- */

static int find_ent(fif_dir_t *d, uint8_t user, const char *name) {
    for (int i = 0; i < d->nent; i++)
        if (d->ent[i].user == user && strcmp(d->ent[i].name, name) == 0)
            return i;
    return -1;
}

void fif_parse_dir(const uint8_t *dir_data, int dir_len, int blk_mode,
                   fif_dir_t *out) {
    out->nent = 0;
    out->nblockptrs = 0;

    int next = dir_len / FIF_EXT_SZ;
    int per  = blk_mode ? 8 : 16;
    uint16_t blk[16];
    int blkcount;
    char name[FIF_NAME_LEN];

    /* Pass A: create entries, accumulate counts and data lengths. */
    for (int e = 0; e < next; e++) {
        const uint8_t *ext = dir_data + e * FIF_EXT_SZ;
        uint8_t user = ext[0];
        if (user == FIF_DEL_BYTE || user == FIF_SENTINEL_BYTE || user > 0x0F)
            continue;
        fif_format_filename(ext + 1, 0, name);
        int idx = find_ent(out, user, name);
        if (idx < 0) {
            if (out->nent >= FIF_MAX_DIRENT) continue;
            idx = out->nent++;
            out->ent[idx].user = user;
            snprintf(out->ent[idx].name, FIF_NAME_LEN, "%s", name);
            out->ent[idx].blocks = 0;
            out->ent[idx].recs = 0;
            out->ent[idx].data_off = 0;
            out->ent[idx].data_len = 0;
        }
        fif_parse_blocks(ext, 16, blk_mode, blk, &blkcount);
        out->ent[idx].blocks   += blkcount;
        out->ent[idx].recs     += ext[15];
        out->ent[idx].data_len += per;
    }

    /* prefix-sum the per-entry data lengths into pool offsets. */
    static int cursor[FIF_MAX_DIRENT];
    int run = 0;
    for (int i = 0; i < out->nent; i++) {
        out->ent[i].data_off = run;
        cursor[i] = run;
        run += out->ent[i].data_len;
    }
    out->nblockptrs = run;

    /* Pass B: fill the block-pointer pool in directory order. */
    for (int e = 0; e < next; e++) {
        const uint8_t *ext = dir_data + e * FIF_EXT_SZ;
        uint8_t user = ext[0];
        if (user == FIF_DEL_BYTE || user == FIF_SENTINEL_BYTE || user > 0x0F)
            continue;
        fif_format_filename(ext + 1, 0, name);
        int idx = find_ent(out, user, name);
        if (idx < 0) continue;
        int n = fif_parse_blocks(ext, 16, blk_mode, blk, &blkcount);
        for (int k = 0; k < n && cursor[idx] < FIF_MAX_BLOCKPTRS; k++)
            out->blockptrs[cursor[idx]++] = blk[k];
    }
}

/* ---- 8.3 name mangling (shorten) ------------------------------------- */

/* chars the reference blanks out before stripping spaces. */
static const char SHORT_BLANK[] = "<>.,;:=?*[]%|()/\\_";

static int is_blank_char(char c) {
    return c == ' ' || strchr(SHORT_BLANK, c) != NULL;
}

/* uppercase `src`, dropping blank/illegal chars, into dst (cap-bounded). */
static void clean_upper(const char *src, char *dst, int cap) {
    int o = 0;
    for (const char *p = src; *p && o < cap - 1; p++) {
        char c = up(*p);
        if (!is_blank_char(c)) dst[o++] = c;
    }
    dst[o] = '\0';
}

int fif_shorten(const char *name, char names[][FIF_HOST_NAME],
                int nnames, char *out) {
    /* splitext: split at the LAST '.', unless it's a leading dot. */
    const char *dot = strrchr(name, '.');
    char base[FIF_HOST_NAME], ext_in[FIF_HOST_NAME];
    if (dot && dot != name) {
        size_t bl = (size_t)(dot - name);
        if (bl >= sizeof base) bl = sizeof base - 1;
        memcpy(base, name, bl); base[bl] = '\0';
        snprintf(ext_in, sizeof ext_in, "%s", dot + 1);  /* without the dot */
    } else {
        snprintf(base, sizeof base, "%s", name);
        ext_in[0] = '\0';
    }

    char file[FIF_HOST_NAME], ecl[FIF_HOST_NAME];
    clean_upper(base, file, sizeof file);
    clean_upper(ext_in, ecl, sizeof ecl);

    /* ext = "." + cleaned, truncated to 4 chars total (dot + up to 3). */
    char ext[8];
    snprintf(ext, sizeof ext, ".%s", ecl);
    ext[4] = '\0';

    int tail = 0;
    char shortname[FIF_NAME_LEN];

    if ((int)strlen(file) > 8) {
        tail = 1;
        char head[7];
        snprintf(head, sizeof head, "%.6s", file);   /* first 6 */
        snprintf(shortname, sizeof shortname, "%s~%X%s", head, tail, ext);
    } else {
        snprintf(shortname, sizeof shortname, "%s%s", file, ext);
    }

    /* collision avoidance against the (mutating) names list. */
    while (tail) {
        int clash = 0;
        for (int i = 0; i < nnames; i++)
            if (strcmp(names[i], shortname) == 0) { clash = 1; break; }
        if (!clash || tail >= 16) break;
        tail++;
        char head[7];
        snprintf(head, sizeof head, "%.6s", file);
        snprintf(shortname, sizeof shortname, "%s~%X%s", head, tail, ext);
    }

    if (tail >= 16) return 0;   /* too many collisions */

    /* mirror Python: replace this file's entry in `names` with the short
     * name so subsequent files see it taken. */
    if (strcmp(shortname, name) != 0) {
        for (int i = 0; i < nnames; i++) {
            if (strcmp(names[i], name) == 0) {
                snprintf(names[i], FIF_HOST_NAME, "%s", shortname);
                break;
            }
        }
    }

    snprintf(out, FIF_NAME_LEN, "%s", shortname);
    return 1;
}

/* ---- build_directory ------------------------------------------------- */

void (*fif_warn_hook)(const char *msg) = NULL;

static void fif_warn(const char *msg) {
    if (fif_warn_hook) fif_warn_hook(msg);
    else fprintf(stderr, "fif: %s\n", msg);
}

/* qsort comparator: case-insensitive by filename; names equal but for case
 * sort by exact bytes, so which one is "first" doesn't depend on qsort. */
static int cmp_names(const void *a, const void *b) {
    int c = ci_strcmp((const char *)a, (const char *)b);
    return c ? c : strcmp((const char *)a, (const char *)b);
}

/* List regular files in `dir` into names[][] (sorted ci). Returns count, or
 * -1 on open error. Uses the CRT _findfirst API (portable MSVC + MinGW). */
static int list_files(const char *dir, char names[][FIF_HOST_NAME], int cap) {
    char pat[FIF_HOST_NAME * 2];
    snprintf(pat, sizeof pat, "%s/*", dir);

    struct _finddata_t fd;
    intptr_t h = _findfirst(pat, &fd);
    if (h == -1) return -1;

    int n = 0;
    do {
        if (strcmp(fd.name, ".") == 0 || strcmp(fd.name, "..") == 0) continue;
        if (fd.attrib & _A_SUBDIR) continue;       /* regular files only */
        if (n < cap) {
            snprintf(names[n], FIF_HOST_NAME, "%s", fd.name);
            n++;
        }
    } while (_findnext(h, &fd) == 0);
    _findclose(h);

    qsort(names, (size_t)n, FIF_HOST_NAME, cmp_names);
    return n;
}

static long file_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

fif_build_result_t fif_build_directory(const char *root, const fif_geom_t *geom,
                                       int write_sentinel, uint32_t sentinel,
                                       uint8_t *dirdata, int *dirbytes_out,
                                       int *boot_out) {
    int dirsize  = geom->dirsize;
    int total    = FIF_EXT_SZ * dirsize;
    int blk_mode = fif_geom_blk_mode(geom);
    int rpe      = fif_geom_records_per_extent(geom);
    int num_rec  = geom->blksize / FIF_SEC_SZ;
    int exm      = fif_geom_exm(geom);

    memset(dirdata, FIF_DEL_BYTE, (size_t)total);
    if (dirbytes_out) *dirbytes_out = total;
    if (boot_out)     *boot_out = 0;

    /* $BOOT present? */
    {
        char bootpath[FIF_HOST_NAME * 2];
        snprintf(bootpath, sizeof bootpath, "%s/$BOOT", root);
        struct stat st;
        if (stat(bootpath, &st) == 0 && S_ISREG(st.st_mode) && boot_out)
            *boot_out = 1;
    }

    int dir_idx = 0;
    int blk_num = total / geom->blksize;   /* first data block after the dir */

    /* (host-name buffers reused per user dir) */
    static char names[FIF_MAX_DIRENT][FIF_HOST_NAME];

    for (int u = 0; u < 16; u++) {
        char udir[FIF_HOST_NAME * 2];
        snprintf(udir, sizeof udir, "%s/%d", root, u);
        struct stat ust;
        if (stat(udir, &ust) != 0 || !S_ISDIR(ust.st_mode)) continue;

        int nf = list_files(udir, names, FIF_MAX_DIRENT);
        if (nf < 0) continue;

        for (int fi = 0; fi < nf; fi++) {
            char hostname[FIF_HOST_NAME];
            snprintf(hostname, sizeof hostname, "%s", names[fi]);

            char shortn[FIF_NAME_LEN];
            if (!fif_shorten(hostname, names, nf, shortn)) continue;

            /* shorten may have changed the on-host name -> rename. */
            char oldp[FIF_HOST_NAME * 2], newp[FIF_HOST_NAME * 2];
            snprintf(oldp, sizeof oldp, "%s/%s", udir, hostname);
            snprintf(newp, sizeof newp, "%s/%s", udir, shortn);
            if (strcmp(shortn, hostname) != 0) {
#ifndef _WIN32
                /* A case-sensitive disk can hold GAME.COM and game.com side
                 * by side; both are GAME.COM to CP/M. rename() would replace
                 * the first with the second, so keep the first and leave the
                 * second out (LINUX_PORT.md section 6.9). Windows refuses
                 * such a rename on its own. */
                struct stat cst;
                if (stat(newp, &cst) == 0) {
                    char msg[FIF_HOST_NAME * 4 + 64];
                    snprintf(msg, sizeof msg,
                             "%s: left out %s - CP/M already has %s",
                             udir, hostname, shortn);
                    fif_warn(msg);
                    continue;
                }
#endif
                rename(oldp, newp);
            }

            long size = file_size(newp);
            if (size < 0) continue;

            /* split short name into 8-char base + 3-char ext fields. */
            char bn[16] = {0}, en[16] = {0};
            const char *dot = strchr(shortn, '.');
            if (dot) {
                size_t bl = (size_t)(dot - shortn);
                if (bl > 8) bl = 8;
                memcpy(bn, shortn, bl); bn[bl] = '\0';
                snprintf(en, sizeof en, "%s", dot + 1);
            } else {
                snprintf(bn, sizeof bn, "%s", shortn);
            }

            uint8_t templ[FIF_EXT_SZ];
            memset(templ, 0, sizeof templ);
            templ[0] = (uint8_t)u;
            for (int i = 0; i < 8; i++) templ[1 + i] = bn[i] ? (uint8_t)bn[i] : ' ';
            for (int i = 0; i < 3; i++) templ[9 + i] = en[i] ? (uint8_t)en[i] : ' ';

            int x_num = 0;
            int rc = (int)(size / FIF_SEC_SZ) + ((size % FIF_SEC_SZ) ? 1 : 0);

            for (;;) {
                uint8_t ext[FIF_EXT_SZ];
                memcpy(ext, templ, sizeof ext);
                ext[12] = (uint8_t)(x_num & 0x1F);
                ext[14] = (uint8_t)(x_num >> 5);

                int rte = (rc < rpe) ? rc : rpe;
                ext[15] = (uint8_t)((rte % 128 == 0) ? 128 : (rte % 128));

                int bc = rte / num_rec + ((rte % num_rec) ? 1 : 0);
                for (int b = 0; b < bc; b++) {
                    if (blk_mode) {
                        ext[16 + b * 2] = (uint8_t)(blk_num & 0xFF);
                        ext[17 + b * 2] = (uint8_t)(blk_num >> 8);
                    } else {
                        ext[16 + b] = (uint8_t)blk_num;
                    }
                    blk_num++;
                    if (blk_num > geom->disksize) return FIF_BUILD_DISK_FULL;
                }

                memcpy(dirdata + dir_idx * FIF_EXT_SZ, ext, FIF_EXT_SZ);
                dir_idx++;
                if (dir_idx >= dirsize) return FIF_BUILD_DIR_FULL;

                x_num += exm + 1;
                rc -= rpe;
                if (rc <= 0) break;
            }
        }
    }

    if (write_sentinel && dir_idx < dirsize - 1) {
        int slot = (dirsize - 1) * FIF_EXT_SZ;
        dirdata[slot]     = FIF_SENTINEL_BYTE;
        dirdata[slot + 1] = (uint8_t)(sentinel & 0xFF);
        dirdata[slot + 2] = (uint8_t)((sentinel >> 8) & 0xFF);
        dirdata[slot + 3] = (uint8_t)((sentinel >> 16) & 0xFF);
        dirdata[slot + 4] = (uint8_t)((sentinel >> 24) & 0xFF);
    }

    return FIF_BUILD_OK;
}
