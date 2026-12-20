/*
 * sdi-display - SDL3 renderer for the Cromemco SDI emulation.
 *
 * Sibling of dazzler-display / tek-display / sound-player: a separate
 * native window that connects to cpmemu over TCP (default 13752) and
 * renders the SDI card's colour-graphics output.
 *
 * This is the S2 skeleton: it opens a window, accepts the emulator's
 * connection, parses the framed wire protocol, tracks control-register
 * state (reflected in the window title), and paints black. Palette and
 * frame-buffer decoding - the actual picture - arrive in S3.
 *
 * Wire protocol (card -> display; see cpmemu/src/cromemco_sdi.c):
 *   header: u8 magic 'S', u8 cmd, u16 len (little-endian payload length)
 *   cmd 01 RESET   len 0
 *   cmd 02 MODE    len 2   [ctrl (port 82h), ctrl2 (port 83h)]
 *   cmd 03 PALETTE len 48  16 x [r,g,b] nybbles          (S3)
 *   cmd 04 FRAME   len 2+n [u16 offset][n frame-buffer bytes]  (S3)
 *
 * Build: see build.bat. Requires the SDL3 dev package; SDL2_DIR (name
 * kept for continuity) points at it - by default the sibling
 * dazzler-display\SDL3-3.4.4 copy.
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"   /* ../common: POSIX stand-ins on Linux */

#include <SDL3/SDL.h>
#include "winpos.h"   /* ../common: reopen where last left */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT   13752
#define WIRE_MAGIC     'S'
#define MSG_RESET      0x01
#define MSG_MODE       0x02
#define MSG_PALETTE    0x03
#define MSG_FRAME      0x04     /* page 0 (also the single page normally) */
#define MSG_FRAME1     0x05     /* page 1 (window mode) */

/* The SDI's DMA window is 48K at 0x4000. All four modes' buffers live
 * inside it, so the display shadows this window and interprets the
 * bytes per the current mode:
 *
 *   mode         buffer  columns  stride  rows  resolution
 *   nybble 12K   12K     92       0x80    121   184 x 121
 *   nybble 48K   48K     189      0x100   241   378 x 241
 *   bit    12K   12K     92       0x80    121   368 x 242
 *   bit    48K   48K     189      0x100   241   756 x 482
 *
 * Both sizes have 3 control columns (0-2) and the picture from column
 * 3 (manual pp. 16-17: 12K picture = base+180h to base+6F00h).
 * Column-major: byte addr = base + col*stride + row. In nybble mode a
 * byte = 2 horizontal pixels, D3-D0 = left, D7-D4 = right (manual
 * p. 32, "Byte/Pixel Correspondence"). In bit mode a byte
 * = a 4-wide x 2-tall block of 1bpp sub-pixels (BITMASK_X4 below), so
 * bit mode doubles both dimensions. 48K base = 0x4000; 12K base comes
 * from the B/A bits (0x0000/0x4000/0x8000/0xC000). */
#define FB_BASE        0x4000
#define FB_SIZE        0xC000        /* 49152 */
#define MAX_W          756           /* bit-48K, the largest grid */
#define MAX_H          482
#define WIN_DEFAULT_W  756           /* 2x nybble-48K / 1x bit-48K */
#define WIN_DEFAULT_H  482

/* Bit-mapped 4x2 block: bit for sub-pixel (subx 0..3, suby 0..1) =
 * BITMASK_X4[suby*4 + subx]. Top row = D0 D1 D4 D5, bottom = D2 D3 D6
 * D7 (manual "Byte/Pixel Correspondence"). Same layout as the Dazzler
 * X4 mode. */
static const uint8_t BITMASK_X4[8] = {
    0x01, 0x02, 0x10, 0x20,      /* suby 0: subx 0..3 */
    0x04, 0x08, 0x40, 0x80       /* suby 1: subx 0..3 */
};

/* Control-register (port 82h) bit helpers. */
#define CTRL_E(c)  (((c) & 0x80) != 0)   /* display enable */
#define CTRL_S(c)  (((c) & 0x40) != 0)   /* 0 = 12K, 1 = 48K */
#define CTRL_C(c)  (((c) & 0x08) != 0)   /* bit-mode key code: 0-pixel slot */
#define CTRL_F(c)  (((c) & 0x04) != 0)   /* 0 = nybble, 1 = bit */
/* Secondary control (port 83h) bit helpers. */
#define CTRL2_IN(c) (((c) & 0x04) != 0)  /* page windowing (composite) */
#define CTRL2_AF(c) (((c) & 0x08) != 0)  /* Auto-Fill: 0 = copy left */

/* ------------------------------------------------------------ network */

static void sock_set_nonblock(SOCKET s) {
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
}

static SOCKET listener_open(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) {
        fprintf(stderr, "socket() failed: %d\n", WSAGetLastError());
        return INVALID_SOCKET;
    }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof yes);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (bind(s, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "bind(%d) failed: %d\n", port, WSAGetLastError());
        closesocket(s);
        return INVALID_SOCKET;
    }
    if (listen(s, 1) != 0) {
        fprintf(stderr, "listen() failed: %d\n", WSAGetLastError());
        closesocket(s);
        return INVALID_SOCKET;
    }
    sock_set_nonblock(s);
    return s;
}

/* ------------------------------------------------------------ state */

static uint8_t  g_ctrl  = 0;   /* last MODE ctrl (port 82h) */
static uint8_t  g_ctrl2 = 0;   /* last MODE ctrl2 (port 83h) */
static uint32_t g_palette[16]; /* Colour Map, ARGB8888 */
static uint8_t  g_fb[FB_SIZE]; /* 48K DMA window shadow (page 0) */
static uint8_t  g_fb1[FB_SIZE];/* window-mode page 1 */
static int      g_scene_dirty = 1;  /* re-decode the picture when set */
static int      g_verbose = 0;      /* -v: log every MODE/RESET message */
static int      g_keep = 0;         /* -k: keep window open on disconnect */
static const char *g_dump = NULL;   /* --dump FILE: write the picture at exit */

/* Expand a 4-bit intensity (0-15) to 8-bit (0,17,34,...,255). */
static uint32_t rgb444(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u
         | ((uint32_t)(r * 17) << 16)
         | ((uint32_t)(g * 17) << 8)
         |  (uint32_t)(b * 17);
}

/* Geometry of the current mode, derived from the control register. */
typedef struct {
    int base;       /* frame-buffer base address */
    int stride;     /* bytes per column (0x80 12K / 0x100 48K) */
    int col0;       /* first image column index (past the control area) */
    int ncols;      /* image columns */
    int nrows;      /* image rows (per column) */
    int bit;        /* 1 = bit-mapped, 0 = nybble-mapped */
    int w, h;       /* render resolution */
} geom_t;

static geom_t sdi_geom(uint8_t ctrl) {
    geom_t g;
    g.bit = CTRL_F(ctrl);
    if (CTRL_S(ctrl)) {                     /* 48K: base 0x4000 mandatory */
        g.base = 0x4000; g.stride = 0x100; g.col0 = 3;
        g.ncols = 189;   g.nrows  = 241;
    } else {                                /* 12K: base from B/A bits */
        g.base = (ctrl & 0x03) * 0x4000;    /* 0000/4000/8000/C000 */
        g.stride = 0x80; g.col0 = 3;
        g.ncols = 92;    g.nrows = 121;
    }
    if (g.bit) { g.w = g.ncols * 4; g.h = g.nrows * 2; }
    else       { g.w = g.ncols * 2; g.h = g.nrows;     }
    return g;
}

/* Fetch a byte at (column, row) from a given page buffer, or 0 if
 * outside the shadow window (e.g. a 12K image based at 0x0000). */
static uint8_t fb_get(const uint8_t *fb, const geom_t *g, int col, int row) {
    int idx = g->base + col * g->stride + row - FB_BASE;
    if (idx < 0 || idx >= FB_SIZE) return 0;
    return fb[idx];
}
static uint8_t fb_at(const geom_t *g, int col, int row) {
    return fb_get(g_fb, g, col, row);
}

/* Dual-resolution / window segment of a byte column (see decode()). */
static int sdi_seg(int col) { return col >> 3; }

/* Decode the current mode's image area into an ARGB pixel grid.
 *
 * Nybble: byte = 2 horizontal pixels through the Colour Map. Auto-Fill
 *   (port 83h AF) turns a 0 nybble into "copy the pixel to the left"
 *   (manual 2.8), reset per scanline.
 * Bit: byte = a 4x2 block of 1bpp sub-pixels; 1 -> Colour Map slot 15,
 *   0 -> slot 0 (or slot 1 when the key-code bit C is set).
 *
 * Dual resolution (manual 2.6, p. 33): when the bit option is on, the
 * Control Area picks per segment whether it is hi-res (bit) or normal
 * (nybble), so both coexist. Segments are 8 byte columns, except the
 * first: segment k = columns with col/8 == k, so segment 0 is the 5
 * picture columns 3-7 (48K: 5 + 23 x 8 = 189; 12K: 12 segments, the
 * last 7 wide). Its control bit is in control column k/8, bit k&7
 * (column 0 bit 0 = the first segment).
 * The raster is always the hi-res grid; a nybble segment's two pixels
 * each fill a 2x2 sub-pixel block. */
static void decode(uint32_t *pixels, const geom_t *g) {
    if (g->bit) {
        int one = 15;
        int zero = CTRL_C(g_ctrl) ? 1 : 0;      /* key code */
        for (int y = 0; y < g->h; y++) {
            int byterow = y >> 1;
            for (int x = 0; x < g->w; x++) {
                int col = g->col0 + (x >> 2);
                uint8_t byte = fb_at(g, col, byterow);
                int seg  = sdi_seg(col);
                uint8_t ctl = fb_at(g, seg >> 3, byterow);   /* control col */
                int subx = x & 3, suby = y & 1;
                uint32_t pix;
                if ((ctl >> (seg & 7)) & 1) {            /* hi-res segment */
                    uint8_t mask = BITMASK_X4[(suby << 2) | subx];
                    pix = g_palette[(byte & mask) ? one : zero];
                } else {                                 /* nybble segment */
                    uint8_t nyb = (subx < 2) ? (byte & 0x0F) : (byte >> 4);
                    pix = g_palette[nyb];
                }
                pixels[y * g->w + x] = pix;
            }
        }
    } else {
        int af = CTRL2_AF(g_ctrl2);
        for (int y = 0; y < g->h; y++) {
            uint32_t left = g_palette[0];        /* leading-0 seed */
            for (int x = 0; x < g->w; x++) {
                int col = g->col0 + (x >> 1);
                uint8_t byte = fb_at(g, col, y);
                uint8_t nyb  = (x & 1) ? (byte >> 4) : (byte & 0x0F);
                uint32_t c;
                if (af && nyb == 0) {
                    c = left;                    /* copy pixel to the left */
                } else {
                    c = g_palette[nyb];
                    left = c;
                }
                pixels[y * g->w + x] = c;
            }
        }
    }
}

/* Window mode (manual 2.7): page 0's control area picks, per 8-column
 * segment, which page shows. IN with F=0 -> both pages nybble; IN with
 * F=1 -> page 0 nybble, page 1 bit-mapped hi-res. Only page 0's control
 * area is consulted. */
static void decode_window(uint32_t *pixels, const geom_t *g) {
    int one = 15, zero = CTRL_C(g_ctrl) ? 1 : 0;
    for (int y = 0; y < g->h; y++) {
        int byterow = g->bit ? (y >> 1) : y;
        for (int x = 0; x < g->w; x++) {
            int col = g->col0 + (g->bit ? (x >> 2) : (x >> 1));
            int seg = sdi_seg(col);
            uint8_t ctl = fb_get(g_fb, g, seg >> 3, byterow);  /* page-0 ctrl */
            int show_p1 = (ctl >> (seg & 7)) & 1;
            uint32_t pix;
            if (g->bit) {
                int subx = x & 3, suby = y & 1;
                if (show_p1) {                       /* page 1: bit-mapped */
                    uint8_t byte = fb_get(g_fb1, g, col, byterow);
                    uint8_t mask = BITMASK_X4[(suby << 2) | subx];
                    pix = g_palette[(byte & mask) ? one : zero];
                } else {                             /* page 0: nybble 2x2 */
                    uint8_t byte = fb_get(g_fb, g, col, byterow);
                    uint8_t nyb = (subx < 2) ? (byte & 0x0F) : (byte >> 4);
                    pix = g_palette[nyb];
                }
            } else {                                 /* both pages nybble */
                const uint8_t *src = show_p1 ? g_fb1 : g_fb;
                uint8_t byte = fb_get(src, g, col, byterow);
                uint8_t nyb = (x & 1) ? (byte >> 4) : (byte & 0x0F);
                pix = g_palette[nyb];
            }
            pixels[y * g->w + x] = pix;
        }
    }
}

static void update_title(SDL_Window *win, int connected) {
    char t[96];
    if (!connected) {
        SDL_SetWindowTitle(win, "SDI - waiting for emulator");
        return;
    }
    snprintf(t, sizeof t, "SDI - %s, %s, %s%s",
             CTRL_E(g_ctrl) ? "on"  : "off",
             CTRL_S(g_ctrl) ? "48K" : "12K",
             CTRL_F(g_ctrl) ? "bit" : "nybble",
             CTRL2_IN(g_ctrl2) ? ", window" : "");
    SDL_SetWindowTitle(win, t);
}

/* Handle one complete message. Returns 1 if the display state changed
 * enough to warrant a title refresh. */
static int handle_msg(uint8_t cmd, const uint8_t *payload, uint16_t len) {
    switch (cmd) {
    case MSG_RESET:
        g_ctrl = g_ctrl2 = 0;
        g_scene_dirty = 1;
        if (g_verbose) printf("SDI: reset\n");
        return 1;
    case MSG_MODE:
        if (len >= 2) {
            g_ctrl  = payload[0];
            g_ctrl2 = payload[1];
            g_scene_dirty = 1;
            /* Routine and frequent (a program toggles screen-enable /
             * page bits every frame), so only under -v. The window title
             * already reflects the current mode, and a real resolution
             * change is logged once where the texture is rebuilt. */
            if (g_verbose)
                printf("SDI: mode ctrl=%02X ctrl2=%02X (%s %s %s)\n",
                       g_ctrl, g_ctrl2,
                       CTRL_E(g_ctrl) ? "on"  : "off",
                       CTRL_S(g_ctrl) ? "48K" : "12K",
                       CTRL_F(g_ctrl) ? "bit" : "nybble");
        }
        return 1;
    case MSG_PALETTE:
        if (len >= 48) {
            for (int i = 0; i < 16; i++)
                g_palette[i] = rgb444(payload[i*3], payload[i*3+1],
                                      payload[i*3+2]);
            g_scene_dirty = 1;
        }
        return 0;
    case MSG_FRAME:
    case MSG_FRAME1: {
        /* [u16 offset][bytes] spliced into page 0 (FRAME) or page 1
         * (FRAME1, window mode). */
        if (len < 2) return 0;
        uint16_t offset = (uint16_t)(payload[0] | (payload[1] << 8));
        int n = len - 2;
        if (offset + n > FB_SIZE) n = FB_SIZE - offset;   /* clamp */
        uint8_t *dst = (cmd == MSG_FRAME1) ? g_fb1 : g_fb;
        if (n > 0) memcpy(dst + offset, payload + 2, (size_t)n);
        g_scene_dirty = 1;
        return 0;
    }
    default:
        fprintf(stderr, "SDI: unknown cmd %02X (len %u)\n", cmd, len);
        return 0;
    }
}

/* --dump: decode the picture as it stands and write it as a 24-bit BMP,
 * at the mode's own resolution (black when the display is off). For
 * tests: run with SDL_VIDEO_DRIVER=offscreen and no window appears. */
static int dump_bmp(const char *path) {
    static uint32_t px[MAX_W * MAX_H];
    geom_t g = sdi_geom(g_ctrl);
    if (CTRL_E(g_ctrl)) {
        if (CTRL2_IN(g_ctrl2)) decode_window(px, &g);
        else                   decode(px, &g);
    } else {
        memset(px, 0, sizeof px);
    }
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "--dump: can't write %s\n", path); return 1; }
    int rowb = (g.w * 3 + 3) & ~3;
    uint32_t size = 54u + (uint32_t)rowb * g.h;
    uint8_t h[54] = { 'B', 'M' };
    #define PUT32(o, v) (h[o] = (uint8_t)(v), h[o+1] = (uint8_t)((v) >> 8), \
                         h[o+2] = (uint8_t)((v) >> 16), h[o+3] = (uint8_t)((v) >> 24))
    PUT32(2, size); PUT32(10, 54u); PUT32(14, 40u);
    PUT32(18, (uint32_t)g.w); PUT32(22, (uint32_t)g.h);
    h[26] = 1; h[28] = 24;
    PUT32(34, (uint32_t)rowb * g.h);
    #undef PUT32
    fwrite(h, 1, sizeof h, f);
    static uint8_t row[MAX_W * 3 + 4];
    for (int y = g.h - 1; y >= 0; y--) {          /* BMP rows bottom-up */
        memset(row, 0, (size_t)rowb);
        for (int x = 0; x < g.w; x++) {
            uint32_t c = px[y * g.w + x];
            row[x*3]   = (uint8_t)c;                /* B */
            row[x*3+1] = (uint8_t)(c >> 8);         /* G */
            row[x*3+2] = (uint8_t)(c >> 16);        /* R */
        }
        fwrite(row, 1, (size_t)rowb, f);
    }
    fclose(f);
    printf("picture written to %s (%dx%d)\n", path, g.w, g.h);
    return 0;
}

/* ------------------------------------------------------------ main */

static void try_attach_parent_console(void) {
#ifdef _WIN32
    /* Output already going to a file or a pipe (cpmemu's autostart sends
     * it to logs\<program>.log; or `> file` by hand): keep it. Borrowing
     * the parent's console would put our messages under cpmemu's MON>. */
    DWORD t = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    if (t == FILE_TYPE_DISK || t == FILE_TYPE_PIPE) return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        freopen("CONIN$",  "r", stdin);
    }
#endif
}

int main(int argc, char **argv) {
    try_attach_parent_console();

    uint16_t port = DEFAULT_PORT;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
            g_verbose = 1;
        } else if (strcmp(argv[i], "-k") == 0 || strcmp(argv[i], "--keep") == 0) {
            g_keep = 1;
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            g_dump = argv[++i];
        } else {
            int p = atoi(argv[i]);
            if (p > 0 && p <= 65535) port = (uint16_t)p;
        }
    }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *win = SDL_CreateWindow(
        "SDI - waiting for emulator",
        WIN_DEFAULT_W, WIN_DEFAULT_H,
        SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    /* Lock the window to the picture's aspect ratio so dragging can't
     * squash it into an odd rectangle (like the Dazzler's square lock).
     * The SDI's four modes each have their own ~1.56:1 grid, so unlike
     * the Dazzler this isn't a fixed 1:1 - it's re-locked to the current
     * grid on a resolution change below. Start at the default window
     * (nybble/bit-48K) aspect; floor at a readable half size. */
    SDL_SetWindowAspectRatio(win,
        (float)WIN_DEFAULT_W / WIN_DEFAULT_H,
        (float)WIN_DEFAULT_W / WIN_DEFAULT_H);
    SDL_SetWindowMinimumSize(win, WIN_DEFAULT_W / 2, WIN_DEFAULT_H / 2);

    /* Reopen at the size and place the window last had. */
    static winpos_t wp;
    char wpkey[8];
    snprintf(wpkey, sizeof wpkey, "%u", (unsigned)port);
    if (!g_dump) {                 /* a test run leaves the saved place alone */
        winpos_open(&wp, "sdi-display", wpkey, 0);
        winpos_apply(&wp, win);
    }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);

    /* The streaming texture matches the native pixel grid and is
     * recreated whenever the mode changes resolution (nybble/bit,
     * 12K/48K); the window is letterboxed onto it with nearest-
     * neighbour so the pixels stay chunky. Sized for the largest grid
     * (bit-48K, 756x482). Start NULL - the first enabled frame builds
     * it at the right size. */
    SDL_Texture *tex = NULL;
    int cur_w = 0, cur_h = 0;

    static uint32_t pixels[MAX_W * MAX_H];
    /* Default palette = grey ramp, so the window shows something even
     * before the emulator sends a real Colour Map. */
    for (int i = 0; i < 16; i++) g_palette[i] = rgb444(i, i, i);
    memset(pixels, 0, sizeof pixels);

    SOCKET lsock = listener_open(port);
    if (lsock == INVALID_SOCKET) return 2;
    printf("sdi-display listening on 127.0.0.1:%d\n", port);

    SOCKET csock = INVALID_SOCKET;

    /* Streaming parser: accumulate bytes, peel off complete
     * [4-byte header][payload] messages. Sized for the largest S3
     * message (a full 48K frame slice + header). */
    static uint8_t acc[70000];
    size_t acc_len = 0;

    int running = 1;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (!g_dump) winpos_event(&wp, &ev);
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN &&
                     ev.key.key == SDLK_ESCAPE) running = 0;
        }
        if (!g_dump) winpos_tick(&wp);

        if (csock == INVALID_SOCKET) {
            csock = accept(lsock, NULL, NULL);
            if (csock != INVALID_SOCKET) {
                sock_set_nonblock(csock);
                acc_len = 0;
                printf("emulator connected\n");
                update_title(win, 1);
            }
        }

        if (csock != INVALID_SOCKET) {
            for (;;) {
                if (acc_len >= sizeof acc) break;   /* full; drain via parse */
                int rc = recv(csock, (char *)acc + acc_len,
                              (int)(sizeof acc - acc_len), 0);
                if (rc > 0) {
                    acc_len += (size_t)rc;
                } else if (rc == 0) {
                    closesocket(csock);
                    csock = INVALID_SOCKET;
                    if (g_keep) {
                        /* Demo mode: a headless render (cpmemutk) disconnects
                         * when its script ends - keep the window up showing
                         * the finished picture, ready to accept a re-run. */
                        printf("emulator closed - window kept (--keep)\n");
                        update_title(win, 0);
                        break;
                    }
                    printf("emulator closed - exiting\n");
                    running = 0;
                    break;
                } else {
                    int err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK) break;
                    closesocket(csock);
                    csock = INVALID_SOCKET;
                    fprintf(stderr, "recv error: %d - exiting\n", err);
                    running = 0;
                    break;
                }
            }

            /* Peel complete messages off the front of the accumulator. */
            size_t off = 0;
            int title_dirty = 0;
            while (acc_len - off >= 4) {
                if (acc[off] != WIRE_MAGIC) {
                    /* Resync: skip one byte and keep scanning. */
                    off++;
                    continue;
                }
                uint8_t  cmd = acc[off + 1];
                uint16_t len = (uint16_t)(acc[off + 2] | (acc[off + 3] << 8));
                if (acc_len - off < (size_t)4 + len) break;   /* wait for rest */
                title_dirty |= handle_msg(cmd, acc + off + 4, len);
                off += 4 + len;
            }
            if (off > 0) {
                memmove(acc, acc + off, acc_len - off);
                acc_len -= off;
            }
            if (title_dirty) update_title(win, 1);
        }

        /* Re-decode the picture when something changed. Compute the
         * current mode's geometry, (re)build the texture if the
         * resolution changed, then decode. When disabled (E=0) the
         * screen is black, matching a blanked monitor. */
        if (g_scene_dirty) {
            g_scene_dirty = 0;
            geom_t g = sdi_geom(g_ctrl);

            if (CTRL_E(g_ctrl) && (g.w != cur_w || g.h != cur_h)) {
                if (tex) SDL_DestroyTexture(tex);
                SDL_SetRenderLogicalPresentation(
                    ren, g.w, g.h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                        SDL_TEXTUREACCESS_STREAMING, g.w, g.h);
                if (!tex) {
                    fprintf(stderr, "SDL_CreateTexture(%dx%d): %s\n",
                            g.w, g.h, SDL_GetError());
                    running = 0; break;
                }
                SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
                cur_w = g.w; cur_h = g.h;
                /* Re-lock the drag aspect to this mode's grid so the
                 * window stays proportional to the picture being shown. */
                SDL_SetWindowAspectRatio(win, (float)g.w / g.h,
                                              (float)g.w / g.h);
                printf("SDI mode -> %dx%d %s %s\n", g.w, g.h,
                       CTRL_S(g_ctrl) ? "48K" : "12K",
                       g.bit ? "bit" : "nybble");
            }

            if (tex) {
                if (CTRL_E(g_ctrl)) {
                    if (CTRL2_IN(g_ctrl2)) decode_window(pixels, &g);
                    else                   decode(pixels, &g);
                } else {
                    memset(pixels, 0, (size_t)cur_w * cur_h * 4);
                }
                SDL_UpdateTexture(tex, NULL, pixels, cur_w * 4);
            }
        }

        SDL_RenderClear(ren);
        if (tex) SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
    }

    int rc = g_dump ? dump_bmp(g_dump) : 0;
    if (csock != INVALID_SOCKET) closesocket(csock);
    closesocket(lsock);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    if (!g_dump) winpos_close(&wp);
    SDL_DestroyWindow(win);
    SDL_Quit();
    WSACleanup();
    return rc;
}
