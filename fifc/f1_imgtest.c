/* f1_imgtest.c — IMG-backend test (F1).
 *
 * Formats a fresh .dsk, mounts it, and exercises raw sector read/write both
 * directly (fif_image_*) and through the command seam (fif_execute_command),
 * verifying the linear (trk*sectors+sec-1)*128 mapping byte-for-byte against
 * the underlying file. LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f1_imgtest.exe \
 *       fif_geom.c fif_disk.c fif_image.c f1_imgtest.c && ./f1_imgtest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fif_disk.h"
#include "fif_image.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do {                                   \
    if (cond) { g_pass++; }                                     \
    else { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

#define TMP "f1_tmp.dsk"

/* Read 128 bytes straight from the image file at the linear offset. */
static int raw_sector(const char *path, int trk, int sec, uint8_t out[128]) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long pos = ((long)trk * 26 + sec - 1) * 128;
    if (fseek(f, pos, SEEK_SET) != 0) { fclose(f); return -1; }
    size_t n = fread(out, 1, 128, f);
    fclose(f);
    return n == 128 ? 0 : -1;
}

static fif_result_t exec_read(fif_drivemap_t *dm, int unit, int trk, int sec,
                              uint8_t resp[FIF_SEC_SZ], int *rlen) {
    int ou = -1;
    return fif_execute_command(dm,
        &(fif_command_t){ .unit = unit, .cmd = FIF_CMD_READ, .track = trk,
                          .sector = sec, .dma_addr = 0x80 },
        resp, rlen, &ou);
}

static fif_result_t exec_write(fif_drivemap_t *dm, int unit, int trk, int sec,
                               const uint8_t *data) {
    uint8_t resp[FIF_SEC_SZ]; int rlen = -1, ou = -1;
    return fif_execute_command(dm,
        &(fif_command_t){ .unit = unit, .cmd = FIF_CMD_WRITE, .track = trk,
                          .sector = sec, .dma_addr = 0x80,
                          .data = data, .data_len = FIF_SEC_SZ },
        resp, &rlen, &ou);
}

int main(void) {
    printf("FIF core F1 (IMG) test\n");
    remove(TMP);

    /* ---- format_new ------------------------------------------------- */
    CHECK(fif_image_format_new(TMP, &FIF_GEOM_DSK) == 0, "format_new ok");
    CHECK(fif_image_format_new(TMP, &FIF_GEOM_DSK) == -1, "format_new refuses overwrite");

    FILE *f = fopen(TMP, "rb");
    CHECK(f != NULL, "image opened");
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    CHECK(size == 26L * 77 * 128, "image size = sectors*tracks*128 (%ld)", size);
    /* spot-check fill byte */
    uint8_t b; fseek(f, 12345, SEEK_SET);
    CHECK(fread(&b, 1, 1, f) == 1 && b == 0xE5, "fill byte is 0xE5");
    fclose(f);

    /* ---- mount + sector round-trips --------------------------------- */
    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { printf("OOM\n"); return 2; }
    fif_drivemap_init(dm);
    CHECK(fif_mount_image(dm, 1, TMP, 0) == FIF_OK, "mount A r/w");
    CHECK(fif_drivemap_unit(dm, 1)->type == FIF_DT_IMG, "A is IMG");

    /* write a known pattern via the command seam, read back two ways */
    uint8_t pat[128];
    for (int i = 0; i < 128; i++) pat[i] = (uint8_t)(i ^ 0x5A);

    CHECK(exec_write(dm, 1, 3, 5, pat) == FIF_OK, "exec WRITE trk3 sec5");

    uint8_t got[FIF_SEC_SZ]; int rlen = -1;
    CHECK(exec_read(dm, 1, 3, 5, got, &rlen) == FIF_OK && rlen == 128 &&
          memcmp(got, pat, 128) == 0, "exec READ trk3 sec5 matches");

    uint8_t raw[128];
    CHECK(raw_sector(TMP, 3, 5, raw) == 0 && memcmp(raw, pat, 128) == 0,
          "on-disk bytes at (3*26+5-1)*128 = %ld match pattern", (3L*26+5-1)*128);

    /* track 0 sector 1 = offset 0 */
    uint8_t pat0[128]; memset(pat0, 0xAB, sizeof pat0);
    CHECK(exec_write(dm, 1, 0, 1, pat0) == FIF_OK, "exec WRITE trk0 sec1");
    CHECK(raw_sector(TMP, 0, 1, raw) == 0 && raw[0] == 0xAB && raw[127] == 0xAB,
          "trk0 sec1 lands at file offset 0");

    /* low-level fif_image_* directly */
    fif_drive_t *A = fif_drivemap_unit(dm, 1);
    uint8_t direct[128];
    CHECK(fif_image_read_sector(A, 3, 5, direct) == FIF_OK &&
          memcmp(direct, pat, 128) == 0, "fif_image_read_sector direct matches");

    /* ---- bounds + write-protect via the seam ------------------------ */
    CHECK(exec_read(dm, 1, 77, 1, got, &rlen) == FIF_C5_BAD_TRACK, "track 77 -> C5");
    CHECK(exec_read(dm, 1, 0, 27, got, &rlen) == FIF_C6_BAD_SECTOR, "sector 27 -> C6");

    /* remount read-only -> writes rejected before touching the file */
    CHECK(fif_mount_image(dm, 1, TMP, 1) == FIF_OK, "remount A read-only");
    CHECK(exec_write(dm, 1, 1, 1, pat) == FIF_A2_HW_WPROT, "wprot write -> A2");
    /* the earlier pattern is still intact (write was rejected) */
    CHECK(exec_read(dm, 1, 3, 5, got, &rlen) == FIF_OK && memcmp(got, pat, 128) == 0,
          "data intact after rejected wprot write");

    fif_drivemap_close(dm);
    free(dm);
    remove(TMP);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
