/* image.c - an ordinary picture -> an SDI 48K page.
 *
 * Scale: the SDI's picture fills a 4:3 screen with 378 x 241 (or 756 x
 * 482) pixels, so a pixel is about 0.85 as wide as it is tall. The
 * picture is scaled for that shape: area-averaged when shrinking,
 * bilinear when growing.
 * Colours: 16 slots, each 4 bits of red, green and blue (sdi-display
 * shows intensity v as v * 17). Median cut, then k-means, then rounded
 * to 4 bits; slots sorted dark to light.
 * Dither: Floyd-Steinberg (serpentine), ordered (Bayer 8x8) or none. */
#include "image.h"
#include "pxs.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SCREEN_ASPECT (4.0 / 3.0)

static void mode_size(int mode, int *tw, int *th) {
    if (mode == MODE_BIT) { *tw = 189 * 4; *th = 241 * 2; }
    else                  { *tw = 189 * 2; *th = 241; }
}

/* ---------------------------------------------------------------- scale */

typedef struct {
    int    *first, *count;     /* per target pixel: source run */
    float  *w;                 /* weights, `stride` per target pixel */
    float  *outside;           /* weight that falls off the picture */
    int     stride;
} axis_t;

/* Weights mapping target pixels 0..tn-1 onto source pixels 0..sn-1,
 * where the picture covers target [d0, d0 + dlen). */
static int axis_make(axis_t *ax, int sn, int tn, double d0, double dlen) {
    double scale = sn / dlen;               /* source pixels per target */
    ax->stride = (int)ceil(scale) + 3;
    ax->first = malloc(tn * sizeof(int));
    ax->count = malloc(tn * sizeof(int));
    ax->outside = malloc(tn * sizeof(float));
    ax->w = calloc((size_t)tn * ax->stride, sizeof(float));
    if (!ax->first || !ax->count || !ax->outside || !ax->w) return -1;
    for (int t = 0; t < tn; t++) {
        double a = (t - d0) * scale, b = (t + 1 - d0) * scale;
        float *w = ax->w + (size_t)t * ax->stride;
        double out = 0;
        int first = 0, n = 0;
        if (scale >= 1.0) {                 /* shrink: box */
            int i0 = (int)floor(a), i1 = (int)ceil(b);
            first = i0 < 0 ? 0 : i0;
            for (int i = i0; i < i1; i++) {
                double ov = fmin(b, i + 1.0) - fmax(a, (double)i);
                if (ov <= 0) continue;
                if (i < 0 || i >= sn) out += ov;
                else if (n < ax->stride) w[i - first] += (float)ov, n = i - first + 1;
            }
            double tot = b - a;
            for (int k = 0; k < n; k++) w[k] = (float)(w[k] / tot);
            out /= tot;
        } else {                            /* grow: bilinear */
            double c = (a + b) / 2 - 0.5;
            if (c < -0.5 || c > sn - 0.5) {
                out = 1.0;
            } else {
                int i0 = (int)floor(c);
                double f = c - i0;
                int lo = i0 < 0 ? 0 : i0, hi = i0 + 1 >= sn ? sn - 1 : i0 + 1;
                first = lo;
                if (hi == lo) { w[0] = 1.0f; n = 1; }
                else { w[0] = (float)(1 - f); w[1] = (float)f; n = 2; }
            }
        }
        ax->first[t] = first;
        ax->count[t] = n;
        ax->outside[t] = (float)out;
    }
    return 0;
}

static void axis_free(axis_t *ax) {
    free(ax->first); free(ax->count); free(ax->w); free(ax->outside);
}

float *image_scale(const uint8_t *src, int sw, int sh, const conv_opts_t *o,
                   int *tw_out, int *th_out) {
    int tw, th;
    mode_size(o->mode, &tw, &th);
    double par = SCREEN_ASPECT / ((double)tw / th);   /* pixel width/height */
    double W = tw * par, H = th;                      /* screen, row units */
    double kx, ky;
    if (o->fit == FIT_STRETCH) {
        kx = W / sw; ky = H / sh;
    } else {
        double k = (o->fit == FIT_FILL) ? fmax(W / sw, H / sh)
                                        : fmin(W / sw, H / sh);
        kx = ky = k;
    }
    double dw = sw * kx / par, dh = sh * ky;          /* in target pixels */
    double dx = (tw - dw) / 2, dy = (th - dh) / 2;

    axis_t ax, ay;
    memset(&ax, 0, sizeof ax);
    memset(&ay, 0, sizeof ay);
    float *img = malloc((size_t)tw * th * 3 * sizeof(float));
    if (!img || axis_make(&ax, sw, tw, dx, dw) || axis_make(&ay, sh, th, dy, dh)) {
        free(img); axis_free(&ax); axis_free(&ay);
        return NULL;
    }
    for (int y = 0; y < th; y++) {
        const float *wy = ay.w + (size_t)y * ay.stride;
        float iny = 0;
        for (int j = 0; j < ay.count[y]; j++) iny += wy[j];
        for (int x = 0; x < tw; x++) {
            const float *wx = ax.w + (size_t)x * ax.stride;
            float inx = 0;
            for (int i = 0; i < ax.count[x]; i++) inx += wx[i];
            float acc[3] = {0, 0, 0};
            for (int j = 0; j < ay.count[y]; j++) {
                const uint8_t *row = src + ((size_t)(ay.first[y] + j) * sw) * 3;
                for (int i = 0; i < ax.count[x]; i++) {
                    const uint8_t *p = row + (size_t)(ax.first[x] + i) * 3;
                    float wt = wx[i] * wy[j];
                    acc[0] += wt * p[0]; acc[1] += wt * p[1]; acc[2] += wt * p[2];
                }
            }
            float outw = 1.0f - inx * iny;
            float *d = img + ((size_t)y * tw + x) * 3;
            for (int c = 0; c < 3; c++) d[c] = acc[c] + outw * o->border[c];
        }
    }
    axis_free(&ax);
    axis_free(&ay);
    *tw_out = tw;
    *th_out = th;
    return img;
}

/* ---------------------------------------------------------------- colours */

static float dist2(const float *a, const float *b) {
    float dr = a[0] - b[0], dg = a[1] - b[1], db = a[2] - b[2];
    return 2 * dr * dr + 4 * dg * dg + 3 * db * db;
}

static int nearest(const float *p, const float pal[][3], const int *cand,
                   int ncand) {
    int best = cand[0];
    float bd = dist2(p, pal[cand[0]]);
    for (int k = 1; k < ncand; k++) {
        float d = dist2(p, pal[cand[k]]);
        if (d < bd) { bd = d; best = cand[k]; }
    }
    return best;
}

static const float *g_sort_img;
static int g_sort_ch;
static int cmp_ch(const void *a, const void *b) {
    float va = g_sort_img[*(const int *)a * 3 + g_sort_ch];
    float vb = g_sort_img[*(const int *)b * 3 + g_sort_ch];
    return (va > vb) - (va < vb);
}

/* Median cut to `k` boxes; their means go into cen. Returns boxes made. */
static int median_cut(const float *img, int n, int k, float cen[][3]) {
    int *ix = malloc(n * sizeof(int));
    if (!ix) return 0;
    for (int i = 0; i < n; i++) ix[i] = i;
    int bs[16], be[16], nb = 1;
    bs[0] = 0; be[0] = n;
    while (nb < k) {
        int pick = -1, pch = 0;
        float prange = 0;
        for (int b = 0; b < nb; b++) {
            if (be[b] - bs[b] < 2) continue;
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
            for (int i = bs[b]; i < be[b]; i++)
                for (int c = 0; c < 3; c++) {
                    float v = img[ix[i] * 3 + c];
                    if (v < lo[c]) lo[c] = v;
                    if (v > hi[c]) hi[c] = v;
                }
            for (int c = 0; c < 3; c++)
                if (hi[c] - lo[c] > prange) { prange = hi[c] - lo[c]; pick = b; pch = c; }
        }
        if (pick < 0 || prange < 1.0f) break;           /* nothing to split */
        g_sort_img = img; g_sort_ch = pch;
        qsort(ix + bs[pick], be[pick] - bs[pick], sizeof(int), cmp_ch);
        int mid = (bs[pick] + be[pick]) / 2;
        bs[nb] = mid; be[nb] = be[pick]; be[pick] = mid;
        nb++;
    }
    for (int b = 0; b < nb; b++) {
        double s[3] = {0, 0, 0};
        for (int i = bs[b]; i < be[b]; i++)
            for (int c = 0; c < 3; c++) s[c] += img[ix[i] * 3 + c];
        for (int c = 0; c < 3; c++) cen[b][c] = (float)(s[c] / (be[b] - bs[b]));
    }
    free(ix);
    return nb;
}

static void kmeans(const float *img, int n, int k, float cen[][3], int iters) {
    static const int all[16] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
    for (int it = 0; it < iters; it++) {
        double sum[16][3] = {{0}};
        long cnt[16] = {0};
        int far = 0;
        float fard = -1;
        for (int i = 0; i < n; i++) {
            const float *p = img + (size_t)i * 3;
            int c = nearest(p, cen, all, k);
            float d = dist2(p, cen[c]);
            if (d > fard) { fard = d; far = i; }
            cnt[c]++;
            for (int ch = 0; ch < 3; ch++) sum[c][ch] += p[ch];
        }
        for (int c = 0; c < k; c++) {
            if (cnt[c]) {
                for (int ch = 0; ch < 3; ch++) cen[c][ch] = (float)(sum[c][ch] / cnt[c]);
            } else {                     /* empty: take the worst-fit pixel */
                memcpy(cen[c], img + (size_t)far * 3, sizeof(float) * 3);
            }
        }
    }
}

static int q4(float v) {                 /* 0-255 -> 0-15 */
    int q = (int)floorf(v / 17.0f + 0.5f);
    return q < 0 ? 0 : q > 15 ? 15 : q;
}

static int cmp_lum(const void *a, const void *b) {
    const uint8_t *x = a, *y = b;
    int lx = 299 * x[0] + 587 * x[1] + 114 * x[2];
    int ly = 299 * y[0] + 587 * y[1] + 114 * y[2];
    if (lx != ly) return lx - ly;
    return memcmp(x, y, 3);
}

static void choose_map(const float *img, int n, uint8_t cm[16][3]) {
    float cen[16][3];
    int nb = median_cut(img, n, 16, cen);
    if (nb < 1) { memset(cm, 0, 48); return; }
    for (int b = nb; b < 16; b++) memcpy(cen[b], cen[0], sizeof cen[0]);
    if (nb == 16) kmeans(img, n, 16, cen, 10);
    else          kmeans(img, n, nb, cen, 10);
    for (int s = 0; s < 16; s++)
        for (int c = 0; c < 3; c++) cm[s][c] = (uint8_t)q4(cen[s < nb ? s : 0][c]);
    qsort(cm, 16, 3, cmp_lum);
}

static const int BAYER8[8][8] = {
    { 0, 32,  8, 40,  2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26},
    {12, 44,  4, 36, 14, 46,  6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
    { 3, 35, 11, 43,  1, 33,  9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
    {15, 47,  7, 39, 13, 45,  5, 37}, {63, 31, 55, 23, 61, 29, 53, 21},
};

void image_quantize(float *img, int tw, int th, const conv_opts_t *o,
                    uint8_t *idx, uint8_t cm[16][3]) {
    int n = tw * th;
    int cand[16], ncand;
    if (o->mode == MODE_BIT) {
        if (o->have_palette) memcpy(cm, o->palette, 48);
        else for (int s = 0; s < 16; s++) cm[s][0] = cm[s][1] = cm[s][2] = (uint8_t)s;
        cand[0] = 0; cand[1] = 15; ncand = 2;        /* clear bit / set bit */
    } else {
        if (o->have_palette) memcpy(cm, o->palette, 48);
        else if (o->grey) for (int s = 0; s < 16; s++) cm[s][0] = cm[s][1] = cm[s][2] = (uint8_t)s;
        else choose_map(img, n, cm);
        for (int s = 0; s < 16; s++) cand[s] = s;
        ncand = 16;
    }
    float pal[16][3];
    for (int s = 0; s < 16; s++)
        for (int c = 0; c < 3; c++) pal[s][c] = cm[s][c] * 17.0f;

    if (o->dither == DITHER_FS) {
        for (int y = 0; y < th; y++) {
            int rev = y & 1;                          /* serpentine */
            for (int k = 0; k < tw; k++) {
                int x = rev ? tw - 1 - k : k, dir = rev ? -1 : 1;
                float *p = img + ((size_t)y * tw + x) * 3;
                for (int c = 0; c < 3; c++) p[c] = p[c] < 0 ? 0 : p[c] > 255 ? 255 : p[c];
                int s = nearest(p, pal, cand, ncand);
                idx[y * tw + x] = (uint8_t)s;
                float e[3];
                for (int c = 0; c < 3; c++) e[c] = p[c] - pal[s][c];
#define SPREAD(dx, dy, f) do {                                            \
                int xx = x + (dx), yy = y + (dy);                         \
                if (xx >= 0 && xx < tw && yy < th) {                      \
                    float *q = img + ((size_t)yy * tw + xx) * 3;          \
                    for (int c = 0; c < 3; c++) q[c] += e[c] * (f);       \
                } } while (0)
                SPREAD(dir, 0, 7.0f / 16);
                SPREAD(-dir, 1, 3.0f / 16);
                SPREAD(0, 1, 5.0f / 16);
                SPREAD(dir, 1, 1.0f / 16);
#undef SPREAD
            }
        }
    } else {
        float spread = (o->mode == MODE_BIT) ? 255.0f : 48.0f;
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++) {
                float p[3];
                const float *src = img + ((size_t)y * tw + x) * 3;
                float off = 0;
                if (o->dither == DITHER_ORDERED)
                    off = ((BAYER8[y & 7][x & 7] + 0.5f) / 64.0f - 0.5f) * spread;
                for (int c = 0; c < 3; c++) p[c] = src[c] + off;
                idx[y * tw + x] = (uint8_t)nearest(p, pal, cand, ncand);
            }
    }
}

/* ---------------------------------------------------------------- page */

static const uint8_t BITMASK_X4[8] = {0x01, 0x02, 0x10, 0x20,
                                      0x04, 0x08, 0x40, 0x80};

void image_to_page(const uint8_t *idx, const uint8_t cm[16][3], int mode,
                   uint8_t *page) {
    memset(page, 0, PXS_PAGE);
    page[PXS_P83] = 0x01;                 /* as in Cromemco's files */
    if (mode == MODE_BIT) {
        page[PXS_P82] = 0xC4;             /* on, 48K, bit option */
        for (int col = 0; col < 3; col++) /* every segment hi-res */
            memset(page + col * 0x100, 0xFF, 241);
        for (int y = 0; y < 482; y++)
            for (int x = 0; x < 756; x++)
                if (idx[y * 756 + x] == 15)
                    page[(3 + (x >> 2)) * 0x100 + (y >> 1)] |=
                        BITMASK_X4[((y & 1) << 2) | (x & 3)];
    } else {
        page[PXS_P82] = 0xC0;             /* on, 48K, nybble */
        for (int y = 0; y < 241; y++)
            for (int x = 0; x < 378; x++)
                page[(3 + (x >> 1)) * 0x100 + y] |=
                    (uint8_t)(idx[y * 378 + x] << ((x & 1) ? 4 : 0));
    }
    pxs_set_colour_map(page, cm);
}
