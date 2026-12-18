/*
 * dazzler-display — SDL3 renderer for the Cromemco DAZZLER emulation.
 *
 * Listens on a TCP port (default 13750). When cpmemu connects, it
 * streams fixed-size 2054-byte packets describing the DAZZLER card's
 * current state (enable, mode, FBBASE) plus the 2K framebuffer. The
 * mode byte selects one of four pixel-grid layouts and we decode
 * accordingly; switching modes mid-session recreates the streaming
 * texture and SDL logical presentation at the new resolution.
 *
 * Supported DAZZLER modes (port 0F bits 5-6):
 *   0x00  64x64 mono     1 bit/pixel,  single 512-byte quadrant
 *   0x20  32x32 color    4 bits/pixel, single 512-byte quadrant
 *   0x40  128x128 mono   1 bit/pixel,  4-quadrant X4 (4x2 px/byte)
 *   0x60  64x64 color    4 bits/pixel, 4-quadrant 16-color (default)
 *
 * Protocol (see cpmemu/src/dazzler.c for emitter):
 *   byte  0     magic 'D' = 0x44
 *   byte  1     version = 1
 *   byte  2     enable (0/1)
 *   byte  3     mode byte
 *   bytes 4-5   FBBASE, little-endian (informational)
 *   bytes 6-2053  framebuffer (2048 bytes)
 *
 * Build: see build.bat. Requires SDL3 dev package; set SDL2_DIR (kept
 * that name for continuity with earlier versions) to its root before
 * running the build script.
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

#define DEFAULT_PORT   13750
#define MSG_SIZE       2054
#define FB_OFFSET      6       /* offset of framebuffer bytes in a message */
#define FB_MAX_W       128     /* largest pixel grid (X4 mode) */
#define FB_MAX_H       128
#define WIN_DEFAULT_W  512     /* 64x64 * 8x scale, also 128x128 * 4x */
#define WIN_DEFAULT_H  512

/* DAZZLER 16-color palette (approximate RGB for the dim/bright scheme
 * documented by Cromemco). Entry 8 is "also black" in the hardware,
 * matching the skill reference. */
static const uint32_t PALETTE[16] = {
    0xFF000000,  /* 0 BLACK    */
    0xFF800000,  /* 1 DRED     */
    0xFF008000,  /* 2 DGREEN   */
    0xFF808000,  /* 3 DYELLOW  */
    0xFF000080,  /* 4 DBLUE    */
    0xFF800080,  /* 5 DPURPLE  */
    0xFF008080,  /* 6 DCYAN    */
    0xFF808080,  /* 7 GREY     */
    0xFF000000,  /* 8 also BLACK */
    0xFFFF0000,  /* 9 BRED     */
    0xFF00FF00,  /*10 BGREEN   */
    0xFFFFFF00,  /*11 BYELLOW  */
    0xFF0000FF,  /*12 BBLUE    */
    0xFFFF00FF,  /*13 BPURPLE  */
    0xFF00FFFF,  /*14 BCYAN    */
    0xFFFFFFFF,  /*15 WHITE    */
};

/* DAZZLER mode register (port 0F write):
 *   bits 0-3: foreground color nibble (used in mono modes; for color
 *             modes the per-pixel nibble in framebuffer wins)
 *   bit 4:    0 = monochrome (1 bit/pixel), 1 = color (4 bits/pixel)
 *   bit 5:    0 = low resolution (32 base), 1 = high resolution (64 base)
 *   bit 6:    0 = normal, 1 = X4 mode (forces 128x128 monochrome)
 *   bit 7:    unused
 *
 * Cross-checked against the GRAPHX library's CHARMSET routine and
 * the d128b.mac / fix-pixel-mapping.md docs. The library defines
 * three resolution modes that produce these mode bytes (with `c` =
 * foreground color in the low nibble):
 *   R64BW (mode 0x20+c): bit5    set         → 64x64 mono
 *   R64   (mode 0x30+c): bits5,4 set         → 64x64 color
 *   R128  (mode 0x70+c): bits6,5,4 set       → 128x128 mono (X4)
 *
 * Five distinct pixel grids in total. Dispatch:
 *   - bit 6 set                → 128x128 mono (X4 wins regardless)
 *   - else (bit 5, bit 4)      → 32 or 64 base, mono or color
 */

/* X4 (128x128 mono) bit layout within a 4x2 block byte. Indexed by
 * (dzy & 1) * 4 + (dzx & 3). Even line: D0 D1 D4 D5; odd line: D2 D3
 * D6 D7. Cross-referenced against the d128b.mac BITMASK table. */
static const uint8_t BITMASK_X4[8] = {
    0x01, 0x02, 0x10, 0x20,    /* even line: px=0..3 */
    0x04, 0x08, 0x40, 0x80     /* odd line:  px=0..3 */
};

/* 64x64 16-color (mode 0x60). Four 512-byte quadrants, 2 pixels per
 * byte, low nibble = even X, high nibble = odd X. The historical
 * dazzler-display only supported this mode. */
static void decode_64x64_color(const uint8_t *fb, uint32_t *pixels, uint8_t mode) {
    (void)mode;
    for (int y = 0; y < 64; y++) {
        int yo = (y & 32) ? 1024 : 0;
        int ly = y & 31;
        for (int x = 0; x < 64; x++) {
            int xo = (x & 32) ? 512 : 0;
            int lx = x & 31;
            uint8_t byte  = fb[xo + yo + ly * 16 + (lx >> 1)];
            uint8_t color = (lx & 1) ? (byte >> 4) : (byte & 0x0F);
            pixels[y * 64 + x] = PALETTE[color];
        }
    }
}

/* 32x32 16-color (mode 0x20). Single 512-byte quadrant, same in-byte
 * layout as 64x64 color but no quadrant split. */
static void decode_32x32_color(const uint8_t *fb, uint32_t *pixels, uint8_t mode) {
    (void)mode;
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            uint8_t byte  = fb[y * 16 + (x >> 1)];
            uint8_t color = (x & 1) ? (byte >> 4) : (byte & 0x0F);
            pixels[y * 32 + x] = PALETTE[color];
        }
    }
}

/* 32x32 monochrome (mode 0x00). Same 512-byte single-quadrant
 * memory layout as 32x32 color — 2 nibbles per byte — but the
 * library writes 0x00 or 0x0F/0xF0 nibble masks rather than palette
 * indices. Render: any non-zero nibble = foreground, zero = bg.
 * Foreground color comes from the mode register's low nibble. */
static void decode_32x32_mono(const uint8_t *fb, uint32_t *pixels, uint8_t mode) {
    uint32_t fg = PALETTE[mode & 0x0F];
    uint32_t bg = PALETTE[0];
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            uint8_t byte   = fb[y * 16 + (x >> 1)];
            uint8_t nibble = (x & 1) ? (byte >> 4) : (byte & 0x0F);
            pixels[y * 32 + x] = nibble ? fg : bg;
        }
    }
}

/* 64x64 monochrome (mode 0x20). Same 4-quadrant 2K layout as 64x64
 * color (verified against GRAPHX library's PIXADDR routine, which
 * returns a nibble mask of 0x0F or 0xF0 in B/W mode — i.e. it sets
 * an entire color nibble, not a single bit). Render: any non-zero
 * nibble = foreground, zero = bg. Foreground color comes from the
 * mode register's low nibble. */
static void decode_64x64_mono(const uint8_t *fb, uint32_t *pixels, uint8_t mode) {
    uint32_t fg = PALETTE[mode & 0x0F];
    uint32_t bg = PALETTE[0];
    for (int y = 0; y < 64; y++) {
        int yo = (y & 32) ? 1024 : 0;
        int ly = y & 31;
        for (int x = 0; x < 64; x++) {
            int xo = (x & 32) ? 512 : 0;
            int lx = x & 31;
            uint8_t byte   = fb[xo + yo + ly * 16 + (lx >> 1)];
            uint8_t nibble = (lx & 1) ? (byte >> 4) : (byte & 0x0F);
            pixels[y * 64 + x] = nibble ? fg : bg;
        }
    }
}

/* 128x128 monochrome (mode 0x40, "X4" mode). Four 512-byte quadrants
 * at offsets 0/512/1024/1536, each covering a 64x64 region. Each byte
 * within a quadrant covers a 4-wide x 2-tall pixel block, with bits
 * arranged so that even and odd lines share the same byte addresses:
 *   Even line: D0 D1 D4 D5
 *   Odd line:  D2 D3 D6 D7
 * (The Cromemco-defined layout that the d128b.mac library targets;
 * see fix-pixel-mapping.md for the derivation.) */
static void decode_128x128_mono(const uint8_t *fb, uint32_t *pixels, uint8_t mode) {
    uint32_t fg = PALETTE[mode & 0x0F];
    uint32_t bg = PALETTE[0];
    for (int y = 0; y < 128; y++) {
        int yo  = (y & 64) ? 1024 : 0;
        int dzy = y & 63;
        for (int x = 0; x < 128; x++) {
            int xo  = (x & 64) ? 512 : 0;
            int dzx = x & 63;
            int byte_off = xo + yo + (dzx >> 2) + ((dzy & 0xFE) << 3);
            int bit_idx  = ((dzy & 1) << 2) | (dzx & 3);
            uint8_t mask = BITMASK_X4[bit_idx];
            pixels[y * 128 + x] = (fb[byte_off] & mask) ? fg : bg;
        }
    }
}

typedef void (*decode_fn)(const uint8_t *, uint32_t *, uint8_t);

typedef struct {
    int          w, h;
    decode_fn    decode;
    const char  *name;
} dz_mode_t;

#define MODE_32_MONO   0
#define MODE_32_COLOR  1
#define MODE_64_MONO   2
#define MODE_64_COLOR  3
#define MODE_128_MONO  4

static const dz_mode_t MODES[5] = {
    {  32,  32, decode_32x32_mono,    "32x32 mono"   },
    {  32,  32, decode_32x32_color,   "32x32 color"  },
    {  64,  64, decode_64x64_mono,    "64x64 mono"   },
    {  64,  64, decode_64x64_color,   "64x64 color"  },
    { 128, 128, decode_128x128_mono,  "128x128 mono" },
};

/* Map a mode-register byte to a MODES[] index. X4 (bit 6) wins
 * regardless of the other resolution/color bits, since X4 forces
 * 128x128 monochrome. Otherwise bits 5+4 select among the four
 * non-X4 grids. */
static int mode_index_for(uint8_t mode) {
    if (mode & 0x40) return MODE_128_MONO;
    /* bits 5,4: 00=32 mono, 01=32 color, 10=64 mono, 11=64 color */
    return (mode >> 4) & 3;
}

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

/* ------------------------------------------------------------ main */

/* Built as /SUBSYSTEM:WINDOWS so launching via `start` from a .bat
 * doesn't pop a separate console. To keep diagnostic output visible
 * when the user *does* want it, attach to the parent process's
 * console if one exists and rebind C stdio onto it. Launched via
 * Explorer (no parent console) AttachConsole fails and stdio stays
 * detached - output is silently dropped, which is the right answer
 * for GUI-style launches. */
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
    if (argc > 1) {
        int p = atoi(argv[1]);
        if (p > 0 && p <= 65535) port = (uint16_t)p;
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
        "DAZZLER - waiting for emulator",
        WIN_DEFAULT_W, WIN_DEFAULT_H,
        SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    /* Lock the window to a 1:1 aspect ratio. All four DAZZLER modes
     * have square pixel grids (32x32, 64x64, 128x128), so the window
     * stays square at every size. INTEGER_SCALE then gives the
     * largest integer scale that fits — chunky and pixel-perfect. */
    SDL_SetWindowAspectRatio(win, 1.0f, 1.0f);
    /* Floor: 256x256 — at the highest resolution (128x128) that's a
     * 2x scale (still readable); at lower resolutions it gets chunkier. */
    SDL_SetWindowMinimumSize(win, 256, 256);

    /* Reopen at the size and place the window last had. */
    static winpos_t wp;
    char wpkey[8];
    snprintf(wpkey, sizeof wpkey, "%u", (unsigned)port);
    winpos_open(&wp, "dazzler-display", wpkey, 0);
    winpos_apply(&wp, win);

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);

    /* The texture and logical presentation are recreated whenever the
     * emulator changes mode — the pixel grid size has to match. Start
     * in 64x64 color (the historical default; matches what most demos
     * configure on first OUT 0F). cur_mode_idx==-1 forces the first
     * frame to set things up properly, even if mode arrives as 0x60. */
    int          cur_mode_idx = -1;
    SDL_Texture *tex          = NULL;

    SOCKET lsock = listener_open(port);
    if (lsock == INVALID_SOCKET) return 2;
    printf("dazzler-display listening on 127.0.0.1:%d\n", port);

    SOCKET csock = INVALID_SOCKET;
    uint8_t msg[MSG_SIZE];
    size_t  msg_have = 0;
    /* Sized for the largest mode (128x128). Smaller modes use the
     * leading w*h entries; the rest are unused. */
    uint32_t pixels[FB_MAX_W * FB_MAX_H];
    memset(pixels, 0, sizeof pixels);
    int last_enable = -1;    /* sentinel to force initial title update */

    int running = 1;
    while (running) {
        /* SDL event pump — essential for the window to stay responsive. */
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            winpos_event(&wp, &ev);
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN &&
                     ev.key.key == SDLK_ESCAPE) running = 0;
        }
        winpos_tick(&wp);

        /* Accept one client at a time. */
        if (csock == INVALID_SOCKET) {
            csock = accept(lsock, NULL, NULL);
            if (csock != INVALID_SOCKET) {
                sock_set_nonblock(csock);
                msg_have = 0;
                SDL_SetWindowTitle(win, "DAZZLER - connected");
                printf("emulator connected\n");
            }
        }

        /* Drain whatever the client sent. Non-blocking, so we read
         * until WOULDBLOCK or a full message. */
        if (csock != INVALID_SOCKET) {
            for (;;) {
                int rc = recv(csock, (char *)msg + msg_have,
                              (int)(MSG_SIZE - msg_have), 0);
                if (rc > 0) {
                    msg_have += (size_t)rc;
                } else if (rc == 0) {
                    closesocket(csock);
                    csock = INVALID_SOCKET;
                    SDL_SetWindowTitle(win, "DAZZLER - emulator closed");
                    printf("emulator closed - exiting\n");
                    running = 0;   /* exit with cpmemu, like the other companions */
                    break;
                } else {
                    int err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK) break;
                    closesocket(csock);
                    csock = INVALID_SOCKET;
                    SDL_SetWindowTitle(win, "DAZZLER - error");
                    fprintf(stderr, "recv error: %d - exiting\n", err);
                    running = 0;   /* connection error = cpmemu gone; exit too */
                    break;
                }
                if (msg_have == MSG_SIZE) break;
            }

            if (msg_have == MSG_SIZE) {
                msg_have = 0;
                if (msg[0] != 'D' || msg[1] != 1) {
                    fprintf(stderr, "bad magic/version: %02X %02X\n",
                            msg[0], msg[1]);
                } else {
                    int     enable   = msg[2];
                    uint8_t mode     = msg[3];
                    int     mode_idx = mode_index_for(mode);

                    /* Mode change -> recreate texture + logical
                     * presentation at the new pixel grid size. The
                     * window itself is unchanged; INTEGER_SCALE will
                     * pick a new integer scale factor automatically. */
                    int mode_changed = (mode_idx != cur_mode_idx);
                    if (mode_changed) {
                        cur_mode_idx = mode_idx;
                        if (tex) SDL_DestroyTexture(tex);
                        const dz_mode_t *m = &MODES[mode_idx];
                        SDL_SetRenderLogicalPresentation(
                            ren, m->w, m->h,
                            SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);
                        tex = SDL_CreateTexture(
                            ren, SDL_PIXELFORMAT_ARGB8888,
                            SDL_TEXTUREACCESS_STREAMING, m->w, m->h);
                        if (!tex) {
                            fprintf(stderr,
                                "SDL_CreateTexture(%dx%d): %s\n",
                                m->w, m->h, SDL_GetError());
                            running = 0;
                            break;
                        }
                        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
                        memset(pixels, 0, (size_t)m->w * m->h * 4);
                        printf("DAZZLER mode -> %s (mode byte 0x%02X)\n",
                               m->name, mode);
                    }

                    if (enable != last_enable || mode_changed) {
                        last_enable = enable;
                        char tbuf[64];
                        snprintf(tbuf, sizeof tbuf,
                                 "DAZZLER - %s, %s",
                                 enable ? "on" : "off",
                                 MODES[cur_mode_idx].name);
                        SDL_SetWindowTitle(win, tbuf);
                    }

                    const dz_mode_t *m = &MODES[cur_mode_idx];
                    if (enable) {
                        m->decode(&msg[FB_OFFSET], pixels, mode);
                    } else {
                        memset(pixels, 0, (size_t)m->w * m->h * 4);
                    }
                    SDL_UpdateTexture(tex, NULL, pixels, m->w * 4);
                }
            }
        }

        /* Repaint. VSync-capped by SDL_SetRenderVSync above. */
        SDL_RenderClear(ren);
        if (tex) SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
    }

    if (csock != INVALID_SOCKET) closesocket(csock);
    closesocket(lsock);
    if (tex) SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    winpos_close(&wp);
    SDL_DestroyWindow(win);
    SDL_Quit();
    WSACleanup();
    return 0;
}
