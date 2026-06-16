/* f0_selftest.c — scaffold self-test for the FIF disk core (F0).
 *
 * Verifies the ported geometry constants + sector-skew translation, and the
 * command-dispatch VALIDATION ladder in fif_execute_command(). No live disk
 * backends yet (F1+), so this white-box-pokes a drive's type to exercise the
 * IMG dispatch path. LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f0_selftest.exe \
 *       fif_geom.c fif_disk.c f0_selftest.c && ./f0_selftest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fif_disk.h"

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, ...) do {                                   \
    if (cond) { g_pass++; }                                     \
    else { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

static fif_result_t run(fif_drivemap_t *dm, int unit, int cmd,
                        int trk, int sec) {
    uint8_t resp[FIF_SEC_SZ];
    int rlen = -1, ou = -1;
    return fif_execute_command(dm,
        &(fif_command_t){ .unit = unit, .cmd = cmd, .track = trk,
                          .sector = sec, .dma_addr = 0x100,
                          .data = NULL, .data_len = 0 },
        resp, &rlen, &ou);
}

int main(void) {
    printf("FIF core F0 self-test\n");

    /* ---- geometry: reference values --------------------------------- */
    const fif_geom_t *dsk = &FIF_GEOM_DSK, *hdd = &FIF_GEOM_HDD;
    CHECK(dsk->sectors == 26 && dsk->blksize == 1024 && dsk->dirsize == 64 &&
          dsk->disksize == 243 && dsk->offset == 2 && dsk->tracks == 77,
          "GEOM_DSK fields");
    CHECK(hdd->sectors == 128 && hdd->blksize == 2048 && hdd->dirsize == 1024 &&
          hdd->disksize == 2040 && hdd->offset == 0 && hdd->tracks == 255,
          "GEOM_HDD fields");
    CHECK(fif_geom_for_ext(".DSK") == dsk && fif_geom_for_ext("hdd") == hdd &&
          fif_geom_for_ext(".xyz") == NULL, "geom_for_ext");

    /* ---- derived properties ----------------------------------------- */
    CHECK(!fif_geom_blk_mode(dsk) && fif_geom_blk_mode(hdd), "blk_mode");
    CHECK(fif_geom_exm(dsk) == 0 && fif_geom_exm(hdd) == 0, "exm");
    CHECK(fif_geom_records_per_extent(dsk) == 128 &&
          fif_geom_records_per_extent(hdd) == 128, "records_per_extent");

    /* ---- sector skew: translate/reverse round-trip (DSK) ------------ */
    int skew_ok = 1;
    for (int L = 0; L < 26; L++) {
        int phys0 = fif_geom_translate_sector(dsk, L);   /* 0-based         */
        int back  = fif_geom_reverse_translate(dsk, phys0 + 1); /* 1-based in*/
        if (back != L) { skew_ok = 0; break; }
    }
    CHECK(skew_ok, "DSK skew translate/reverse round-trips for all 26 sectors");
    CHECK(fif_geom_translate_sector(dsk, 0) == 0 &&    /* TRANS8[0]=1 -> 0   */
          fif_geom_translate_sector(dsk, 1) == 6,      /* TRANS8[1]=7 -> 6   */
          "DSK skew specific values");

    /* ---- HDD identity translation ----------------------------------- */
    CHECK(fif_geom_translate_sector(hdd, 41) == 41 &&
          fif_geom_reverse_translate(hdd, 42) == 41, "HDD identity skew");

    /* ---- dispatch: validation ladder -------------------------------- */
    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { printf("OOM\n"); return 2; }
    fif_drivemap_init(dm);

    CHECK(fif_drivemap_unit(dm, 1)->drive == 'A' &&
          fif_drivemap_unit(dm, 15)->drive == 'I' &&
          fif_drivemap_unit(dm, 3) == NULL, "unit map A/I/invalid");

    /* unit-select errors */
    CHECK(run(dm, 0, FIF_CMD_READ, 0, 1) == FIF_C2_NO_DRIVE, "unit 0 -> C2");
    CHECK(run(dm, 3, FIF_CMD_READ, 0, 1) == FIF_C3_MULTI_DRIVE, "unit 3 -> C3");

    /* unmounted (LOCAL) drives ignore everything */
    CHECK(run(dm, 1,  FIF_CMD_READ,  0, 1) == FIF_IGNORED, "A LOCAL read -> IGNORED");
    CHECK(run(dm, 15, FIF_CMD_WRITE, 0, 1) == FIF_IGNORED, "I LOCAL write -> IGNORED");

    /* white-box: mark drive A as a (stub) IMG drive to drive the rest of
     * the validation ladder that LOCAL short-circuits past. */
    fif_drive_t *A = fif_drivemap_unit(dm, 1);
    A->type = FIF_DT_IMG;

    CHECK(run(dm, 1, FIF_CMD_READ, 77, 1) == FIF_C5_BAD_TRACK, "track==tracks -> C5");
    CHECK(run(dm, 1, FIF_CMD_READ, 0, 0)  == FIF_C6_BAD_SECTOR, "sector 0 -> C6");
    CHECK(run(dm, 1, FIF_CMD_READ, 0, 27) == FIF_C6_BAD_SECTOR, "sector 27 -> C6");

    A->write_protected = 1;
    CHECK(run(dm, 1, FIF_CMD_WRITE, 0, 1) == FIF_A2_HW_WPROT, "wprot write -> A2");
    A->write_protected = 0;

    CHECK(run(dm, 1, FIF_CMD_FORMAT, 0, 1) == FIF_C4_BAD_CMD, "FORMAT -> C4 (unimpl cmd)");
    /* valid READ reaches the (not-yet-implemented) IMG backend stub */
    CHECK(run(dm, 1, FIF_CMD_READ, 0, 1) == FIF_H91_INOPERABLE,
          "valid READ reaches IMG backend stub (H91 until F1)");

    fif_drivemap_close(dm);
    free(dm);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
