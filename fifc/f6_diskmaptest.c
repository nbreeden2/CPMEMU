/* f6_diskmaptest.c — diskmap load + mount test (F6).
 *
 * Writes a diskmap.json mapping A -> a .unpacked dir and B -> a .dsk image,
 * loads it, and verifies the right backends were mounted and are usable.
 * LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f6_diskmaptest.exe \
 *       fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c \
 *       fif_diskmap.c f6_diskmaptest.c && ./f6_diskmaptest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <dirent.h>
#include <sys/stat.h>

#include "fif_diskmap.h"
#include "fif_image.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do {                                   \
    if (cond) { g_pass++; }                                     \
    else { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

#define ADIR "f6_a.unpacked"
#define BIMG "f6_b.dsk"
#define MAP  "f6_diskmap.json"

static void mk(const char *p) { _mkdir(p); }
static void wf(const char *p, int size) {
    FILE *f = fopen(p, "wb"); if (!f) return;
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

int main(void) {
    printf("FIF core F6 (diskmap) test\n");

    CHECK(fif_drive_letter_unit('A') == 1 && fif_drive_letter_unit('i') == 15 &&
          fif_drive_letter_unit('Z') == 0, "drive letter -> unit");

    rmrf(ADIR); rmrf(BIMG); remove(MAP);

    /* A: a .unpacked dir tree with one file */
    mk(ADIR);
    mk(ADIR "/0");
    wf(ADIR "/0/HELLO.TXT", 200);
    /* B: a freshly formatted .dsk image */
    fif_image_format_new(BIMG, &FIF_GEOM_DSK);

    /* diskmap.json with Windows-style backslash paths (JSON-escaped) */
    {
        FILE *f = fopen(MAP, "wb");
        fprintf(f, "{\n  \"A\": \"%s\",\n  \"B\": \"%s\",\n"
                   "  \"Z\": \"ignored\"\n}\n", ADIR, BIMG);
        fclose(f);
    }

    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { printf("OOM\n"); return 2; }
    fif_drivemap_init(dm);

    int n = fif_drivemap_load_diskmap(dm, MAP);
    CHECK(n == 2, "loaded 2 drives (got %d)", n);

    fif_drive_t *A = fif_drivemap_unit(dm, 1);
    fif_drive_t *B = fif_drivemap_unit(dm, 2);
    CHECK(A && A->type == FIF_DT_DIR, "A mounted as DIR");
    CHECK(B && B->type == FIF_DT_IMG, "B mounted as IMG");

    /* A is usable: read its directory area through the command seam */
    {
        uint8_t got[FIF_SEC_SZ]; int rlen = -1, ou = -1;
        /* dir sector 0 = track 2, wire sector 1 (skew[0]) on a DSK */
        fif_result_t r = fif_execute_command(dm,
            &(fif_command_t){ .unit = 1, .cmd = FIF_CMD_READ, .track = 2, .sector = 1 },
            got, &rlen, &ou);
        /* first directory extent should name HELLO (user 0) */
        CHECK(r == FIF_OK && rlen == 128 && got[0] == 0 &&
              got[1] == 'H' && got[2] == 'E', "A dir sector names HELLO");
    }

    /* B is usable: write+read a sector */
    {
        uint8_t w[FIF_SEC_SZ], got[FIF_SEC_SZ]; int rlen = -1, ou = -1;
        memset(w, 0x77, sizeof w);
        fif_execute_command(dm,
            &(fif_command_t){ .unit = 2, .cmd = FIF_CMD_WRITE, .track = 5, .sector = 3,
                              .data = w, .data_len = FIF_SEC_SZ }, got, &rlen, &ou);
        fif_result_t r = fif_execute_command(dm,
            &(fif_command_t){ .unit = 2, .cmd = FIF_CMD_READ, .track = 5, .sector = 3 },
            got, &rlen, &ou);
        CHECK(r == FIF_OK && got[0] == 0x77 && got[127] == 0x77, "B image r/w works");
    }

    fif_drivemap_close(dm);
    free(dm);
    rmrf(ADIR); rmrf(BIMG); remove(MAP);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
