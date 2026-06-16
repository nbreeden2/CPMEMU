/* f8_wiretest.c — FIF wire-protocol dispatch test (F8).
 *
 * Builds real '&' request frames (base64 + CRC16), runs them through
 * fif_wire_dispatch against mounted drives, and decodes the responses -
 * exactly the bytes cpmemu's fif.c client exchanges with the server.
 * LOCAL USE ONLY (see README.md).
 *
 *   gcc -std=c11 -Wall -Wextra -o f8_wiretest.exe \
 *       fif_geom.c fif_disk.c fif_image.c fif_directory.c fif_dirfs.c \
 *       fif_diskmap.c fif_wire.c f8_wiretest.c && ./f8_wiretest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <dirent.h>
#include <sys/stat.h>

#include "fif_disk.h"
#include "fif_image.h"
#include "fif_wire.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do {                                   \
    if (cond) { g_pass++; }                                     \
    else { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } \
} while (0)

#define ADIR "f8_a.unpacked"
#define BIMG "f8_b.dsk"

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

/* build a request line (no trailing '\n'): '&' + base64(DD[+data] + CRC). */
static int make_frame(int unit, int cmd, int trk, int sec, uint16_t dma,
                      const uint8_t *data, int datalen, char *out) {
    uint8_t payload[7 + FIF_SEC_SZ];
    payload[0] = (uint8_t)((cmd << 4) | (unit & 0x0F));
    payload[1] = 0; payload[2] = 0;
    payload[3] = (uint8_t)trk; payload[4] = (uint8_t)sec;
    payload[5] = (uint8_t)(dma & 0xFF); payload[6] = (uint8_t)(dma >> 8);
    int plen = 7;
    if (data && datalen == FIF_SEC_SZ) { memcpy(payload + 7, data, FIF_SEC_SZ); plen = 7 + FIF_SEC_SZ; }

    uint8_t msg[7 + FIF_SEC_SZ + 2];
    memcpy(msg, payload, (size_t)plen);
    uint16_t cc = fif_crc16(payload, (size_t)plen);
    msg[plen] = (uint8_t)(cc >> 8); msg[plen + 1] = (uint8_t)cc;

    out[0] = '&';
    size_t el = fif_b64_encode(msg, (size_t)plen + 2, out + 1);
    return (int)(1 + el);
}

/* decode a READ response "&"+base64(128+crc)+"\n" into data[128]; 0 on ok. */
static int decode_read(const char *resp, int rlen, uint8_t data[FIF_SEC_SZ]) {
    if (rlen < 2 || resp[0] != '&') return -1;
    int blen = rlen - 1;                       /* drop leading '&' */
    if (resp[rlen - 1] == '\n') blen--;        /* drop trailing '\n' */
    uint8_t dec[200];
    int dl = fif_b64_decode(resp + 1, (size_t)blen, dec);
    if (dl != FIF_SEC_SZ + 2) return -1;
    if (fif_crc16(dec, (size_t)dl) != 0) return -1;
    memcpy(data, dec, FIF_SEC_SZ);
    return 0;
}

int main(void) {
    printf("FIF core F8 (wire dispatch) test\n");

    rmrf(ADIR); rmrf(BIMG);
    mk(ADIR); mk(ADIR "/0");
    wf(ADIR "/0/HELLO.TXT", 200);
    fif_image_format_new(BIMG, &FIF_GEOM_DSK);

    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { printf("OOM\n"); return 2; }
    fif_drivemap_init(dm);
    CHECK(fif_mount_dir(dm, 1, ADIR, 0) == FIF_OK, "mount A (dir)");
    CHECK(fif_mount_image(dm, 2, BIMG, 0) == FIF_OK, "mount B (image)");

    char line[400], resp[400];

    /* ---- init handshake --------------------------------------------- */
    {
        int rl = fif_wire_dispatch(dm, "^", 1, resp, sizeof resp);
        CHECK(rl == 2 && resp[0] == '^' && resp[1] == '\n', "^ -> ^\\n handshake");
    }

    /* ---- READ A's directory sector via a real frame ----------------- */
    {
        int ll = make_frame(1, 2 /*READ*/, 2, 1, 0x80, NULL, 0, line);
        int rl = fif_wire_dispatch(dm, line, (size_t)ll, resp, sizeof resp);
        uint8_t got[FIF_SEC_SZ];
        int okdec = decode_read(resp, rl, got) == 0;
        /* compare to a direct read of the same sector */
        uint8_t ref[FIF_SEC_SZ]; int reflen = -1, ou = -1;
        fif_execute_command(dm, &(fif_command_t){ .unit=1,.cmd=FIF_CMD_READ,.track=2,.sector=1 },
                            ref, &reflen, &ou);
        CHECK(okdec && memcmp(got, ref, FIF_SEC_SZ) == 0,
              "READ frame returns A's dir sector (matches direct read)");
        CHECK(got[1] == 'H' && got[2] == 'E', "decoded sector names HELLO");
    }

    /* ---- WRITE then READ a sector of image B via frames ------------- */
    {
        uint8_t pat[FIF_SEC_SZ]; memset(pat, 0x3C, sizeof pat);
        int ll = make_frame(2, 1 /*WRITE*/, 10, 4, 0x80, pat, FIF_SEC_SZ, line);
        int rl = fif_wire_dispatch(dm, line, (size_t)ll, resp, sizeof resp);
        CHECK(rl == 2 && resp[0] == '&' && resp[1] == '\n', "WRITE frame -> &\\n");

        ll = make_frame(2, 2 /*READ*/, 10, 4, 0x80, NULL, 0, line);
        rl = fif_wire_dispatch(dm, line, (size_t)ll, resp, sizeof resp);
        uint8_t got[FIF_SEC_SZ];
        int ok = decode_read(resp, rl, got) == 0;
        for (int i = 0; ok && i < FIF_SEC_SZ; i++) if (got[i] != 0x3C) ok = 0;
        CHECK(ok, "READ frame returns the bytes the WRITE frame stored");
    }

    /* ---- bad unit -> '#' C2 '\n' ------------------------------------ */
    {
        int ll = make_frame(0, 2, 0, 1, 0x80, NULL, 0, line);
        int rl = fif_wire_dispatch(dm, line, (size_t)ll, resp, sizeof resp);
        CHECK(rl == 3 && resp[0] == '#' && (uint8_t)resp[1] == 0xC2 && resp[2] == '\n',
              "unit 0 -> '#' C2 '\\n'");
    }

    /* ---- corrupt CRC -> "*CRCBAD\n" --------------------------------- */
    {
        int ll = make_frame(1, 2, 2, 1, 0x80, NULL, 0, line);
        line[3] ^= 0x01;                       /* flip a base64 char */
        int rl = fif_wire_dispatch(dm, line, (size_t)ll, resp, sizeof resp);
        CHECK(rl >= 2 && resp[0] == '*', "corrupted frame -> '*' error (%.*s)", rl-1, resp);
    }

    fif_drivemap_close(dm);
    free(dm);
    rmrf(ADIR); rmrf(BIMG);

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
