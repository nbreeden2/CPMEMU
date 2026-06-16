/* f4_dirfstest.c — dirfs READ-path test (F4).
 *
 * Mounts a temp .unpacked tree as a DIR drive and reads it back through the
 * command seam, verifying: boot sectors ($BOOT), synthesized directory
 * sectors, file data blocks (with sector skew, short-file EOF padding, and
 * multi-block file_offset), and unallocated blocks (0xE5).
 * LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f4_dirfstest.exe \
 *       fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c \
 *       f4_dirfstest.c && ./f4_dirfstest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <dirent.h>
#include <sys/stat.h>

#include "fif_disk.h"
#include "fif_directory.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do {                                   \
    if (cond) { g_pass++; }                                     \
    else { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

#define ROOT "f4_root"

static void mk(const char *p) { _mkdir(p); }
static void wf_pat(const char *p, int size) {           /* byte[i] = i & 0xFF */
    FILE *f = fopen(p, "wb");
    if (!f) return;
    for (int i = 0; i < size; i++) fputc(i & 0xFF, f);
    fclose(f);
}
static void rmrf(const char *p) {
    DIR *d = opendir(p);
    if (d) {
        struct dirent *e; char c[512];
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(c, sizeof c, "%s/%s", p, e->d_name);
            struct stat st; if (stat(c, &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) rmrf(c); else remove(c);
        }
        closedir(d); _rmdir(p);
    } else remove(p);
}

/* logical linear sector -> (track, 1-based wire sector) applying forward skew */
static void logical_to_wire(const fif_geom_t *g, int linsec, int *trk, int *wire) {
    *trk = g->offset + linsec / g->sectors;
    int lsec = linsec % g->sectors;
    *wire = g->trans ? g->trans[lsec] : (lsec + 1);
}

static fif_result_t rd(fif_drivemap_t *dm, int unit, int trk, int wire,
                       uint8_t out[FIF_SEC_SZ], int *rlen) {
    int ou = -1;
    return fif_execute_command(dm,
        &(fif_command_t){ .unit = unit, .cmd = FIF_CMD_READ, .track = trk,
                          .sector = wire, .dma_addr = 0x80 },
        out, rlen, &ou);
}

static fif_direntry_t *find(fif_dir_t *d, int user, const char *name) {
    for (int i = 0; i < d->nent; i++)
        if (d->ent[i].user == user && strcmp(d->ent[i].name, name) == 0)
            return &d->ent[i];
    return NULL;
}

/* absolute number of the n-th NON-ZERO block of a file's allocation list */
static int nth_block(fif_dir_t *dir, fif_direntry_t *e, int n) {
    int cnt = 0;
    for (int k = 0; k < e->data_len; k++) {
        uint16_t bp = dir->blockptrs[e->data_off + k];
        if (bp) { if (cnt == n) return bp; cnt++; }
    }
    return -1;
}

/* read file record r and compare to the known i&0xFF pattern (EOF past size) */
static int check_record(fif_drivemap_t *dm, int unit, const fif_geom_t *g,
                        fif_dir_t *dir, fif_direntry_t *e, int r, int filesize) {
    int num_rec = g->blksize / FIF_SEC_SZ;
    int absblk  = nth_block(dir, e, r / num_rec);
    if (absblk < 0) return 0;
    int linsec  = absblk * num_rec + (r % num_rec);
    int trk, wire;
    logical_to_wire(g, linsec, &trk, &wire);

    uint8_t got[FIF_SEC_SZ]; int rlen = -1;
    if (rd(dm, unit, trk, wire, got, &rlen) != FIF_OK || rlen != 128) return 0;

    for (int j = 0; j < 128; j++) {
        int idx = r * 128 + j;
        uint8_t exp = (idx < filesize) ? (uint8_t)(idx & 0xFF) : FIF_EOF_BYTE;
        if (got[j] != exp) return 0;
    }
    return 1;
}

int main(void) {
    printf("FIF core F4 (dirfs read) test\n");

    rmrf(ROOT);
    mk(ROOT);
    wf_pat(ROOT "/$BOOT", 2 * 26 * 128);   /* full 2 boot tracks */
    mk(ROOT "/0");
    wf_pat(ROOT "/0/HELLO.COM",  300);     /* 1 block, 3 recs (last short)   */
    wf_pat(ROOT "/0/BIG.DAT",   2049);     /* 3 blocks, 17 recs              */
    mk(ROOT "/3");
    wf_pat(ROOT "/3/NOTES.TXT",   50);     /* 1 block, 1 rec (short)         */

    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { printf("OOM\n"); return 2; }
    fif_drivemap_init(dm);

    CHECK(fif_mount_dir(dm, 1, ROOT, 0) == FIF_OK, "mount A = .unpacked dir");
    fif_drive_t *A = fif_drivemap_unit(dm, 1);
    CHECK(A->type == FIF_DT_DIR && A->boot == 1, "A is DIR + boot present");
    const fif_geom_t *g = A->geom;

    /* ---- boot sectors ----------------------------------------------- */
    {
        uint8_t got[FIF_SEC_SZ]; int rlen = -1;
        CHECK(rd(dm, 1, 0, 1, got, &rlen) == FIF_OK && rlen == 128, "boot trk0 sec1 read");
        int ok = 1; for (int j = 0; j < 128; j++) if (got[j] != (uint8_t)(j & 0xFF)) ok = 0;
        CHECK(ok, "boot trk0 sec1 bytes match $BOOT[0..127]");
        /* trk1 sec1 -> $BOOT offset (1*26+0)*128 = 3328 */
        CHECK(rd(dm, 1, 1, 1, got, &rlen) == FIF_OK, "boot trk1 sec1 read");
        ok = 1; for (int j = 0; j < 128; j++) if (got[j] != (uint8_t)((3328 + j) & 0xFF)) ok = 0;
        CHECK(ok, "boot trk1 sec1 bytes match $BOOT[3328..]");
    }

    /* ---- directory sectors ------------------------------------------ */
    {
        int dir_secs = (g->dirsize * FIF_EXT_SZ) / FIF_SEC_SZ;
        int ok = 1;
        for (int ls = 0; ls < dir_secs; ls++) {
            int trk, wire; logical_to_wire(g, ls, &trk, &wire);
            uint8_t got[FIF_SEC_SZ]; int rlen = -1;
            if (rd(dm, 1, trk, wire, got, &rlen) != FIF_OK ||
                memcmp(got, A->dirdata + ls * FIF_SEC_SZ, 128) != 0) { ok = 0; break; }
        }
        CHECK(ok, "all %d directory sectors match synthesized dirdata", dir_secs);
    }

    /* ---- file data: HELLO.COM (incl. short last record) ------------- */
    {
        fif_direntry_t *e = find(&A->dir, 0, "HELLO   .COM");
        CHECK(e != NULL, "HELLO.COM in dir");
        int ok = e != NULL;
        for (int r = 0; e && r < 3; r++) ok = ok && check_record(dm, 1, g, &A->dir, e, r, 300);
        CHECK(ok, "HELLO.COM records 0..2 read correctly (last EOF-padded)");
    }

    /* ---- file data: BIG.DAT (multi-block file_offset) --------------- */
    {
        fif_direntry_t *e = find(&A->dir, 0, "BIG     .DAT");
        CHECK(e != NULL, "BIG.DAT in dir");
        /* record 0 (block 0), record 8 (block 1), record 16 (block 2, short) */
        int ok = e != NULL;
        ok = ok && check_record(dm, 1, g, &A->dir, e, 0,  2049);
        ok = ok && check_record(dm, 1, g, &A->dir, e, 8,  2049);
        ok = ok && check_record(dm, 1, g, &A->dir, e, 16, 2049);
        CHECK(ok, "BIG.DAT records across all 3 blocks read correctly");
    }

    /* ---- file data: NOTES.TXT under user 3 -------------------------- */
    {
        fif_direntry_t *e = find(&A->dir, 3, "NOTES   .TXT");
        CHECK(e && check_record(dm, 1, g, &A->dir, e, 0, 50),
              "NOTES.TXT (user 3) record 0 read correctly");
    }

    /* ---- unallocated block reads as 0xE5 ---------------------------- */
    {
        int num_rec = g->blksize / FIF_SEC_SZ;
        int linsec = 200 * num_rec;            /* block 200: owned by nothing */
        int trk, wire; logical_to_wire(g, linsec, &trk, &wire);
        uint8_t got[FIF_SEC_SZ]; int rlen = -1;
        int empty = (rd(dm, 1, trk, wire, got, &rlen) == FIF_OK);
        for (int j = 0; j < 128; j++) if (got[j] != FIF_DEL_BYTE) empty = 0;
        CHECK(empty, "unallocated block reads back as 0xE5");
    }

    fif_drivemap_close(dm);
    free(dm);
    rmrf(ROOT);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
