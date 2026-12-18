/*
 * disk-display - disk activity window for cpmemu (DISK_DISPLAY.md).
 *
 * Listens on 127.0.0.1:13795; cpmemu (DISKVIEW = on) connects and streams
 * its disk activity record: the controllers, their drives, and every
 * sector access. The window draws:
 *   - a platter for the drive in use: track 0 outermost, sectors as
 *     wedges, the last few accesses lit as a trail: the newest brightest,
 *     each older one dimmer, and the trail fades out within a second once
 *     the disk goes quiet (reads green, writes orange, formats blue); disks with more than 200 cylinders are
 *     drawn in bands; a marker shows the head's cylinder;
 *   - 7-segment clusters DRV TRK SID SEC DMA RES for the last access;
 *   - the drive list, with an activity light per drive;
 *   - the Timing switch, sent to cpmemu as SET_TIMING. The switch shows
 *     what cpmemu reports back (TIMING frame), not the click.
 *
 *   disk-display.exe [--port N] [--demo] [--test-script FILE]
 *
 * --demo makes up a FIF with three drives and a CP/M-like access pattern,
 * to try the window without cpmemu. --test-script drives it without the
 * real mouse or screen (see script_step).
 *
 * Wire protocol: DISK_DISPLAY.md section 7, cpmemu/src/diskview.c.
 * Public domain, like the rest of cpmemu's own code.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#endif
#include "plat.h"   /* ../common: POSIX stand-ins on Linux */

#include <SDL3/SDL.h>
#include "winpos.h"   /* ../common: reopen where last left */
#include <SDL3/SDL_main.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT 13795
#define VIEW_W       960        /* logical size; the window scales it */
#define VIEW_H       560
#define TRAIL        4          /* accesses lit on the platter */
#define TRAIL_MS     1000.0f    /* an access fades out this long after it */
#define LED_MS       600.0f
#define MAX_DRIVES   64
#define MAX_RINGS    200        /* above this, cylinders are banded */
#define MAX_SPT      256
#define PI_F         3.14159265f

enum { T_HELLO = 0x01, T_DRIVES = 0x02, T_ACTIVITY = 0x03, T_TIMING = 0x04,
       R_HELLO = 0x81, R_SET_TIMING = 0x82 };
enum { OP_READ = 1, OP_WRITE = 2, OP_FORMAT = 3 };
enum { K_8IN = 1, K_525 = 2, K_HARD = 3 };
enum { C_FIF = 0, C_DCDD, C_CFDC, C_WDI, C_N };

/* ------------------------------------------------------------ model */

typedef struct {
    int      ctrl, unit, kind, cyls, heads, spt, secsize, flags;
    char     label[16], name[128];
    int      head;                 /* cylinder, -1 unknown */
    int      rpm;                  /* the timing model's speed */
    int      rings;                /* drawn rings (cylinders or bands) */
    struct { int ring, sec, op; Uint64 when; } trail[TRAIL];   /* last accesses */
    unsigned trail_n;              /* accesses recorded; newest at (n-1) % TRAIL */
    Uint64   led_when;
    int      led_op;
} drive_t;

static struct {
    int      present[C_N];
    char     title[C_N][64];
    drive_t  d[MAX_DRIVES];
    int      n;
    int      sel_ctrl, sel_unit;   /* -1 none */
    int      last_valid, last_ctrl, last_unit, last_op, last_cyl, last_head,
             last_sec, last_dma, last_result;
    int      timing;               /* as cpmemu reports it */
    Uint64   accesses;             /* records seen */
    Uint64   dropped;              /* counted by cpmemu, not sent */
    int      pin;                  /* drive pinned to the platter, -1 none */
} M;

static void model_reset(void) {
    SDL_zero(M);
    M.sel_ctrl = M.sel_unit = -1;
    M.pin = -1;
}

static int find_drive(int ctrl, int unit) {
    for (int i = 0; i < M.n; i++)
        if (M.d[i].ctrl == ctrl && M.d[i].unit == unit) return i;
    return -1;
}

/* Install a new drive list, keeping the heat of drives that are still
 * there with the same geometry. */
static void set_drives(drive_t *nd, int n) {
    for (int i = 0; i < n; i++) {
        drive_t *d = &nd[i];
        d->rings = d->cyls < 1 ? 1 : d->cyls > MAX_RINGS ? MAX_RINGS : d->cyls;
        d->head = -1;
        int old = find_drive(d->ctrl, d->unit);
        SDL_zero(d->trail);
        d->trail_n = 0;
        if (old >= 0 && M.d[old].rings == d->rings && M.d[old].spt == d->spt) {
            memcpy(d->trail, M.d[old].trail, sizeof d->trail);
            d->trail_n = M.d[old].trail_n;
            d->head = M.d[old].head;
            d->led_when = M.d[old].led_when; d->led_op = M.d[old].led_op;
        }
    }
    int pinned_ctrl = -1, pinned_unit = -1;
    if (M.pin >= 0 && M.pin < M.n) { pinned_ctrl = M.d[M.pin].ctrl; pinned_unit = M.d[M.pin].unit; }
    memcpy(M.d, nd, sizeof(drive_t) * (size_t)n);
    M.n = n;
    M.pin = pinned_ctrl >= 0 ? find_drive(pinned_ctrl, pinned_unit) : -1;
}

static int ring_of(const drive_t *d, int cyl) {
    if (cyl < 0) return -1;
    if (d->cyls <= MAX_RINGS) return cyl < d->rings ? cyl : d->rings - 1;
    int r = (int)((long long)cyl * d->rings / d->cyls);
    return r < d->rings ? r : d->rings - 1;
}

/* The controller's first sector number. The FIF and the 16FDC (a WD1793)
 * count sectors from 1; the 88-DCDD and the WDI from 0. The platter's
 * first wedge, just right of 12 o'clock, is the first sector. */
static int first_sector(int ctrl) {
    return ctrl == C_FIF || ctrl == C_CFDC ? 1 : 0;
}

static void record_access(int ctrl, int unit, int op, int cyl, int sec, Uint64 now) {
    int i = find_drive(ctrl, unit);
    M.accesses++;
    if (i < 0) return;
    drive_t *d = &M.d[i];
    d->led_when = now;
    d->led_op = op;
    int r = ring_of(d, cyl);
    int spt = d->spt > 0 ? (d->spt < MAX_SPT ? d->spt : MAX_SPT) : 1;
    if (r < 0) return;
    int k = (int)(d->trail_n++ % TRAIL);
    d->trail[k].ring = r;
    int w = (sec - first_sector(ctrl)) % spt;
    d->trail[k].sec  = w < 0 ? w + spt : w;
    d->trail[k].op   = op;
    d->trail[k].when = now;
}

/* The drive the platter shows: pinned, else the last one used. */
static int shown_drive(void) {
    if (M.pin >= 0 && M.pin < M.n) return M.pin;
    if (M.last_valid) {
        int i = find_drive(M.last_ctrl, M.last_unit);
        if (i >= 0) return i;
    }
    if (M.sel_ctrl >= 0) {
        int i = find_drive(M.sel_ctrl, M.sel_unit);
        if (i >= 0) return i;
    }
    for (int i = 0; i < M.n; i++) if (M.d[i].flags & 1) return i;
    return M.n ? 0 : -1;
}

/* "8\" SSSD", "4 MB hard disk" ... */
static void format_name(const drive_t *d, char *out, size_t n) {
    if (!(d->flags & 1)) { SDL_snprintf(out, n, "-"); return; }
    if (d->kind == K_HARD) {
        int data = d->secsize == 137 ? 128 : d->secsize;   /* 88-DCDD: 128 of 137 */
        double mb = (double)d->cyls * d->heads * d->spt * data / 1048576.0;
        SDL_snprintf(out, n, "%d MB HDD", (int)(mb + 0.5));
        return;
    }
    SDL_snprintf(out, n, "%s %s%s", d->kind == K_8IN ? "8\"" : "5.25\"",
                 d->heads > 1 ? "DS" : "SS", d->secsize >= 256 ? "DD" : "SD");
}

/* ------------------------------------------------------------ wire in */

typedef struct { const uint8_t *p; int n, o, bad; } rd_t;
static int  u8(rd_t *r)  { if (r->o + 1 > r->n) { r->bad = 1; return 0; } return r->p[r->o++]; }
static int  u16(rd_t *r) { int a = u8(r); return a | (u8(r) << 8); }
static void str(rd_t *r, char *out, size_t cap) {
    int n = u8(r);
    if (r->o + n > r->n) { r->bad = 1; out[0] = 0; return; }
    size_t k = (size_t)n < cap - 1 ? (size_t)n : cap - 1;
    memcpy(out, r->p + r->o, k);
    out[k] = 0;
    r->o += n;
}

static char g_title_ctrls[256];

static void on_frame(uint8_t type, const uint8_t *p, int len, Uint64 now) {
    rd_t r = { p, len, 0, 0 };
    if (type == T_HELLO) {
        int ver = u8(&r);
        if (ver != 1)
            fprintf(stderr, "disk-display: cpmemu speaks protocol %d, we speak 1\n", ver);
        for (int c = 0; c < C_N; c++) M.present[c] = 0;
        g_title_ctrls[0] = 0;
        int n = u8(&r);
        for (int i = 0; i < n && !r.bad; i++) {
            int c = u8(&r);
            char t[64];
            str(&r, t, sizeof t);
            if (c >= 0 && c < C_N) { M.present[c] = 1; SDL_strlcpy(M.title[c], t, sizeof M.title[c]); }
            if (g_title_ctrls[0]) SDL_strlcat(g_title_ctrls, " + ", sizeof g_title_ctrls);
            SDL_strlcat(g_title_ctrls, t, sizeof g_title_ctrls);
        }
        printf("disk-display: cpmemu connected (%s)\n", g_title_ctrls);
        fflush(stdout);
    } else if (type == T_DRIVES) {
        static drive_t nd[MAX_DRIVES];
        int n = u8(&r), k = 0;
        for (int i = 0; i < n && !r.bad; i++) {
            drive_t d;
            SDL_zero(d);
            d.ctrl = u8(&r); d.unit = u8(&r);
            str(&r, d.label, sizeof d.label);
            d.kind = u8(&r); d.cyls = u16(&r); d.heads = u8(&r);
            d.spt = u16(&r); d.secsize = u16(&r); d.flags = u8(&r);
            str(&r, d.name, sizeof d.name);
            d.rpm = u16(&r);
            if (k < MAX_DRIVES) nd[k++] = d;
        }
        if (!r.bad) set_drives(nd, k);
    } else if (type == T_ACTIVITY) {
        M.sel_ctrl = u8(&r); M.sel_unit = u8(&r);
        if (M.sel_ctrl == 0xFF) M.sel_ctrl = M.sel_unit = -1;
        int lc = u8(&r), lu = u8(&r), lo = u8(&r), lcyl = u16(&r), lh = u8(&r);
        int ls = u16(&r), ld = u16(&r), lr = u8(&r);
        if (lc != 0xFF) {
            M.last_valid = 1; M.last_ctrl = lc; M.last_unit = lu; M.last_op = lo;
            M.last_cyl = lcyl; M.last_head = lh; M.last_sec = ls;
            M.last_dma = ld; M.last_result = lr;
        }
        int nd = u8(&r);
        for (int i = 0; i < nd && !r.bad; i++) {
            int h = u16(&r);
            (void)u16(&r);       /* angle: sent with timing on, not drawn (Neil, 2026-12-05) */
            if (i < M.n) M.d[i].head = h == 0xFFFF ? -1 : h;
        }
        int nrec = u8(&r);
        for (int i = 0; i < nrec && !r.bad; i++) {
            int c = u8(&r), u = u8(&r), op = u8(&r), cyl = u16(&r);
            (void)u8(&r);                                   /* head (side) */
            int sec = u16(&r);
            (void)u8(&r);                                   /* result */
            if (!r.bad) record_access(c, u, op, cyl, sec, now);
        }
        M.dropped += (Uint64)u16(&r);
    } else if (type == T_TIMING) {
        M.timing = u8(&r) ? 1 : 0;
    }
    if (r.bad) fprintf(stderr, "disk-display: short frame type %02X (%d bytes)\n", type, len);
}

/* ------------------------------------------------------------ cpmemu link
 * We listen on 127.0.0.1:port; cpmemu connects (and reconnects). */

static SOCKET  g_listen = INVALID_SOCKET;
static SOCKET  g_peer   = INVALID_SOCKET;
static uint8_t g_rx[65536];
static int     g_rx_len;
static int     g_port = DEFAULT_PORT;
static int     g_demo;

static void net_send(uint8_t type, const uint8_t *payload, int len) {
    if (g_peer == INVALID_SOCKET) return;
    uint8_t f[16];
    f[0] = type;
    f[1] = (uint8_t)(len & 0xFF);
    f[2] = (uint8_t)(len >> 8);
    memcpy(f + 3, payload, (size_t)len);
    send(g_peer, (const char *)f, 3 + len, 0);          /* tiny: goes in one piece */
}

static int net_listen(int port) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen == INVALID_SOCKET) return 0;
#ifdef SO_EXCLUSIVEADDRUSE   /* Windows; Linux's bind() is exclusive without SO_REUSEADDR */
    BOOL excl = TRUE;
    setsockopt(g_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
#endif
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(g_listen, (struct sockaddr *)&a, sizeof a) != 0 || listen(g_listen, 1) != 0) {
        fprintf(stderr, "disk-display: can't listen on 127.0.0.1:%d "
                        "(another disk-display running?)\n", port);
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        return 0;
    }
    u_long nb = 1;
    ioctlsocket(g_listen, FIONBIO, &nb);
    return 1;
}

static void peer_lost(void) {
    if (g_peer != INVALID_SOCKET) closesocket(g_peer);
    g_peer = INVALID_SOCKET;
    g_rx_len = 0;
    printf("disk-display: cpmemu disconnected\n");
    fflush(stdout);
}

static void net_poll(Uint64 now) {
    if (g_listen == INVALID_SOCKET) return;
    if (g_peer == INVALID_SOCKET) {
        SOCKET s = accept(g_listen, NULL, NULL);
        if (s == INVALID_SOCKET) return;
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        g_peer = s;
        g_rx_len = 0;
        uint8_t v = 1;
        net_send(R_HELLO, &v, 1);
    }
    for (;;) {
        if (g_rx_len == (int)sizeof g_rx) { peer_lost(); return; }   /* garbage */
        int rc = recv(g_peer, (char *)g_rx + g_rx_len, (int)sizeof g_rx - g_rx_len, 0);
        if (rc == 0) { peer_lost(); return; }
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) { peer_lost(); return; }
            break;
        }
        g_rx_len += rc;
    }
    int off = 0;
    while (g_rx_len - off >= 3) {
        int len = g_rx[off + 1] | (g_rx[off + 2] << 8);
        if (g_rx_len - off < 3 + len) break;
        on_frame(g_rx[off], g_rx + off + 3, len, now);
        off += 3 + len;
    }
    if (off) { memmove(g_rx, g_rx + off, (size_t)(g_rx_len - off)); g_rx_len -= off; }
}

static int connected(void) { return g_demo || g_peer != INVALID_SOCKET; }

/* ------------------------------------------------------------ demo
 * A pretend IMSAI FIF: boot-track reads on A: with skew 6, a directory
 * read, then file reads and writes wandering over A: and the hard disk. */

static Uint64 g_demo_next;
static int    g_demo_step;

static void demo_init(void) {
    model_reset();
    M.present[C_FIF] = 1;
    SDL_strlcpy(M.title[C_FIF], "IMSAI FIF (demo)", sizeof M.title[C_FIF]);
    SDL_strlcpy(g_title_ctrls, M.title[C_FIF], sizeof g_title_ctrls);
    static drive_t nd[4];
    SDL_zeroa(nd);
    const struct { int unit; const char *l, *n; int kind, cyls, spt, ro, rpm; } t[] = {
        { 1, "A:", "cpm22.unpacked",      K_8IN,  77,  26, 0, 360 },
        { 2, "B:", "games.unpacked",      K_8IN,  77,  26, 0, 360 },
        { 4, "C:", "",                    K_8IN,  77,  26, 0, 360 },
        { 15, "I:", "hd-mbasic.unpacked", K_HARD, 255, 128, 1, 3000 },
    };
    for (int i = 0; i < 4; i++) {
        nd[i].ctrl = C_FIF; nd[i].unit = t[i].unit; nd[i].kind = t[i].kind;
        nd[i].cyls = t[i].cyls; nd[i].heads = 1; nd[i].spt = t[i].spt;
        nd[i].secsize = 128;
        nd[i].rpm = t[i].rpm;
        nd[i].flags = (t[i].n[0] ? 1 : 0) | (t[i].ro ? 2 : 0) | 4;
        SDL_strlcpy(nd[i].label, t[i].l, sizeof nd[i].label);
        SDL_strlcpy(nd[i].name, t[i].n, sizeof nd[i].name);
    }
    set_drives(nd, 4);
    g_demo_next = 0;
    g_demo_step = 0;
}

static void demo_access(int unit, int op, int cyl, int sec, Uint64 now) {
    int i = find_drive(C_FIF, unit);
    if (i >= 0) M.d[i].head = cyl;
    record_access(C_FIF, unit, op, cyl, sec, now);
    M.sel_ctrl = C_FIF; M.sel_unit = unit;
    M.last_valid = 1; M.last_ctrl = C_FIF; M.last_unit = unit; M.last_op = op;
    M.last_cyl = cyl; M.last_head = 0; M.last_sec = sec;
    M.last_dma = 0x0080 + (g_demo_step % 8) * 0x80; M.last_result = 1;
}

static void demo_tick(Uint64 now) {
    if (now < g_demo_next) return;
    g_demo_next = now + 25;                                  /* 40 sectors a second */
    int s = g_demo_step++ % 600;
    if (s < 52) {                                            /* tracks 0-1: boot */
        demo_access(1, OP_READ, s / 26, (s % 26 * 6) % 26 + 1, now);
    } else if (s < 100) {                                    /* directory, track 2 */
        demo_access(1, OP_READ, 2, ((s - 52) % 16 * 6) % 26 + 1, now);
    } else if (s < 300) {                                    /* read a file on B: */
        int k = s - 100;
        demo_access(2, OP_READ, 10 + k / 26, (k % 26 * 6) % 26 + 1, now);
    } else if (s < 420) {                                    /* write it to A: */
        int k = s - 300;
        demo_access(1, OP_WRITE, 40 + k / 26, (k % 26 * 6) % 26 + 1, now);
    } else {                                                 /* hard disk sweep */
        int k = s - 420;
        demo_access(15, OP_READ, (k * 7) % 255, (k * 5) % 128 + 1, now);
    }
}

/* ------------------------------------------------------------ drawing */

static SDL_Window   *g_win;
static SDL_Renderer *g_ren;

typedef struct { Uint8 r, g, b; } rgb_t;
static const rgb_t COL_BG    = { 0x1b, 0x1d, 0x21 };
static const rgb_t COL_PANEL = { 0x25, 0x28, 0x2e };
static const rgb_t COL_TEXT  = { 0xd8, 0xdc, 0xe2 };
static const rgb_t COL_MUTED = { 0x84, 0x8b, 0x96 };
static const rgb_t COL_READ  = { 0x4c, 0xd9, 0x7b };
static const rgb_t COL_WRITE = { 0xf2, 0x86, 0x3a };
static const rgb_t COL_FMT   = { 0x5a, 0xa0, 0xfa };
static const rgb_t COL_HEAD  = { 0xff, 0xd8, 0x4a };
static const rgb_t COL_SEG   = { 0xff, 0x45, 0x2e };     /* red LED digits */

static rgb_t op_colour(int op) {
    return op == OP_WRITE ? COL_WRITE : op == OP_FORMAT ? COL_FMT : COL_READ;
}

static void colour(rgb_t c, float a) {
    SDL_SetRenderDrawColor(g_ren, c.r, c.g, c.b, (Uint8)(a * 255.0f + 0.5f));
}

static void fill(float x, float y, float w, float h) {
    SDL_FRect r = { x, y, w, h };
    SDL_RenderFillRect(g_ren, &r);
}

/* Text in the 8x8 debug font, `scale` times bigger. */
static void text(float x, float y, float scale, rgb_t c, const char *s) {
    colour(c, 1.0f);
    SDL_SetRenderScale(g_ren, scale, scale);
    SDL_RenderDebugText(g_ren, x / scale, y / scale, s);
    SDL_SetRenderScale(g_ren, 1.0f, 1.0f);
}

static float text_w(const char *s, float scale) { return (float)strlen(s) * 8.0f * scale; }

/* An annular sector (r0..r1, a0..a1 radians) as triangles. */
static void arc(float cx, float cy, float r0, float r1, float a0, float a1, rgb_t c, float alpha) {
    enum { MAXSEG = 48 };
    int seg = (int)((a1 - a0) / (2 * PI_F) * 96.0f) + 1;
    if (seg > MAXSEG) seg = MAXSEG;
    SDL_Vertex v[(MAXSEG + 1) * 2];
    int idx[MAXSEG * 6];
    SDL_FColor fc = { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, alpha };
    for (int i = 0; i <= seg; i++) {
        float a = a0 + (a1 - a0) * (float)i / (float)seg;
        float ca = cosf(a), sa = sinf(a);
        v[i * 2].position.x = cx + r0 * ca;     v[i * 2].position.y = cy + r0 * sa;
        v[i * 2 + 1].position.x = cx + r1 * ca; v[i * 2 + 1].position.y = cy + r1 * sa;
        v[i * 2].color = v[i * 2 + 1].color = fc;
        v[i * 2].tex_coord.x = v[i * 2].tex_coord.y = 0;
        v[i * 2 + 1].tex_coord = v[i * 2].tex_coord;
    }
    for (int i = 0; i < seg; i++) {
        int *q = &idx[i * 6];
        q[0] = i * 2; q[1] = i * 2 + 1; q[2] = i * 2 + 2;
        q[3] = i * 2 + 1; q[4] = i * 2 + 3; q[5] = i * 2 + 2;
    }
    SDL_RenderGeometry(g_ren, NULL, v, (seg + 1) * 2, idx, seg * 6);
}

static void circle(float cx, float cy, float r, rgb_t c, float alpha) {
    enum { N = 128 };
    SDL_FPoint p[N + 1];
    for (int i = 0; i <= N; i++) {
        float a = 2 * PI_F * (float)i / N;
        p[i].x = cx + r * cosf(a); p[i].y = cy + r * sinf(a);
    }
    colour(c, alpha);
    SDL_RenderLines(g_ren, p, N + 1);
}

/* Geometry of the platter on screen. */
#define PL_CX 222.0f
#define PL_CY 284.0f
#define PL_R  196.0f
#define PL_HUB (PL_R * 0.24f)

static void ring_radii(const drive_t *d, int ring, float *r0, float *r1) {
    float step = (PL_R - PL_HUB) / (float)d->rings;
    *r1 = PL_R - step * (float)ring;                   /* track 0 outermost */
    *r0 = *r1 - step;
}

static void draw_platter(int di, Uint64 now) {
    const drive_t *d = &M.d[di];
    int hard = d->kind == K_HARD;
    /* the disk */
    arc(PL_CX, PL_CY, PL_HUB, PL_R + 6, 0, 2 * PI_F,
        hard ? (rgb_t){ 0x4a, 0x50, 0x58 } : (rgb_t){ 0x33, 0x2a, 0x24 }, 1.0f);
    arc(PL_CX, PL_CY, PL_HUB * 0.55f, PL_HUB, 0, 2 * PI_F,
        hard ? (rgb_t){ 0x8a, 0x90, 0x98 } : (rgb_t){ 0x50, 0x48, 0x42 }, 1.0f);
    if (!(d->flags & 1)) {
        const char *e = "no disk";
        text(PL_CX - text_w(e, 2) / 2, PL_CY - 8, 2, COL_MUTED, e);
        return;
    }
    /* track rings, every one when they are wide enough, else every tenth */
    int every = d->rings <= 80 ? 1 : 10;
    for (int r = 0; r <= d->rings; r += every) {
        float r0, r1;
        ring_radii(d, r < d->rings ? r : d->rings - 1, &r0, &r1);
        circle(PL_CX, PL_CY, r < d->rings ? r1 : r0, COL_BG, 0.35f);
    }
    /* sector boundaries, faint */
    int spt = d->spt > 0 ? (d->spt < MAX_SPT ? d->spt : MAX_SPT) : 1;
    if (spt <= 64) {
        colour(COL_BG, 0.35f);
        for (int s = 0; s < spt; s++) {
            float a = -PI_F / 2 + 2 * PI_F * (float)s / (float)spt;
            SDL_RenderLine(g_ren, PL_CX + PL_HUB * cosf(a), PL_CY + PL_HUB * sinf(a),
                           PL_CX + PL_R * cosf(a), PL_CY + PL_R * sinf(a));
        }
    }
    /* the trail: the last TRAIL accesses, oldest drawn first so the newest
     * is on top; each step back is dimmer, and each fades out TRAIL_MS
     * after it happened */
    float wedge = 2 * PI_F / (float)spt;
    unsigned have = d->trail_n < TRAIL ? d->trail_n : TRAIL;
    for (int back = (int)have - 1; back >= 0; back--) {
        int k = (int)((d->trail_n - 1 - (unsigned)back) % TRAIL);
        Uint64 t = d->trail[k].when;
        if (now - t >= (Uint64)TRAIL_MS) continue;
        float a = (float)(TRAIL - back) / TRAIL;           /* by position */
        float f = 1.0f - (float)(now - t) / TRAIL_MS;      /* by time */
        if (f < a) a = f;
        int r = d->trail[k].ring, s = d->trail[k].sec;
        if (r >= d->rings || s >= spt) continue;
        float r0, r1;
        ring_radii(d, r, &r0, &r1);
        if (r1 - r0 < 3.0f) {                          /* thin tracks: keep it visible */
            float m = (r0 + r1) / 2;
            r0 = m - 1.5f; r1 = m + 1.5f;
        }
        float a0 = -PI_F / 2 + wedge * (float)s;
        arc(PL_CX, PL_CY, r0, r1, a0, a0 + wedge, op_colour(d->trail[k].op), a);
    }
    /* start of the track: a slightly brighter line at 12 o'clock, between
     * the last sector (left of it) and the first (right of it), as
     * fdcServer draws it */
    colour(COL_MUTED, 0.40f);
    SDL_RenderLine(g_ren, PL_CX, PL_CY - PL_HUB, PL_CX, PL_CY - PL_R);
    /* the head: its cylinder outlined, and an arm from the right */
    int hr = ring_of(d, d->head);
    if (hr >= 0) {
        float r0, r1;
        ring_radii(d, hr, &r0, &r1);
        float rm = (r0 + r1) / 2;
        circle(PL_CX, PL_CY, rm, COL_HEAD, 0.30f);
        colour(COL_HEAD, 1.0f);
        fill(PL_CX + rm - 4, PL_CY - 4, 8, 8);
        SDL_RenderLine(g_ren, PL_CX + rm + 4, PL_CY, PL_CX + PL_R + 30, PL_CY);
        SDL_RenderLine(g_ren, PL_CX + rm + 4, PL_CY - 1, PL_CX + PL_R + 30, PL_CY - 1);
    }
    /* No index hole or turning marks with timing on: at 360 rpm they
     * blinked and jumped rather than read as spinning (Neil, 2026-12-05).
     * Timing shows as the slower pace of the trail and the head. */
}

/* ---- 7-segment digits -------------------------------------------------- */

/* Segment bits a..g = 0..6. */
static int seg_bits(char ch) {
    static const int dig[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
    if (ch >= '0' && ch <= '9') return dig[ch - '0'];
    switch (ch) {
    case 'A': case 'a': return 0x77;
    case 'B': case 'b': return 0x7C;
    case 'C':           return 0x39;
    case 'c':           return 0x58;
    case 'D': case 'd': return 0x5E;
    case 'E': case 'e': return 0x79;
    case 'F': case 'f': return 0x71;
    case 'G': case 'g': return 0x3D;
    case 'H':           return 0x76;
    case 'h':           return 0x74;
    case 'I': case 'i': return 0x06;
    case 'J': case 'j': return 0x1E;
    case 'L': case 'l': return 0x38;
    case 'P': case 'p': return 0x73;
    case '-':           return 0x40;
    default:            return 0;
    }
}

#define DG_W 16.0f
#define DG_H 32.0f
#define DG_T 3.5f
#define DG_GAP 4.0f

static void digit(float x, float y, char ch, int lit) {
    int b = lit ? seg_bits(ch) : 0;
    const float w = DG_W, h = DG_H, t = DG_T, hh = h / 2;
    const SDL_FRect segs[7] = {
        { x + t, y, w - 2 * t, t },                         /* a */
        { x + w - t, y + t, t, hh - t - t / 2 },            /* b */
        { x + w - t, y + hh + t / 2, t, hh - t - t / 2 },   /* c */
        { x + t, y + h - t, w - 2 * t, t },                 /* d */
        { x, y + hh + t / 2, t, hh - t - t / 2 },           /* e */
        { x, y + t, t, hh - t - t / 2 },                    /* f */
        { x + t, y + hh - t / 2, w - 2 * t, t },            /* g */
    };
    for (int i = 0; i < 7; i++) {
        colour(COL_SEG, (b >> i) & 1 ? 1.0f : 0.10f);
        SDL_RenderFillRect(g_ren, &segs[i]);
    }
}

/* A labelled cluster of `n` digits showing `s` (right-aligned; blank = dark). */
static float cluster(float x, float y, const char *label, const char *s, int n, int lit) {
    float w = n * (DG_W + DG_GAP) - DG_GAP + 12;
    if (w < text_w(label, 1.5f) + 8) w = text_w(label, 1.5f) + 8;
    colour((rgb_t){ 0x10, 0x10, 0x12 }, 1.0f);
    fill(x, y + 20, w, DG_H + 12);
    text(x + (w - text_w(label, 1.5f)) / 2, y, 1.5f, COL_MUTED, label);
    int len = (int)strlen(s);
    for (int i = 0; i < n; i++) {
        int k = i - (n - len);
        digit(x + 6 + i * (DG_W + DG_GAP), y + 26, k >= 0 ? s[k] : ' ', lit && k >= 0);
    }
    return x + w + 9;
}

/* ---- the Timing switch (literal label: "Timing", the switch, its state) */

static SDL_FRect g_timing_hit;

static void draw_timing(void) {
    const char *state = M.timing ? "on" : "off";
    float x = VIEW_W - 16 - text_w("off", 2) - 10 - 46 - 10 - text_w("Timing", 2);
    float y = 14;
    text(x, y, 2, COL_TEXT, "Timing");
    float sx = x + text_w("Timing", 2) + 10;
    colour(M.timing ? COL_READ : (rgb_t){ 0x4a, 0x4f, 0x58 }, connected() ? 1.0f : 0.4f);
    fill(sx, y - 3, 46, 22);
    colour(COL_TEXT, 1.0f);
    fill(M.timing ? sx + 26 : sx + 2, y - 1, 18, 18);
    text(sx + 46 + 10, y, 2, COL_TEXT, state);
    g_timing_hit = (SDL_FRect){ x, y - 6, VIEW_W - 16 - x, 28 };
}

/* ---- the drive list ----------------------------------------------------- */

#define LIST_X 456.0f
#define ROW_H  22.0f
#define MID_Y  (VIEW_H / 2.0f)     /* the window's middle line */
#define TOP_Y  44.0f               /* below the title bar */
#define FOOT_Y (VIEW_H - 32.0f)    /* above the legend */
#define SEG_H  64.0f               /* a 7-segment cluster, label to box bottom */
#define SEG_Y  ((TOP_Y + MID_Y - SEG_H) / 2)   /* centred in the upper half */

/* The list (heading + rows) is centred vertically in the lower half; a
 * list too long for that starts higher, up to just under the 7-segment
 * block, so every drive that can fit is shown and clickable. */
static float g_list_y;             /* first row's y, set by draw_drives */
static int   g_list_rows;          /* rows drawn */

static void place_list(void) {
    float lo = SEG_Y + SEG_H + 40;             /* first row no higher */
    int fit = (int)((FOOT_Y - lo) / ROW_H);    /* lines, "..." included */
    int lines = M.n < fit ? M.n : fit;
    g_list_rows = lines < M.n ? lines - 1 : lines;     /* last line: "...and N more" */
    float h = 24 + lines * ROW_H;              /* heading + lines */
    g_list_y = (MID_Y + FOOT_Y - h) / 2 + 24;  /* centred in the lower half */
    if (g_list_y + lines * ROW_H > FOOT_Y) g_list_y = FOOT_Y - lines * ROW_H;
    if (g_list_y < lo) g_list_y = lo;
}

static void draw_drives(Uint64 now, int shown) {
    place_list();
    const float LIST_Y = g_list_y;
    text(LIST_X, LIST_Y - 24, 1.5f, COL_MUTED, "Drive Image");
    text(LIST_X + 330, LIST_Y - 24, 1.5f, COL_MUTED, "Format");
    for (int i = 0; i < g_list_rows; i++) {
        const drive_t *d = &M.d[i];
        float y = LIST_Y + i * ROW_H;
        if (i == shown) {
            colour(COL_PANEL, 1.0f);
            fill(LIST_X - 6, y - 4, VIEW_W - LIST_X - 10, ROW_H);
        }
        /* activity light */
        float age = d->led_when ? (float)(now - d->led_when) : 1e9f;
        colour((rgb_t){ 0x3a, 0x3d, 0x44 }, 1.0f);
        fill(LIST_X, y + 1, 10, 10);
        if (age < LED_MS) {
            colour(op_colour(d->led_op), 1.0f - age / LED_MS);
            fill(LIST_X, y + 1, 10, 10);
        }
        char name[30], fmt[32];
        SDL_snprintf(name, sizeof name, "%.20s", (d->flags & 1) ? d->name : "(empty)");
        format_name(d, fmt, sizeof fmt);
        rgb_t c = (d->flags & 1) ? COL_TEXT : COL_MUTED;
        text(LIST_X + 18, y, 1.5f, c, d->label);
        text(LIST_X + 72, y, 1.5f, c, name);
        text(LIST_X + 330, y, 1.5f, c, fmt);
        if (d->flags & 2) text(VIEW_W - 16 - text_w("R/O", 1.5f), y, 1.5f, COL_WRITE, "R/O");
    }
    if (g_list_rows < M.n) {
        char more[32];
        SDL_snprintf(more, sizeof more, "...and %d more", M.n - g_list_rows);
        text(LIST_X, LIST_Y + g_list_rows * ROW_H, 1.5f, COL_MUTED, more);
    }
}

static int drive_at(float x, float y) {
    place_list();
    if (x < LIST_X - 6 || x > VIEW_W - 10 || y < g_list_y - 4) return -1;
    int i = (int)((y - g_list_y + 4) / ROW_H);
    return i >= 0 && i < g_list_rows ? i : -1;
}

static void draw(Uint64 now) {
    colour(COL_BG, 1.0f);
    SDL_RenderClear(g_ren);
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);

    /* title bar */
    char title[300];
    SDL_snprintf(title, sizeof title, "DISK ACTIVITY - %s",
                 g_title_ctrls[0] ? g_title_ctrls : "no controller yet");
    draw_timing();
    /* Fit the title left of the Timing switch: smaller, then cut short. */
    float room = g_timing_hit.x - 16 - 24, sc = 2.0f;
    if (text_w(title, sc) > room) sc = 1.5f;
    size_t fit = (size_t)(room / (8.0f * sc));
    if (strlen(title) > fit && fit > 3) { title[fit - 3] = 0; SDL_strlcat(title, "...", sizeof title); }
    text(16, sc == 2.0f ? 14.0f : 17.0f, sc, COL_TEXT, title);

    int di = shown_drive();
    if (di >= 0) {
        const drive_t *d = &M.d[di];
        draw_platter(di, now);
        /* one fixed width, so the centred caption never moves: name padded
         * to 3, TRK/CYL, number padded to 3; "(pinned)" on its own line */
        char cap[96];
        if (d->head >= 0)
            SDL_snprintf(cap, sizeof cap, "%-3.3s %s %3d", d->label,
                         d->kind == K_HARD ? "CYL" : "TRK", d->head);
        else
            SDL_snprintf(cap, sizeof cap, "%-3.3s %s ---", d->label,
                         d->kind == K_HARD ? "CYL" : "TRK");
        text(PL_CX - text_w(cap, 2) / 2, PL_CY + PL_R + 22, 2, COL_TEXT, cap);
        if (M.pin == di) {
            const char *pn = "(pinned)";
            text(PL_CX - text_w(pn, 1.5f) / 2, PL_CY + PL_R + 44, 1.5f, COL_MUTED, pn);
        }
    } else {
        const char *e = "no drives";
        text(PL_CX - text_w(e, 2) / 2, PL_CY - 8, 2, COL_MUTED, e);
    }

    /* 7-segment registers of the last access */
    char drv[8] = "", trk[8] = "", sid[4] = "", sec[8] = "", dma[8] = "", res[4] = "";
    int lit = M.last_valid;
    int has_side = !lit || M.last_ctrl != C_DCDD;
    if (lit) {
        int i = find_drive(M.last_ctrl, M.last_unit);
        const char *l = i >= 0 ? M.d[i].label : "?";
        if (l[0] == 'h' && l[1] == 'd') SDL_snprintf(drv, sizeof drv, "h%s", l + 2);  /* hd0 -> h0 */
        else SDL_snprintf(drv, sizeof drv, "%c", l[0]);
        SDL_snprintf(trk, sizeof trk, "%d", M.last_cyl);
        SDL_snprintf(sid, sizeof sid, "%d", M.last_head);
        SDL_snprintf(sec, sizeof sec, "%d", M.last_sec);
        if (M.last_dma == 0xFFFF) SDL_strlcpy(dma, "----", sizeof dma);
        else SDL_snprintf(dma, sizeof dma, "%04X", M.last_dma);
        SDL_snprintf(res, sizeof res, "%02X", M.last_result);
    }
    float x = LIST_X - 6, y = SEG_Y;
    x = cluster(x, y, "DRV", drv, 2, lit);
    x = cluster(x, y, "TRK", trk, 4, lit);
    if (has_side) x = cluster(x, y, "SID", sid, 1, lit);
    x = cluster(x, y, "SEC", sec, 3, lit);
    x = cluster(x, y, "DMA", dma, 4, lit);
    cluster(x, y, "RES", res, 2, lit);

    draw_drives(now, di);

    /* footer: legend and counters */
    float fy = VIEW_H - 24;
    colour(COL_READ, 1.0f);  fill(LIST_X, fy + 2, 10, 10);
    text(LIST_X + 16, fy, 1.5f, COL_MUTED, "read");
    colour(COL_WRITE, 1.0f); fill(LIST_X + 90, fy + 2, 10, 10);
    text(LIST_X + 106, fy, 1.5f, COL_MUTED, "write");
    colour(COL_FMT, 1.0f);   fill(LIST_X + 196, fy + 2, 10, 10);
    text(LIST_X + 212, fy, 1.5f, COL_MUTED, "format");
    char cnt[64];
    SDL_snprintf(cnt, sizeof cnt, "%llu sectors", (unsigned long long)(M.accesses + M.dropped));
    text(VIEW_W - 16 - text_w(cnt, 1.5f), fy, 1.5f, COL_MUTED, cnt);

    if (!connected()) {
        colour(COL_BG, 0.70f);
        fill(0, 44, VIEW_W, VIEW_H - 44);
        char w[96];
        SDL_snprintf(w, sizeof w, "waiting for cpmemu on port %d", g_port);
        colour(COL_PANEL, 1.0f);
        fill(VIEW_W / 2 - text_w(w, 2) / 2 - 20, VIEW_H / 2 - 24, text_w(w, 2) + 40, 48);
        text(VIEW_W / 2 - text_w(w, 2) / 2, VIEW_H / 2 - 8, 2, COL_TEXT, w);
    }
}

/* ------------------------------------------------------------ input */

static void click(float x, float y) {
    SDL_FPoint p = { x, y };
    if (SDL_PointInRectFloat(&p, &g_timing_hit)) {
        if (g_demo) { M.timing = !M.timing; return; }
        uint8_t v = (uint8_t)!M.timing;            /* cpmemu answers with TIMING */
        net_send(R_SET_TIMING, &v, 1);
        printf("disk-display: asked cpmemu for timing %s\n", v ? "on" : "off");
        fflush(stdout);
        return;
    }
    int i = drive_at(x, y);
    if (i >= 0) M.pin = (M.pin == i) ? -1 : i;     /* click again to unpin */
}

/* ------------------------------------------------------------ test script
 * --test-script FILE drives the window without the real mouse or screen
 * (clicks go straight to click(), shots read back the frame just drawn).
 * One command per line, coordinates in the 960x560 view:
 *   click X Y        as a left click there
 *   wait MS          let frames run
 *   sectors N MS     wait until N sector accesses have been seen (at most MS)
 *   shot FILE.png    save the next frame
 *   quit             exit (also at end of file) */

static FILE  *g_script;
static Uint64 g_script_wake;
static char   g_shot_path[512];
static int    g_quit;
static Uint64 g_want_sectors;

static void script_step(Uint64 now) {
    if (!g_script || g_shot_path[0]) return;
    if (g_want_sectors) {
        if (M.accesses + M.dropped < g_want_sectors && now < g_script_wake) return;
        if (M.accesses + M.dropped < g_want_sectors)
            fprintf(stderr, "test-script: only %llu of %llu sectors seen\n",
                    (unsigned long long)(M.accesses + M.dropped),
                    (unsigned long long)g_want_sectors);
        g_want_sectors = 0;
    } else if (now < g_script_wake) return;
    char line[600];
    while (fgets(line, sizeof line, g_script)) {
        int x, y, ms, n;
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        if (sscanf(line, "click %d %d", &x, &y) == 2) { click((float)x, (float)y); continue; }
        if (sscanf(line, "wait %d", &ms) == 1) { g_script_wake = now + (Uint64)ms; return; }
        if (sscanf(line, "sectors %d %d", &n, &ms) == 2) {
            g_want_sectors = (Uint64)n;
            g_script_wake = now + (Uint64)ms;
            return;
        }
        if (strncmp(line, "shot ", 5) == 0) {          /* the rest of the line: paths may hold spaces */
            SDL_strlcpy(g_shot_path, line + 5, sizeof g_shot_path);
            size_t n = strlen(g_shot_path);
            while (n && (g_shot_path[n - 1] == '\n' || g_shot_path[n - 1] == '\r' ||
                         g_shot_path[n - 1] == ' ')) g_shot_path[--n] = 0;
            return;
        }
        if (strncmp(line, "quit", 4) == 0) break;
        fprintf(stderr, "test-script: ignored line: %s", line);
    }
    g_quit = 1;
}

static void save_shot(const char *path) {
    SDL_Surface *s = SDL_RenderReadPixels(g_ren, NULL);
    if (!s) { fprintf(stderr, "test-script: read pixels: %s\n", SDL_GetError()); return; }
    if (SDL_SavePNG(s, path)) printf("test-script: saved %s (%dx%d)\n", path, s->w, s->h);
    else fprintf(stderr, "test-script: can't save %s: %s\n", path, SDL_GetError());
    fflush(stdout);
    SDL_DestroySurface(s);
}

/* ------------------------------------------------------------ main */

static void try_attach_parent_console(void) {
#ifdef _WIN32
    /* Keep an output handle we were given (redirected to a file or a
     * pipe); only borrow the parent's console when we have none. */
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h != NULL && h != INVALID_HANDLE_VALUE) return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
#endif
}

static void usage(void) {
    printf("usage: disk-display [--port N] [--demo] [--test-script FILE]\n"
           "  --port N    TCP port cpmemu connects to (default %d; the profile's\n"
           "              DISKVIEW_DISPLAY)\n"
           "  --demo      a made-up FIF and disk traffic; no cpmemu\n"
           "  --test-script FILE  scripted clicks and PNG shots, for tests\n"
           "Click a drive in the list to keep it on the platter; click again to\n"
           "follow the drive in use.\n", DEFAULT_PORT);
}

static void set_title(void) {
    char t[320];
    if (g_demo) SDL_snprintf(t, sizeof t, "Disk activity - demo");
    else if (g_peer != INVALID_SOCKET)
        SDL_snprintf(t, sizeof t, "Disk activity - %s", g_title_ctrls[0] ? g_title_ctrls : "cpmemu");
    else SDL_snprintf(t, sizeof t, "Disk activity - waiting for cpmemu on 127.0.0.1:%d", g_port);
    const char *cur = SDL_GetWindowTitle(g_win);
    if (!cur || strcmp(cur, t) != 0) SDL_SetWindowTitle(g_win, t);
}

int main(int argc, char **argv) {
    try_attach_parent_console();
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--port") && i + 1 < argc) g_port = atoi(argv[++i]);
        else if (!strcmp(a, "--demo")) g_demo = 1;
        else if (!strcmp(a, "--test-script") && i + 1 < argc) {
            g_script = fopen(argv[++i], "r");
            if (!g_script) { fprintf(stderr, "disk-display: can't open %s\n", argv[i]); return 2; }
        }
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else { fprintf(stderr, "disk-display: unknown option '%s'\n", a); usage(); return 2; }
    }
    if (g_port <= 0 || g_port > 65535) g_port = DEFAULT_PORT;

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "disk-display: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    if (!g_demo && !net_listen(g_port)) { SDL_Quit(); return 1; }
    /* A scripted test runs hidden: nothing appears on the user's desktop
     * or takes the focus (shots read the renderer, not the screen). */
    SDL_WindowFlags wf = SDL_WINDOW_RESIZABLE | (g_script ? SDL_WINDOW_HIDDEN : 0);
    if (!SDL_CreateWindowAndRenderer("Disk activity", VIEW_W, VIEW_H, wf, &g_win, &g_ren)) {
        fprintf(stderr, "disk-display: window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderLogicalPresentation(g_ren, VIEW_W, VIEW_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(g_ren, 1);

    /* Reopen at the size and place the window last had (never in a
     * scripted test: those keep the default window and leave the file). */
    static winpos_t wp;
    char wpkey[8];
    snprintf(wpkey, sizeof wpkey, "%d", g_port);
    winpos_open(&wp, "disk-display", wpkey, g_script != NULL);
    winpos_apply(&wp, g_win);

    model_reset();
    if (g_demo) demo_init();
    printf("disk-display: %s\n", g_demo ? "demo" : "listening");
    fflush(stdout);

    while (!g_quit) {
        SDL_Event ev;
        winpos_tick(&wp);
        while (SDL_PollEvent(&ev)) {
            winpos_event(&wp, &ev);
            if (ev.type == SDL_EVENT_QUIT) g_quit = 1;
            else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                SDL_ConvertEventToRenderCoordinates(g_ren, &ev);
                click(ev.button.x, ev.button.y);
            }
        }
        Uint64 now = SDL_GetTicks();
        if (now == 0) now = 1;                                   /* 0 = never */
        script_step(now);
        if (g_demo) demo_tick(now);
        else {
            int was = g_peer != INVALID_SOCKET;
            net_poll(now);
            if (was && g_peer == INVALID_SOCKET) { /* keep the picture, greyed */ }
        }
        set_title();
        draw(now);
        if (g_shot_path[0]) { save_shot(g_shot_path); g_shot_path[0] = 0; }
        SDL_RenderPresent(g_ren);
        Uint64 spent = SDL_GetTicks() - now;           /* vsync paces us; cap ~60 fps without */
        if (spent < 16) SDL_Delay((Uint32)(16 - spent));
    }

    if (g_peer != INVALID_SOCKET)   closesocket(g_peer);
    if (g_listen != INVALID_SOCKET) closesocket(g_listen);
    model_reset();
    SDL_DestroyRenderer(g_ren);
    winpos_close(&wp);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    return 0;
}
