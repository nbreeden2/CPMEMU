/* f2_diff.c — F2 differential harness: diff the C core's full-disk sector
 * image against the Python reference golden (f2_golden.py), byte-for-byte.
 *
 * Mounts a .unpacked tree as a DIR drive, reads every (track, wire sector)
 * through fif_execute_command, and compares each 128-byte sector to the
 * golden produced by David's Python fifDirSrv core. Proves byte-identical
 * read behaviour (build_directory, parse_dir, dirfs read, skew, file_offset,
 * EOF padding, boot) and serves as a drift detector vs new fifDirSrv versions.
 * LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f2_diff.exe \
 *       fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c \
 *       fif_diskmap.c f2_diff.c
 *   f2_diff.exe <root.unpacked> <golden.bin> [dsk|hdd]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fif_disk.h"

static const fif_geom_t *geom_for(const char *kind) {
    if (kind && (kind[0] == 'h' || kind[0] == 'H')) return &FIF_GEOM_HDD;
    return &FIF_GEOM_DSK;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <root> <golden.bin> [dsk|hdd]\n", argv[0]);
        return 2;
    }
    const char *root = argv[1], *golden_path = argv[2];
    const char *kind = (argc > 3) ? argv[3] : "dsk";
    const fif_geom_t *g = geom_for(kind);

    /* load golden */
    FILE *gf = fopen(golden_path, "rb");
    if (!gf) { fprintf(stderr, "cannot open golden %s\n", golden_path); return 2; }
    fseek(gf, 0, SEEK_END);
    long gsz = ftell(gf);
    fseek(gf, 0, SEEK_SET);
    long expect = (long)g->tracks * g->sectors * FIF_SEC_SZ;
    if (gsz != expect) {
        fprintf(stderr, "golden size %ld != expected %ld (%dx%d) - geometry mismatch?\n",
                gsz, expect, g->tracks, g->sectors);
        fclose(gf);
        return 2;
    }
    uint8_t *golden = malloc((size_t)gsz);
    if (!golden || fread(golden, 1, (size_t)gsz, gf) != (size_t)gsz) {
        fprintf(stderr, "golden read failed\n"); return 2;
    }
    fclose(gf);

    /* mount the tree (unit 1 = A uses GEOM_DSK; unit 15 = I uses GEOM_HDD) */
    int unit = (g == &FIF_GEOM_HDD) ? 15 : 1;
    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { fprintf(stderr, "OOM\n"); return 2; }
    fif_drivemap_init(dm);
    if (fif_mount_dir(dm, unit, root, 0) != FIF_OK) {
        fprintf(stderr, "mount %s failed\n", root); return 2;
    }

    long mismatches = 0, first_at = -1;
    for (int trk = 0; trk < g->tracks; trk++) {
        for (int sec = 1; sec <= g->sectors; sec++) {
            uint8_t got[FIF_SEC_SZ]; int rlen = -1, ou = -1;
            fif_result_t r = fif_execute_command(dm,
                &(fif_command_t){ .unit = unit, .cmd = FIF_CMD_READ,
                                  .track = trk, .sector = sec },
                got, &rlen, &ou);
            long idx = ((long)trk * g->sectors + (sec - 1)) * FIF_SEC_SZ;
            const uint8_t *exp = golden + idx;

            if (r != FIF_OK || rlen != FIF_SEC_SZ || memcmp(got, exp, FIF_SEC_SZ) != 0) {
                mismatches++;
                if (first_at < 0) {
                    first_at = idx;
                    int b = 0;
                    while (b < FIF_SEC_SZ && got[b] == exp[b]) b++;
                    fprintf(stderr, "FIRST DIFF: trk=%d sec=%d (byte %d in sector)\n",
                            trk, sec, b);
                    fprintf(stderr, "  C     :");
                    for (int k = b; k < b + 8 && k < FIF_SEC_SZ; k++) fprintf(stderr, " %02X", got[k]);
                    fprintf(stderr, "\n  python:");
                    for (int k = b; k < b + 8 && k < FIF_SEC_SZ; k++) fprintf(stderr, " %02X", exp[k]);
                    fprintf(stderr, "\n");
                }
            }
        }
    }

    long total = (long)g->tracks * g->sectors;
    fif_drivemap_close(dm);
    free(dm); free(golden);

    if (mismatches == 0) {
        printf("F2 DIFF: %ld/%ld sectors byte-identical to the Python reference. PASS\n",
               total, total);
        return 0;
    }
    printf("F2 DIFF: %ld/%ld sectors DIFFER. FAIL\n", mismatches, total);
    return 1;
}
