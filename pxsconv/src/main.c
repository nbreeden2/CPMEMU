/* pxsconv - pictures to and from Cromemco SDI .PXS files.
 *
 * Part of CPMEMU (PXS_TOOLS.md). Writes files that Cromemco's PIXLOAD
 * and PRESENT load, and that PXSHOW shows under CP/M. */
#include "image.h"
#include "pxs.h"
#include "stb_image.h"
#include "stb_image_write.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char USAGE[] =
"pxsconv - pictures to and from Cromemco SDI .PXS files\n"
"\n"
"  pxsconv [options] PICTURE OUT.PXS     a picture (PNG JPG BMP GIF TGA) to PXS\n"
"  pxsconv -d IN.PXS OUT.PNG             a PXS file back to a picture\n"
"  pxsconv -i IN.PXS ...                 what is in a PXS file\n"
"\n"
"Options for a picture:\n"
"  -m nybble    378 x 241, 16 colours (the default)\n"
"  -m bit       756 x 482, 2 colours (Colour Map slots 0 and 15)\n"
"  --fit        the whole picture, borders round it (the default)\n"
"  --fill       fill the screen, cropping what doesn't fit\n"
"  --stretch    fill the screen, changing the picture's shape\n"
"  --dither fs | ordered | none   (default fs = Floyd-Steinberg)\n"
"  --grey       16 greys instead of the best 16 colours\n"
"  --palette FILE        use this Colour Map (16 lines, see below)\n"
"  --save-palette FILE   write the Colour Map used\n"
"  --border RRGGBB       colour of the --fit borders (default 000000)\n"
"  --preview FILE.PNG    also write the picture as the SDI will show it\n"
"\n"
"A palette file has 16 lines, slot 0 first, each three hex digits of\n"
"red, green and blue (0-F each), e.g. F80 = orange. # starts a comment.\n"
"In bit mode slot 0 is a clear bit and slot 15 a set bit.\n"
"\n"
"The PXS file holds the whole 48K page, Colour Map and mode included.\n"
"Show it under CP/M with PXSHOW, or under CDOS with Cromemco's PIXLOAD.\n";

static void usage_exit(void) {
    fputs(USAGE, stderr);
    exit(2);
}

static void die(const char *fmt, const char *arg) {
    fprintf(stderr, "pxsconv: ");
    fprintf(stderr, fmt, arg);
    fputc('\n', stderr);
    exit(1);
}

static uint8_t *read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) die("can't open %s", path);
    size_t cap = 65536, len = 0;
    uint8_t *buf = malloc(cap);
    size_t got;
    while (buf && (got = fread(buf + len, 1, cap - len, f)) > 0) {
        len += got;
        if (len == cap) {
            uint8_t *b2 = realloc(buf, cap *= 2);
            if (!b2) { free(buf); buf = NULL; }
            buf = b2;
        }
    }
    fclose(f);
    if (!buf) die("out of memory reading %s", path);
    *n = len;
    return buf;
}

static void write_all(const char *path, const uint8_t *d, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(d, 1, n, f) != n || fclose(f) != 0)
        die("can't write %s", path);
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = toupper(c);
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void read_palette(const char *path, uint8_t cm[16][3]) {
    FILE *f = fopen(path, "r");
    if (!f) die("can't open palette %s", path);
    char line[256];
    int slot = 0;
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        char *hash = strchr(p, '#');
        if (hash) *hash = 0;
        while (isspace((unsigned char)*p)) p++;
        if (!*p) continue;
        if (slot >= 16) die("%s: more than 16 colours", path);
        for (int c = 0; c < 3; c++) {
            int v = hexval((unsigned char)p[c]);
            if (v < 0) die("%s: each line is three hex digits, e.g. F80", path);
            cm[slot][c] = (uint8_t)v;
        }
        p += 3;
        while (isspace((unsigned char)*p)) p++;
        if (*p) die("%s: each line is three hex digits, e.g. F80", path);
        slot++;
    }
    fclose(f);
    if (slot != 16) die("%s: needs 16 colours", path);
}

static void save_palette(const char *path, const uint8_t cm[16][3]) {
    FILE *f = fopen(path, "w");
    if (!f) die("can't write %s", path);
    fprintf(f, "# SDI Colour Map, slot 0 first: red green blue, 0-F each\n");
    for (int s = 0; s < 16; s++)
        fprintf(f, "%X%X%X\n", cm[s][0], cm[s][1], cm[s][2]);
    if (fclose(f) != 0) die("can't write %s", path);
}

/* CP/M names are 8.3: warn, as a longer name is cut short on the way in. */
static void check_cpm_name(const char *path) {
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;
    const char *dot = strrchr(base, '.');
    size_t nlen = dot ? (size_t)(dot - base) : strlen(base);
    size_t elen = dot ? strlen(dot + 1) : 0;
    int bad = nlen < 1 || nlen > 8 || elen > 3;
    for (const char *p = base; *p && !bad; p++)
        if (p != dot && (strchr(" <>.,;:=?*[]|()/\\\"", *p) || (unsigned char)*p > 126))
            bad = 1;
    if (bad)
        fprintf(stderr, "pxsconv: note: %s is not a CP/M 8.3 name "
                        "(up to 8 letters, a dot, up to 3)\n", base);
}

static void write_png(const char *path, const uint8_t *page) {
    int w, h;
    uint8_t *rgb = pxs_render(page, &w, &h);
    if (!rgb || !stbi_write_png(path, w, h, 3, rgb, w * 3))
        die("can't write %s", path);
    free(rgb);
}

static void decode_file(const char *path, uint8_t *page, pxs_info_t *info) {
    size_t n;
    uint8_t *d = read_all(path, &n);
    char err[128];
    if (pxs_decode(d, n, page, info, err, sizeof err) != 0) {
        fprintf(stderr, "pxsconv: %s: %s\n", path, err);
        exit(1);
    }
    free(d);
}

int main(int argc, char **argv) {
    conv_opts_t o;
    memset(&o, 0, sizeof o);
    o.mode = MODE_NYBBLE;
    o.fit = FIT_FIT;
    o.dither = DITHER_FS;
    int cmd = 0;                          /* 0 convert, 'd', 'i', 'p', 'r' */
    const char *preview = NULL, *savepal = NULL, *raw = NULL;
    const char *pos[64];
    int npos = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
#define NEED() do { if (i + 1 >= argc) usage_exit(); } while (0)
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { fputs(USAGE, stdout); return 0; }
        else if (!strcmp(a, "-d")) cmd = 'd';
        else if (!strcmp(a, "-i")) cmd = 'i';
        else if (!strcmp(a, "--pack")) cmd = 'p';   /* tests: 48K page -> PXS */
        else if (!strcmp(a, "--unpack")) cmd = 'r'; /* tests: PXS -> 48K page */
        else if (!strcmp(a, "--raw")) { NEED(); raw = argv[++i]; } /* tests */
        else if (!strcmp(a, "-m")) {
            NEED();
            a = argv[++i];
            if (!strcmp(a, "nybble")) o.mode = MODE_NYBBLE;
            else if (!strcmp(a, "bit")) o.mode = MODE_BIT;
            else die("-m: nybble or bit, not %s", a);
        }
        else if (!strcmp(a, "--fit")) o.fit = FIT_FIT;
        else if (!strcmp(a, "--fill")) o.fit = FIT_FILL;
        else if (!strcmp(a, "--stretch")) o.fit = FIT_STRETCH;
        else if (!strcmp(a, "--dither")) {
            NEED();
            a = argv[++i];
            if (!strcmp(a, "fs")) o.dither = DITHER_FS;
            else if (!strcmp(a, "ordered")) o.dither = DITHER_ORDERED;
            else if (!strcmp(a, "none")) o.dither = DITHER_NONE;
            else die("--dither: fs, ordered or none, not %s", a);
        }
        else if (!strcmp(a, "--grey") || !strcmp(a, "--gray")) o.grey = 1;
        else if (!strcmp(a, "--palette")) {
            NEED();
            read_palette(argv[++i], o.palette);
            o.have_palette = 1;
        }
        else if (!strcmp(a, "--save-palette")) { NEED(); savepal = argv[++i]; }
        else if (!strcmp(a, "--preview")) { NEED(); preview = argv[++i]; }
        else if (!strcmp(a, "--border")) {
            NEED();
            a = argv[++i];
            if (*a == '#') a++;
            int ok = strlen(a) == 6;
            for (int c = 0; c < 3 && ok; c++) {
                int hi = hexval((unsigned char)a[c * 2]), lo = hexval((unsigned char)a[c * 2 + 1]);
                if (hi < 0 || lo < 0) ok = 0;
                else o.border[c] = (uint8_t)(hi * 16 + lo);
            }
            if (!ok) die("--border: six hex digits, e.g. 000080, not %s", a);
        }
        else if (a[0] == '-' && a[1]) die("unknown option %s (pxsconv -h for help)", a);
        else if (npos < 64) pos[npos++] = a;
#undef NEED
    }

    uint8_t *page = malloc(PXS_PAGE);
    if (!page) die("%s", "out of memory");

    if (cmd == 'i') {
        if (npos < 1) usage_exit();
        for (int k = 0; k < npos; k++) {
            pxs_info_t info;
            size_t n;
            uint8_t *d = read_all(pos[k], &n);
            free(d);
            decode_file(pos[k], page, &info);
            uint8_t cm[16][3];
            pxs_colour_map(page, cm);
            int bit = page[PXS_P82] & 0x04;
            printf("%s: %zu bytes (picture data ends at %zu), %s, "
                   "82h=%02Xh 83h=%02Xh, run width %d, escape %02Xh, %d runs\n",
                   pos[k], n, info.used, bit ? "bit option (756x482 grid)"
                   : "nybble (378x241)", page[PXS_P82], page[PXS_P83],
                   info.run_bits, info.escape, info.runs);
            printf("  Colour Map:");
            for (int s = 0; s < 16; s++)
                printf(" %X%X%X", cm[s][0], cm[s][1], cm[s][2]);
            printf("\n");
        }
        return 0;
    }
    if (cmd == 'd') {
        if (npos != 2) usage_exit();
        decode_file(pos[0], page, NULL);
        write_png(pos[1], page);
        return 0;
    }
    if (cmd == 'r') {
        if (npos != 2) usage_exit();
        decode_file(pos[0], page, NULL);
        write_all(pos[1], page, PXS_PAGE);
        return 0;
    }

    if (npos != 2) usage_exit();
    if (cmd == 'p') {
        size_t n;
        uint8_t *d = read_all(pos[0], &n);
        if (n != PXS_PAGE) die("%s: a page is 49152 bytes", pos[0]);
        memcpy(page, d, PXS_PAGE);
        free(d);
    } else {
        int sw, sh, nc;
        uint8_t *src = stbi_load(pos[0], &sw, &sh, &nc, 3);
        if (!src) {
            fprintf(stderr, "pxsconv: %s: %s\n", pos[0], stbi_failure_reason());
            return 1;
        }
        int tw, th;
        float *img = image_scale(src, sw, sh, &o, &tw, &th);
        stbi_image_free(src);
        if (!img) die("%s", "out of memory");
        uint8_t *idx = malloc((size_t)tw * th);
        uint8_t cm[16][3];
        if (!idx) die("%s", "out of memory");
        image_quantize(img, tw, th, &o, idx, cm);
        image_to_page(idx, cm, o.mode, page);
        free(img);
        free(idx);
        if (savepal) save_palette(savepal, cm);
    }
    size_t n;
    uint8_t *pxs = pxs_encode(page, 0, 0, &n);
    if (!pxs) die("%s", "could not encode the picture");
    check_cpm_name(pos[1]);
    write_all(pos[1], pxs, n);
    free(pxs);
    if (raw) write_all(raw, page, PXS_PAGE);
    if (preview) write_png(preview, page);
    free(page);
    return 0;
}
