/* f7_gluetest.c — FIF=local glue test (F7).
 *
 * Mocks cpmemu's emulated RAM (fif_host_mem_read/write over a 64K array),
 * mounts drives via diskmap, then drives the bridge exactly as cpmemu's
 * port-FDh handler would: lay a 7-byte DD in RAM, call fif_local_execute_dd,
 * and check the result byte + DMA buffer. Proves the in-process Path A
 * end-to-end without building cpmemu. LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f7_gluetest.exe \
 *       fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c \
 *       fif_diskmap.c fif_local_glue.c f7_gluetest.c && ./f7_gluetest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <dirent.h>
#include <sys/stat.h>

#include "fif_disk.h"
#include "fif_image.h"
#include "fif_local_glue.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do {                                   \
    if (cond) { g_pass++; }                                     \
    else { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

/* ---- mock emulated RAM ------------------------------------------------ */
static uint8_t RAM[65536];
uint8_t fif_host_mem_read(uint16_t a)            { return RAM[a]; }
void    fif_host_mem_write(uint16_t a, uint8_t v){ RAM[a] = v; }

#define ADIR "f7_a.unpacked"
#define BIMG "f7_b.dsk"
#define MAP  "f7_diskmap.json"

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

/* lay a 7-byte DD in RAM at `at` (matches cpmemu fif.c DD layout) */
static void set_dd(uint16_t at, int unit, int cmd, int trk, int sec, uint16_t dma) {
    RAM[at + 0] = (uint8_t)((cmd << 4) | (unit & 0x0F));
    RAM[at + 1] = 0xFF;                 /* result (clobbered on response) */
    RAM[at + 2] = 0;                    /* track high (unused) */
    RAM[at + 3] = (uint8_t)trk;
    RAM[at + 4] = (uint8_t)sec;
    RAM[at + 5] = (uint8_t)(dma & 0xFF);
    RAM[at + 6] = (uint8_t)(dma >> 8);
}

int main(void) {
    printf("FIF core F7 (FIF=local glue) test\n");

    rmrf(ADIR); rmrf(BIMG); remove(MAP);
    mk(ADIR); mk(ADIR "/0");
    wf(ADIR "/0/HELLO.TXT", 200);
    fif_image_format_new(BIMG, &FIF_GEOM_DSK);
    {
        FILE *f = fopen(MAP, "wb");
        fprintf(f, "{ \"A\": \"%s\", \"B\": \"%s\" }\n", ADIR, BIMG);
        fclose(f);
    }

    int n = fif_local_init(MAP);
    CHECK(fif_local_active() && n == 2, "fif_local_init mounted 2 drives (n=%d)", n);

    const uint16_t DD = 0x0100, DMA = 0x0200;

    /* ---- READ a directory sector of A via the DD bridge ------------- */
    memset(RAM + DMA, 0, 128);
    set_dd(DD, /*unit*/1, /*READ*/2, /*trk*/2, /*sec*/1, DMA);
    fif_local_execute_dd(DD);
    CHECK(RAM[DD + 1] == 0x01, "READ result = OK (got %02X)", RAM[DD + 1]);
    CHECK(RAM[DMA + 0] == 0 && RAM[DMA + 1] == 'H' && RAM[DMA + 2] == 'E',
          "DMA buffer got A's directory (HELLO, user 0)");

    /* ---- WRITE then READ a sector of image B via the DD bridge ------ */
    for (int i = 0; i < 128; i++) RAM[DMA + i] = 0x5C;     /* pattern to write */
    set_dd(DD, /*unit*/2, /*WRITE*/1, /*trk*/9, /*sec*/7, DMA);
    fif_local_execute_dd(DD);
    CHECK(RAM[DD + 1] == 0x01, "WRITE result = OK (got %02X)", RAM[DD + 1]);

    memset(RAM + 0x0400, 0, 128);
    set_dd(DD, /*unit*/2, /*READ*/2, /*trk*/9, /*sec*/7, 0x0400);
    fif_local_execute_dd(DD);
    int ok = (RAM[DD + 1] == 0x01);
    for (int i = 0; i < 128; i++) if (RAM[0x0400 + i] != 0x5C) ok = 0;
    CHECK(ok, "READ-back of B sector matches the written pattern");

    /* ---- bad unit -> C2/C3 propagate through the bridge ------------- */
    set_dd(DD, /*unit*/0, /*READ*/2, 0, 1, DMA);
    fif_local_execute_dd(DD);
    CHECK(RAM[DD + 1] == 0xC2, "unit 0 -> C2_NO_DRIVE via bridge (got %02X)", RAM[DD + 1]);

    fif_local_shutdown();
    CHECK(!fif_local_active(), "shutdown clears active");

    rmrf(ADIR); rmrf(BIMG); remove(MAP);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
