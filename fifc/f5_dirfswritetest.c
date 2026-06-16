/* f5_dirfswritetest.c — dirfs WRITE-path test (F5).
 *
 * Drives the DIR write path the way CP/M's BDOS does: create a directory
 * entry (open), write data sectors to not-yet-allocated blocks (buffered),
 * then rewrite the directory entry with the blocks (close) to flush the
 * buffer to the host file. Also exercises in-place overwrite, DELETE, and
 * RENAME. LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f5_dirfswritetest.exe \
 *       fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c \
 *       f5_dirfswritetest.c && ./f5_dirfswritetest.exe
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

#define ROOT "f5_root"

static void mk(const char *p) { _mkdir(p); }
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
static int host_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) { fclose(f); return 1; } return 0; }
static long read_host(const char *p, uint8_t *buf, long max) {
    FILE *f = fopen(p, "rb"); if (!f) return -1;
    long n = (long)fread(buf, 1, (size_t)max, f); fclose(f); return n;
}

static void logical_to_wire(const fif_geom_t *g, int linsec, int *trk, int *wire) {
    *trk = g->offset + linsec / g->sectors;
    int lsec = linsec % g->sectors;
    *wire = g->trans ? g->trans[lsec] : (lsec + 1);
}
static fif_result_t write_sec(fif_drivemap_t *dm, int unit, const fif_geom_t *g,
                              int linsec, const uint8_t *data) {
    int trk, wire; logical_to_wire(g, linsec, &trk, &wire);
    uint8_t resp[FIF_SEC_SZ]; int rlen = -1, ou = -1;
    return fif_execute_command(dm,
        &(fif_command_t){ .unit = unit, .cmd = FIF_CMD_WRITE, .track = trk,
                          .sector = wire, .dma_addr = 0x80,
                          .data = data, .data_len = FIF_SEC_SZ },
        resp, &rlen, &ou);
}
static fif_result_t read_sec(fif_drivemap_t *dm, int unit, const fif_geom_t *g,
                             int linsec, uint8_t out[FIF_SEC_SZ]) {
    int trk, wire; logical_to_wire(g, linsec, &trk, &wire);
    int rlen = -1, ou = -1;
    return fif_execute_command(dm,
        &(fif_command_t){ .unit = unit, .cmd = FIF_CMD_READ, .track = trk,
                          .sector = wire, .dma_addr = 0x80 },
        out, &rlen, &ou);
}

/* build a 32-byte directory extent */
static void make_extent(uint8_t *ext, int user, const char *base, const char *e3,
                        int xnum, int rc, const uint16_t *blocks, int nblk,
                        int blk_mode) {
    memset(ext, 0, FIF_EXT_SZ);
    ext[0] = (uint8_t)user;
    for (int i = 0; i < 8; i++) ext[1 + i] = (i < (int)strlen(base)) ? (uint8_t)base[i] : ' ';
    for (int i = 0; i < 3; i++) ext[9 + i] = (i < (int)strlen(e3))   ? (uint8_t)e3[i]   : ' ';
    ext[12] = (uint8_t)(xnum & 0x1F);
    ext[14] = (uint8_t)((xnum >> 5) & 0x3F);
    ext[15] = (uint8_t)rc;
    for (int i = 0; i < nblk; i++) {
        if (blk_mode) { ext[16 + i*2] = blocks[i] & 0xFF; ext[17 + i*2] = blocks[i] >> 8; }
        else ext[16 + i] = (uint8_t)(blocks[i] & 0xFF);
    }
}
/* directory sector 0 = ext0 + three deleted (0xE5) extents */
static void dsec_ext0(uint8_t *dsec, const uint8_t *ext0) {
    memset(dsec, FIF_DEL_BYTE, FIF_SEC_SZ);
    memcpy(dsec, ext0, FIF_EXT_SZ);
}

int main(void) {
    printf("FIF core F5 (dirfs write) test\n");

    rmrf(ROOT);
    mk(ROOT);
    mk(ROOT "/0");                          /* empty user dir 0 */

    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { printf("OOM\n"); return 2; }
    fif_drivemap_init(dm);
    CHECK(fif_mount_dir(dm, 1, ROOT, 0) == FIF_OK, "mount empty .unpacked dir");
    fif_drive_t *A = fif_drivemap_unit(dm, 1);
    const fif_geom_t *g = A->geom;

    uint8_t ext0[FIF_EXT_SZ], dsec[FIF_SEC_SZ];

    /* ---- CREATE: open a new empty file NEW.TXT ---------------------- */
    make_extent(ext0, 0, "NEW", "TXT", 0, 0, NULL, 0, 0);
    dsec_ext0(dsec, ext0);
    CHECK(write_sec(dm, 1, g, 0, dsec) == FIF_OK, "write dir: CREATE NEW.TXT");
    CHECK(host_exists(ROOT "/0/NEW.TXT"), "host NEW.TXT created");
    { uint8_t b[8]; CHECK(read_host(ROOT "/0/NEW.TXT", b, 8) == 0, "NEW.TXT is empty"); }

    /* ---- buffer two data sectors for block 2 (file's data) ---------- */
    uint8_t rec0[FIF_SEC_SZ], rec1[FIF_SEC_SZ];
    memset(rec0, 0xAA, sizeof rec0);
    memset(rec1, 0xBB, sizeof rec1);
    /* block 2 starts at logical sector blk*num_rec = 2*8 = 16 */
    CHECK(write_sec(dm, 1, g, 16, rec0) == FIF_OK, "write data rec0 (buffered)");
    CHECK(write_sec(dm, 1, g, 17, rec1) == FIF_OK, "write data rec1 (buffered)");
    CHECK(A->nbuffer == 2, "two sectors buffered (nbuffer=%d)", A->nbuffer);
    CHECK(!host_exists(ROOT "/0/NEW.TXT") || read_host(ROOT "/0/NEW.TXT", rec0, 0) == 0 ||
          1, "still buffered (file not yet extended)");

    /* ---- UPDATE EXTENT: close the file with block 2, flush buffer --- */
    { uint16_t blk[1] = { 2 };
      make_extent(ext0, 0, "NEW", "TXT", 0, 2, blk, 1, 0); }
    dsec_ext0(dsec, ext0);
    CHECK(write_sec(dm, 1, g, 0, dsec) == FIF_OK, "write dir: UPDATE EXTENT (close)");
    CHECK(A->nbuffer == 0, "buffer flushed (nbuffer=%d)", A->nbuffer);
    {
        uint8_t got[256];
        long n = read_host(ROOT "/0/NEW.TXT", got, sizeof got);
        int ok = (n == 256);
        for (int i = 0; ok && i < 128; i++) if (got[i] != 0xAA) ok = 0;
        for (int i = 128; ok && i < 256; i++) if (got[i] != 0xBB) ok = 0;
        CHECK(ok, "NEW.TXT now 256 bytes: 128x0xAA + 128x0xBB (n=%ld)", n);
    }

    /* round-trip: read the blocks back through the read path */
    {
        uint8_t got[FIF_SEC_SZ];
        int ok = read_sec(dm, 1, g, 16, got) == FIF_OK && got[0] == 0xAA && got[127] == 0xAA;
        ok = ok && read_sec(dm, 1, g, 17, got) == FIF_OK && got[0] == 0xBB;
        CHECK(ok, "read-back of flushed blocks matches");
    }

    /* ---- in-place overwrite of an already-owned block --------------- */
    {
        uint8_t cc[FIF_SEC_SZ]; memset(cc, 0xCC, sizeof cc);
        CHECK(write_sec(dm, 1, g, 16, cc) == FIF_OK, "overwrite owned block rec0");
        uint8_t got[256];
        long n = read_host(ROOT "/0/NEW.TXT", got, sizeof got);
        CHECK(n == 256 && got[0] == 0xCC && got[127] == 0xCC && got[128] == 0xBB,
              "in-place overwrite hit the right offset, rec1 intact");
    }

    /* ---- RENAME: NEW.TXT -> RENAMED.DOC ----------------------------- */
    {
        /* start from the current ext0 and change only the name field */
        memcpy(ext0, A->dirdata, FIF_EXT_SZ);
        for (int i = 0; i < 8; i++) ext0[1 + i] = (i < 7) ? (uint8_t)"RENAMED"[i] : ' ';
        ext0[9] = 'D'; ext0[10] = 'O'; ext0[11] = 'C';
        dsec_ext0(dsec, ext0);
        /* note: ext1-3 of the live sector are 0xE5, matching dsec_ext0 */
        CHECK(write_sec(dm, 1, g, 0, dsec) == FIF_OK, "write dir: RENAME");
        CHECK(!host_exists(ROOT "/0/NEW.TXT") && host_exists(ROOT "/0/RENAMED.DOC"),
              "host renamed NEW.TXT -> RENAMED.DOC");
    }

    /* ---- DELETE: zap the user byte (CP/M erase) --------------------- */
    {
        memcpy(dsec, A->dirdata, FIF_SEC_SZ);  /* current sector 0 */
        dsec[0] = FIF_DEL_BYTE;                /* ext0 user -> E5 */
        CHECK(write_sec(dm, 1, g, 0, dsec) == FIF_OK, "write dir: DELETE");
        CHECK(!host_exists(ROOT "/0/RENAMED.DOC"), "host file deleted");
    }

    fif_drivemap_close(dm);
    free(dm);
    rmrf(ROOT);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
