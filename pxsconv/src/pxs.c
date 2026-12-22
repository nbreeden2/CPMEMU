/* pxs.c - PXS decode / encode / render. A port of
 * cpmemu/tests/sdi/pxs.py; keep the two in step (pxsconv_check.py
 * compares their files byte for byte). */
#include "pxs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ALG     3
#define HDR1    0x14            /* header byte 1 in all of Cromemco's files */
#define MIN_RUN 2               /* PIXLOAD copies a run with LDIR, count n-1:
                                   n = 1 would give BC = 0 = a 64K copy */

/* ---------------------------------------------------------------- decode */

static int bit_of(const uint8_t *b, int i) {     /* node i (1-255) flag */
    i -= 1;
    return (b[i >> 3] >> (7 - (i & 7))) & 1;
}

int pxs_decode(const uint8_t *d, size_t n, uint8_t *page, pxs_info_t *info,
               char *err, size_t errn) {
    if (n < PXS_HDR) {
        snprintf(err, errn, "insufficient header");
        return -1;
    }
    if (d[0] != ALG) {
        snprintf(err, errn, "algorithm %d, only %d is known", d[0], ALG);
        return -1;
    }
    int rb = d[2], esc = d[3];
    int sym[256], child[2][256], leaf[2][256];
    sym[0] = d[0x103];
    for (int i = 1; i < 256; i++) {
        sym[i] = d[0x004 + i - 1];
        child[0][i] = d[0x104 + i - 1];
        child[1][i] = d[0x223 + i - 1];
        leaf[0][i] = bit_of(d + 0x203, i);
        leaf[1][i] = bit_of(d + 0x322, i);
    }
    child[0][0] = child[1][0] = leaf[0][0] = leaf[1][0] = 0;

    size_t pos = PXS_HDR;
    int nbit = 0;
#define NEXT_BIT(b) do {                                                \
        if (pos >= n) { snprintf(err, errn, "file ends inside the picture"); \
                        return -1; }                                    \
        (b) = (d[pos] >> (7 - nbit)) & 1;                               \
        if (++nbit == 8) { nbit = 0; pos++; }                           \
    } while (0)

    size_t out = 0;
    int prev = 0, node = 0xFF, runs = 0;
    while (out < PXS_PAGE) {
        int b;
        NEXT_BIT(b);
        int nxt = child[b][node];
        if (!leaf[b][node]) {
            node = nxt;
            continue;
        }
        node = 0xFF;
        int s = sym[nxt];
        if (s != esc) {
            prev = (prev + s) & 0xFF;
            page[out++] = (uint8_t)prev;
            continue;
        }
        int cnt = 0;
        for (int i = 0; i < rb; i++) {
            NEXT_BIT(b);
            cnt = (cnt << 1) | b;
        }
        if (cnt == 0) {
            prev = (prev + esc) & 0xFF;
            page[out++] = (uint8_t)prev;
        } else {
            if (cnt < MIN_RUN) {
                snprintf(err, errn, "run of 1 (PIXLOAD would copy 64K)");
                return -1;
            }
            if (out + (size_t)cnt > PXS_PAGE) {
                snprintf(err, errn, "a run goes past FFFFh");
                return -1;
            }
            memset(page + out, prev, (size_t)cnt);
            out += (size_t)cnt;
            runs++;
        }
    }
#undef NEXT_BIT
    if (info) {
        info->run_bits = rb;
        info->escape = esc;
        info->runs = runs;
        info->used = pos + (nbit > 0);
    }
    return 0;
}

/* ---------------------------------------------------------------- encode */

typedef struct { uint8_t run; uint16_t v; } tok_t;   /* run: v = count */

static int choose_escape(const uint8_t *page) {
    long count[256] = {0};
    int prev = 0;
    for (int i = 0; i < PXS_PAGE; i++) {
        count[(page[i] - prev) & 0xFF]++;
        prev = page[i];
    }
    int best = 0;
    for (int s = 1; s < 256; s++)
        if (count[s] < count[best]) best = s;
    return best;
}

static size_t tokens(const uint8_t *page, int esc, int rb, int min_run,
                     tok_t *t) {
    int top = (1 << rb) - 1;
    size_t nt = 0;
    int prev = 0, i = 0;
    while (i < PXS_PAGE) {
        int j = i;
        while (j < PXS_PAGE && page[j] == prev) j++;
        int run = j - i;
        if (run >= min_run) {
            while (run >= min_run) {
                int k = run < top ? run : top;     /* >= min_run >= 2 */
                t[nt].run = 1; t[nt].v = (uint16_t)k; nt++;
                run -= k;
                i += k;
            }
            continue;                    /* 0-1 left: plain deltas */
        }
        int s = (page[i] - prev) & 0xFF;
        if (s == esc) { t[nt].run = 1; t[nt].v = 0; }
        else          { t[nt].run = 0; t[nt].v = (uint16_t)s; }
        nt++;
        prev = page[i];
        i++;
    }
    return nt;
}

/* Huffman, as pxs.py: leaves in symbol order, merge the two smallest by
 * (count, age), the first popped going left. Nodes 0..255 are leaves
 * (symbol = index), 256.. are inner. */
typedef struct {
    long count[512];
    int  kids[512][2];
    int  root;
} huff_t;

static void huffman(const long freq[256], huff_t *h) {
    int active[512], age[512], na = 0, next_age = 0;
    for (int s = 0; s < 256; s++)
        if (freq[s] > 0) {
            h->count[s] = freq[s];
            age[s] = next_age++;
            active[na++] = s;
        }
    if (na == 0) {
        h->count[0] = 1; age[0] = next_age++; active[na++] = 0;
    }
    if (na == 1) {                       /* a tree needs two leaves */
        int s = (active[0] + 1) & 0xFF;
        h->count[s] = 0; age[s] = next_age++; active[na++] = s;
    }
    int inner = 256;
    while (na > 1) {
        int pick[2];
        for (int p = 0; p < 2; p++) {
            int bi = 0;
            for (int i = 1; i < na; i++) {
                int a = active[i], b = active[bi];
                if (h->count[a] < h->count[b] ||
                    (h->count[a] == h->count[b] && age[a] < age[b]))
                    bi = i;
            }
            pick[p] = active[bi];
            active[bi] = active[--na];
        }
        h->count[inner] = h->count[pick[0]] + h->count[pick[1]];
        h->kids[inner][0] = pick[0];
        h->kids[inner][1] = pick[1];
        age[inner] = next_age++;
        active[na++] = inner++;
    }
    h->root = active[0];
}

static void depths(const huff_t *h, int node, int depth, int len[256]) {
    if (node < 256) { len[node] = depth; return; }
    depths(h, h->kids[node][0], depth + 1, len);
    depths(h, h->kids[node][1], depth + 1, len);
}

static void sym_freq(const tok_t *t, size_t nt, int esc, long freq[256]) {
    memset(freq, 0, 256 * sizeof(long));
    for (size_t i = 0; i < nt; i++)
        freq[t[i].run ? esc : t[i].v]++;
}

static long long cost(const tok_t *t, size_t nt, int esc, int rb) {
    long freq[256];
    sym_freq(t, nt, esc, freq);
    huff_t h;
    huffman(freq, &h);
    int len[256] = {0};
    depths(&h, h.root, 0, len);
    long long bits = 0;
    for (int s = 0; s < 256; s++) bits += (long long)freq[s] * len[s];
    return bits + (long long)rb * freq[esc];
}

/* Number inner nodes from FFh (root) down, pre-order, and note each
 * leaf's code. Returns the table number of `node`, or -1 if > 255. */
typedef struct {
    uint8_t left[256], right[256], lleaf[256], rleaf[256];
    uint64_t code[256];
    int codelen[256];
    int next;
} tables_t;

static int number(const huff_t *h, int node, uint64_t code, int len,
                  tables_t *tb) {
    int me = tb->next--;
    if (me < 1 || len >= 63) return -1;
    for (int side = 0; side < 2; side++) {
        int sub = h->kids[node][side];
        uint64_t c = (code << 1) | (uint64_t)side;
        int n, lf;
        if (sub >= 256) {
            n = number(h, sub, c, len + 1, tb);
            if (n < 0) return -1;
            lf = 0;
        } else {
            n = sub; lf = 1;
            tb->code[sub] = c;
            tb->codelen[sub] = len + 1;
        }
        if (side == 0) { tb->left[me] = (uint8_t)n;  tb->lleaf[me] = (uint8_t)lf; }
        else           { tb->right[me] = (uint8_t)n; tb->rleaf[me] = (uint8_t)lf; }
    }
    return me;
}

static void pack_flags(const uint8_t flags[256], uint8_t *out) {
    memset(out, 0, 32);
    for (int i = 0; i < 255; i++)
        if (flags[i + 1]) out[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
}

typedef struct { uint8_t *buf; size_t n; int acc, nacc; } bw_t;

static void put_bits(bw_t *w, uint64_t v, int len) {
    for (int i = len - 1; i >= 0; i--) {
        w->acc = (w->acc << 1) | (int)((v >> i) & 1);
        if (++w->nacc == 8) {
            w->buf[w->n++] = (uint8_t)w->acc;
            w->acc = w->nacc = 0;
        }
    }
}

uint8_t *pxs_encode(const uint8_t *page, int run_bits, int min_run,
                    size_t *outlen) {
    static const int MRS[] = {2, 3, 4, 6, 8};
    if (min_run && min_run < MIN_RUN) return NULL;
    tok_t *t = malloc(PXS_PAGE * sizeof *t);
    if (!t) return NULL;
    int esc = choose_escape(page);
    long long best = -1;
    int brb = 0, bmr = 0;
    for (int rb = run_bits ? run_bits : 4; rb <= (run_bits ? run_bits : 14); rb++) {
        for (int m = 0; m < 5; m++) {
            int mr = min_run ? min_run : MRS[m];
            size_t nt = tokens(page, esc, rb, mr, t);
            long long c = cost(t, nt, esc, rb);
            if (best < 0 || c < best) { best = c; brb = rb; bmr = mr; }
            if (min_run) break;
        }
    }
    size_t nt = tokens(page, esc, brb, bmr, t);
    long freq[256];
    sym_freq(t, nt, esc, freq);
    huff_t h;
    huffman(freq, &h);
    tables_t tb;
    memset(&tb, 0, sizeof tb);
    tb.next = 0xFF;
    if (number(&h, h.root, 0, 0, &tb) < 0) { free(t); return NULL; }

    size_t cap = PXS_HDR + (size_t)(best / 8) + 256;
    uint8_t *out = calloc(1, cap);
    if (!out) { free(t); return NULL; }
    out[0] = ALG; out[1] = HDR1; out[2] = (uint8_t)brb; out[3] = (uint8_t)esc;
    for (int i = 1; i < 256; i++) {
        out[0x004 + i - 1] = (uint8_t)i;             /* identity symbols */
        out[0x104 + i - 1] = tb.left[i];
        out[0x223 + i - 1] = tb.right[i];
    }
    out[0x103] = 0;
    pack_flags(tb.lleaf, out + 0x203);
    pack_flags(tb.rleaf, out + 0x322);

    bw_t w = { out + PXS_HDR, 0, 0, 0 };
    for (size_t i = 0; i < nt; i++) {
        if (!t[i].run) {
            put_bits(&w, tb.code[t[i].v], tb.codelen[t[i].v]);
        } else {
            put_bits(&w, tb.code[esc], tb.codelen[esc]);
            put_bits(&w, t[i].v, brb);
        }
    }
    if (w.nacc) put_bits(&w, 0, 8 - w.nacc);
    free(t);
    size_t n = PXS_HDR + w.n;
    size_t padded = (n + 127) / 128 * 128;
    if (padded > cap) {
        uint8_t *o2 = realloc(out, padded);
        if (!o2) { free(out); return NULL; }
        out = o2;
    }
    memset(out + n, 0x1A, padded - n);           /* whole CP/M records */
    *outlen = padded;
    return out;
}

/* ---------------------------------------------------------------- render */

void pxs_colour_map(const uint8_t *page, uint8_t cm[16][3]) {
    static const int base[3] = { PXS_CMAP_R, PXS_CMAP_G, PXS_CMAP_B };
    for (int slot = 0; slot < 16; slot++)
        for (int c = 0; c < 3; c++) {
            uint8_t v = page[base[c] + (slot >> 1)];
            cm[slot][c] = (slot & 1) ? (v >> 4) : (v & 0x0F);
        }
}

void pxs_set_colour_map(uint8_t *page, const uint8_t cm[16][3]) {
    static const int base[3] = { PXS_CMAP_R, PXS_CMAP_G, PXS_CMAP_B };
    for (int slot = 0; slot < 16; slot++)
        for (int c = 0; c < 3; c++) {
            uint8_t *p = &page[base[c] + (slot >> 1)];
            uint8_t v = cm[slot][c] & 0x0F;
            *p = (slot & 1) ? (uint8_t)((*p & 0x0F) | (v << 4))
                            : (uint8_t)((*p & 0xF0) | v);
        }
}

static const uint8_t BITMASK_X4[8] = {0x01, 0x02, 0x10, 0x20,
                                      0x04, 0x08, 0x40, 0x80};

uint8_t *pxs_render(const uint8_t *page, int *w, int *h) {
    uint8_t cm[16][3], pal[16][3];
    pxs_colour_map(page, cm);
    for (int s = 0; s < 16; s++)
        for (int c = 0; c < 3; c++) pal[s][c] = (uint8_t)(cm[s][c] * 17);
    int c82 = page[PXS_P82], c83 = page[PXS_P83];
#define AT(col, row) page[(col) * 0x100 + (row)]
    if (c82 & 0x04) {                                   /* bit option (F) */
        *w = 189 * 4; *h = 241 * 2;
        uint8_t *rgb = malloc((size_t)*w * *h * 3);
        if (!rgb) return NULL;
        int one = 15, zero = (c82 & 0x08) ? 1 : 0;
        uint8_t *o = rgb;
        for (int y = 0; y < *h; y++) {
            int row = y >> 1;
            for (int x = 0; x < *w; x++, o += 3) {
                int col = 3 + (x >> 2), seg = col >> 3;
                int subx = x & 3, suby = y & 1;
                uint8_t byte = AT(col, row);
                int slot;
                if ((AT(seg >> 3, row) >> (seg & 7)) & 1)
                    slot = (byte & BITMASK_X4[(suby << 2) | subx]) ? one : zero;
                else
                    slot = subx < 2 ? (byte & 0x0F) : (byte >> 4);
                memcpy(o, pal[slot], 3);
            }
        }
        return rgb;
    }
    *w = 189 * 2; *h = 241;
    uint8_t *rgb = malloc((size_t)*w * *h * 3);
    if (!rgb) return NULL;
    int af = c83 & 0x08;
    uint8_t *o = rgb;
    for (int y = 0; y < *h; y++) {
        const uint8_t *left = pal[0];
        for (int x = 0; x < *w; x++, o += 3) {
            uint8_t byte = AT(3 + (x >> 1), y);
            int nyb = (x & 1) ? (byte >> 4) : (byte & 0x0F);
            if (!(af && nyb == 0)) left = pal[nyb];
            memcpy(o, left, 3);
        }
    }
#undef AT
    return rgb;
}
