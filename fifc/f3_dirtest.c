/* f3_dirtest.c — directory build/parse test (F3).
 *
 * Builds a temp .unpacked tree, synthesizes the CP/M directory, parses it
 * back, and checks file/extent encodings. Plus unit tests for the filename
 * helpers, parse_blocks, and shorten. LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f3_dirtest.exe \
 *       fif_geom.c fif_disk.c fif_image.c fif_directory.c f3_dirtest.c \
 *       && ./f3_dirtest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <dirent.h>
#include <sys/stat.h>

#include "fif_directory.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do {                                   \
    if (cond) { g_pass++; }                                     \
    else { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

#define ROOT "f3_root"

static void mk(const char *p) { _mkdir(p); }
static void wf(const char *p, int size) {
    FILE *f = fopen(p, "wb");
    if (!f) return;
    for (int i = 0; i < size; i++) fputc('X', f);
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
    } else {
        remove(p);
    }
}

static fif_direntry_t *find(fif_dir_t *d, int user, const char *name) {
    for (int i = 0; i < d->nent; i++)
        if (d->ent[i].user == user && strcmp(d->ent[i].name, name) == 0)
            return &d->ent[i];
    return NULL;
}

int main(void) {
    printf("FIF core F3 (directory) test\n");

    /* ---- filename helpers ------------------------------------------- */
    uint8_t raw[11] = { 'H','E','L','L','O',' ',' ',' ','C','O','M' };
    char nm[FIF_NAME_LEN];
    fif_format_filename(raw, 0, nm);
    CHECK(strcmp(nm, "HELLO   .COM") == 0, "format_filename strip=0 -> '%s'", nm);
    fif_format_filename(raw, 1, nm);
    CHECK(strcmp(nm, "HELLO.COM") == 0, "format_filename strip=1 -> '%s'", nm);

    fif_strip_filename("HELLO   .COM", nm);
    CHECK(strcmp(nm, "HELLO.COM") == 0, "strip_filename -> '%s'", nm);
    fif_strip_filename("FOO     .   ", nm);
    CHECK(strcmp(nm, "FOO.") == 0, "strip_filename no-ext -> '%s'", nm);

    /* ---- parse_blocks ----------------------------------------------- */
    {
        uint8_t b[16] = {0}; uint16_t out[16]; int bc;
        b[0] = 2; b[1] = 5;                  /* non-blk: two 1-byte ptrs   */
        int n = fif_parse_blocks(b, 0, 0, out, &bc);
        CHECK(n == 16 && bc == 2 && out[0] == 2 && out[1] == 5, "parse_blocks 8-bit");

        uint8_t c[16] = {0};
        c[0] = 2; c[1] = 0;  c[2] = 5; c[3] = 1;  /* blk: 0x0002, 0x0105   */
        n = fif_parse_blocks(c, 0, 1, out, &bc);
        CHECK(n == 8 && bc == 2 && out[0] == 0x0002 && out[1] == 0x0105,
              "parse_blocks 16-bit");
    }

    /* ---- shorten ---------------------------------------------------- */
    {
        char names[3][FIF_HOST_NAME];
        char out[FIF_NAME_LEN];
        snprintf(names[0], FIF_HOST_NAME, "HELLO.COM");
        CHECK(fif_shorten("HELLO.COM", names, 1, out) && strcmp(out, "HELLO.COM") == 0,
              "shorten 8.3 unchanged -> '%s'", out);
        snprintf(names[0], FIF_HOST_NAME, "my_file.c");
        CHECK(fif_shorten("my_file.c", names, 1, out) && strcmp(out, "MYFILE.C") == 0,
              "shorten blanks '_' + uppercases -> '%s'", out);
        /* '-' is NOT in the reference blank-list, so it is preserved. */
        snprintf(names[0], FIF_HOST_NAME, "my-file.c");
        CHECK(fif_shorten("my-file.c", names, 1, out) && strcmp(out, "MY-FILE.C") == 0,
              "shorten preserves '-' -> '%s'", out);
        snprintf(names[0], FIF_HOST_NAME, "verylongname.textfile");
        CHECK(fif_shorten("verylongname.textfile", names, 1, out) &&
              strcmp(out, "VERYLO~1.TEX") == 0,
              "shorten overlong -> '%s'", out);
    }

    /* ---- build a temp tree + build_directory + parse_dir ------------ */
    rmrf(ROOT);
    mk(ROOT);
    wf(ROOT "/$BOOT", 256);
    mk(ROOT "/0");
    wf(ROOT "/0/BIG.DAT",   2049);   /* rc=17, 3 blocks */
    wf(ROOT "/0/HELLO.COM",  300);   /* rc=3,  1 block  */
    mk(ROOT "/3");
    wf(ROOT "/3/NOTES.TXT",   50);   /* rc=1,  1 block  */

    uint8_t dirdata[FIF_EXT_SZ * 64];
    int dirbytes = 0, boot = 0;
    fif_build_result_t br = fif_build_directory(ROOT, &FIF_GEOM_DSK, 0, 0,
                                                dirdata, &dirbytes, &boot);
    CHECK(br == FIF_BUILD_OK, "build_directory ok (rc=%d)", br);
    CHECK(boot == 1, "boot detected");
    CHECK(dirbytes == FIF_EXT_SZ * 64, "dirbytes = 2048 (%d)", dirbytes);

    fif_dir_t *dir = malloc(sizeof *dir);
    if (!dir) { printf("OOM\n"); return 2; }
    fif_parse_dir(dirdata, dirbytes, 0, dir);

    CHECK(dir->nent == 3, "parse_dir found 3 files (%d)", dir->nent);

    fif_direntry_t *big   = find(dir, 0, "BIG     .DAT");
    fif_direntry_t *hello = find(dir, 0, "HELLO   .COM");
    fif_direntry_t *notes = find(dir, 3, "NOTES   .TXT");

    CHECK(big   && big->blocks == 3 && big->recs == 17,
          "BIG.DAT  user0 blocks=3 recs=17 (%s)", big ? "found" : "MISSING");
    CHECK(hello && hello->blocks == 1 && hello->recs == 3,
          "HELLO.COM user0 blocks=1 recs=3 (%s)", hello ? "found" : "MISSING");
    CHECK(notes && notes->blocks == 1 && notes->recs == 1,
          "NOTES.TXT user3 blocks=1 recs=1 (%s)", notes ? "found" : "MISSING");

    /* every file's data pool slice begins at a real block (>= first data
     * block 2) and the parsed block pointers are internally consistent. */
    int blocks_ok = 1;
    for (int i = 0; i < dir->nent; i++) {
        fif_direntry_t *e = &dir->ent[i];
        int nonzero = 0;
        for (int k = 0; k < e->data_len; k++) {
            uint16_t bp = dir->blockptrs[e->data_off + k];
            if (bp) { nonzero++; if (bp < 2 || bp > FIF_GEOM_DSK.disksize) blocks_ok = 0; }
        }
        if (nonzero != e->blocks) blocks_ok = 0;
    }
    CHECK(blocks_ok, "all parsed block pointers valid + counts consistent");

    free(dir);
    rmrf(ROOT);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
