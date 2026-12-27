/*
 * vio-display - the screen of cpmemu's IMSAI VIO card (VIO_CARD.md).
 *
 * A separate SDL3 window, sibling of sdi-display. It listens on TCP
 * (default 13758); cpmemu's VIO card connects and streams the board's
 * 2K screen RAM and its command byte. The window draws what a monitor
 * on the real board shows: 80 or 40 characters by 24 or 12 lines of
 * 7x10-dot characters from the VIO character ROM.
 *
 * Wire protocol (card -> display; cpmemu/src/imsai_vio.c):
 *   header: u8 'V', u8 cmd, u16 len (little-endian), then len bytes
 *   01 RESET  len 0
 *   02 MODE   len 1    u8 latch: D0 /W80 (1 = 40 cols), D1 /L24 (1 = 12
 *                      lines), D3-D2 MD1-MD0 (00 blank, 01 upper 128 +
 *                      reverse, 10 lower 128 + reverse, 11 all 256),
 *                      D4 VIDREV (whole screen reverse)
 *   03 FRAME  len 2+n  u16 offset into screen RAM, n bytes
 *
 * Settings (this program's own, VIO_CARD.md section 6): F2 changes the
 * colour (white, green, amber), F3 switches the scanline effect, F1
 * shows the keys in the title bar. They are kept in vio-display.settings
 * beside the program. Other keys are left for the VIO keyboard.
 *
 * Options: PORT, -v (log messages), -k/--keep (stay open when cpmemu
 * goes), --dump FILE (write the picture as a BMP at exit, for tests;
 * also leaves the saved window place and settings alone).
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
#include "vio_charset.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT   13758
#define WIRE_MAGIC     'V'
#define MSG_RESET      0x01
#define MSG_MODE       0x02
#define MSG_FRAME      0x03

#define RAM_SIZE       2048
/* The board's raster: 80 x 7 dots by 24 x 10 scans. */
#define DOTS_W         560
#define DOTS_H         240
/* Texture: each dot 2 wide and each scan 4 rows (a scan drawn as two
 * lines, as on a 4:3 monitor, then doubled), so the window is sharp at
 * its full size and the scanline effect has rows to darken. */
#define SX             2
#define SY             4
#define TEX_W          (DOTS_W * SX)          /* 1120 */
#define TEX_H          (DOTS_H * SY)          /* 960  */
#define WIN_DEFAULT_W  840
#define WIN_DEFAULT_H  720

#define L_W40(l)   (((l) & 0x01) != 0)
#define L_L12(l)   (((l) & 0x02) != 0)
#define L_MODE(l)  (((l) >> 2) & 3)
#define L_REV(l)   (((l) & 0x10) != 0)

/* ------------------------------------------------------------ settings */

typedef struct { const char *name; uint32_t fg, bg; } colour_t;
static const colour_t COLOURS[] = {
    { "white", 0xFFFFFFFFu, 0xFF303030u },   /* z80pack's default: 48,48,48 */
    { "green", 0xFF40FF60u, 0xFF001A08u },
    { "amber", 0xFFFFB000u, 0xFF201400u },
};
#define N_COLOURS ((int)(sizeof COLOURS / sizeof COLOURS[0]))

static int  g_colour = 0;
static int  g_scanlines = 0;
static char g_settings_path[1024];

static void settings_path_init(void) {
    const char *base = SDL_GetBasePath();   /* SDL owns it */
    snprintf(g_settings_path, sizeof g_settings_path, "%svio-display.settings",
             base ? base : "");
}

static void settings_load(void) {
    FILE *f = fopen(g_settings_path, "r");
    char line[128], name[32];
    int v;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "colour %31s", name) == 1) {
            for (int i = 0; i < N_COLOURS; i++)
                if (strcmp(name, COLOURS[i].name) == 0) g_colour = i;
        } else if (sscanf(line, "scanlines %d", &v) == 1) {
            g_scanlines = v != 0;
        }
    }
    fclose(f);
}

static void settings_save(void) {
    FILE *f = fopen(g_settings_path, "w");
    if (!f) return;               /* a read-only folder is fine */
    fprintf(f, "# vio-display settings: F2 colour, F3 scanlines\n");
    fprintf(f, "colour %s\nscanlines %d\n", COLOURS[g_colour].name, g_scanlines);
    fclose(f);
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

/* ------------------------------------------------------------ picture */

static uint8_t g_ram[RAM_SIZE];   /* shadow of the board's screen RAM */
static uint8_t g_latch = 0;       /* last MODE */
static int     g_dirty = 1;       /* redraw when set */
static int     g_verbose = 0;
static int     g_keep = 0;
static const char *g_dump = NULL;

/* 1 bit per dot of the 560 x 240 raster, for --dump and the texture. */
static uint8_t g_dots[DOTS_H][DOTS_W];

static const char *mode_name(uint8_t l) {
    switch (L_MODE(l)) {
    case 0:  return "blank";
    case 1:  return "upper 128";
    case 2:  return "lower 128";
    default: return "256 graphics";
    }
}

/* Character cells -> dots. Returns 0 when the screen is blanked (every
 * dot dark, background included: the board gates the video off). */
static int render_dots(void) {
    int mode = L_MODE(g_latch);
    if (mode == 0) {
        memset(g_dots, 0, sizeof g_dots);
        return 0;
    }
    int cols = L_W40(g_latch) ? 40 : 80;
    int rows = L_L12(g_latch) ? 12 : 24;
    int dw = L_W40(g_latch) ? 2 : 1;          /* dot width in raster dots */
    int dh = L_L12(g_latch) ? 2 : 1;          /* scan height in raster scans */
    int vidrev = L_REV(g_latch);
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            uint8_t code = g_ram[r * cols + c];
            int glyph, rev;
            switch (mode) {
            /* Upper 128: 7-bit code into the ROM's top half [VERIFY:
             * z80pack uses charset[(c << 1) & 0xFF] here]. */
            case 1:  glyph = 0x80 | (code & 0x7F); rev = code >> 7; break;
            case 2:  glyph = code & 0x7F;          rev = code >> 7; break;
            default: glyph = code;                 rev = 0;         break;
            }
            rev ^= vidrev;
            for (int gy = 0; gy < 10; gy++) {
                uint8_t bits = vio_charset[glyph][gy];
                for (int gx = 0; gx < 7; gx++) {
                    uint8_t lit = (uint8_t)(((bits >> (6 - gx)) & 1) ^ rev);
                    int x0 = (c * 7 + gx) * dw, y0 = (r * 10 + gy) * dh;
                    for (int yy = 0; yy < dh; yy++)
                        for (int xx = 0; xx < dw; xx++)
                            g_dots[y0 + yy][x0 + xx] = lit ? 1 : 2;   /* 2 = unlit */
                }
            }
        }
    }
    return 1;
}

static uint32_t scale_rgb(uint32_t c, int pct) {
    uint32_t r = ((c >> 16) & 0xFF) * pct / 100;
    uint32_t g = ((c >> 8) & 0xFF) * pct / 100;
    uint32_t b = (c & 0xFF) * pct / 100;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void render_pixels(uint32_t *px) {
    const colour_t *k = &COLOURS[g_colour];
    uint32_t pal[3] = { 0xFF000000u, k->fg, k->bg };
    uint32_t dim[3] = { 0xFF000000u, scale_rgb(k->fg, 35), scale_rgb(k->bg, 35) };
    for (int y = 0; y < DOTS_H; y++) {
        for (int sub = 0; sub < SY; sub++) {
            uint32_t *row = px + (size_t)(y * SY + sub) * TEX_W;
            /* Scanlines: the last of each scan's four rows darker. */
            const uint32_t *p = (g_scanlines && sub == SY - 1) ? dim : pal;
            for (int x = 0; x < DOTS_W; x++) {
                uint32_t c = p[g_dots[y][x]];
                row[x * SX] = c;
                row[x * SX + 1] = c;
            }
        }
    }
}

/* --dump: the 560 x 240 raster as a 24-bit BMP in the current colours. */
static int dump_bmp(const char *path) {
    render_dots();
    const colour_t *k = &COLOURS[g_colour];
    uint32_t pal[3] = { 0, k->fg, k->bg };
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "--dump: can't write %s\n", path); return 1; }
    int rowb = (DOTS_W * 3 + 3) & ~3;
    uint32_t size = 54u + (uint32_t)rowb * DOTS_H;
    uint8_t h[54] = { 'B', 'M' };
    #define PUT32(o, v) (h[o] = (uint8_t)(v), h[o+1] = (uint8_t)((v) >> 8), \
                         h[o+2] = (uint8_t)((v) >> 16), h[o+3] = (uint8_t)((v) >> 24))
    PUT32(2, size); PUT32(10, 54u); PUT32(14, 40u);
    PUT32(18, (uint32_t)DOTS_W); PUT32(22, (uint32_t)DOTS_H);
    h[26] = 1; h[28] = 24;
    PUT32(34, (uint32_t)rowb * DOTS_H);
    #undef PUT32
    fwrite(h, 1, sizeof h, f);
    static uint8_t row[DOTS_W * 3 + 4];
    for (int y = DOTS_H - 1; y >= 0; y--) {
        memset(row, 0, (size_t)rowb);
        for (int x = 0; x < DOTS_W; x++) {
            uint32_t c = pal[g_dots[y][x]];
            row[x*3]   = (uint8_t)c;
            row[x*3+1] = (uint8_t)(c >> 8);
            row[x*3+2] = (uint8_t)(c >> 16);
        }
        fwrite(row, 1, (size_t)rowb, f);
    }
    fclose(f);
    printf("picture written to %s (%dx%d, latch %02X)\n", path, DOTS_W, DOTS_H, g_latch);
    return 0;
}

/* ------------------------------------------------------------ title */

static Uint64 g_note_until = 0;     /* a settings note shows until then */
static char   g_note[96];

static void update_title(SDL_Window *win, int connected) {
    char t[160];
    if (g_note_until && SDL_GetTicks() < g_note_until) {
        snprintf(t, sizeof t, "VIO - %s", g_note);
    } else if (!connected) {
        snprintf(t, sizeof t, "VIO - waiting for emulator  (F1 keys)");
    } else {
        snprintf(t, sizeof t, "VIO - %dx%d, %s%s  (F1 keys)",
                 L_W40(g_latch) ? 40 : 80, L_L12(g_latch) ? 12 : 24,
                 mode_name(g_latch), L_REV(g_latch) ? ", reverse" : "");
    }
    SDL_SetWindowTitle(win, t);
}

static void note(SDL_Window *win, int connected, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_note, sizeof g_note, fmt, ap);
    va_end(ap);
    g_note_until = SDL_GetTicks() + 4000;
    update_title(win, connected);
}

/* ------------------------------------------------------------ messages */

static int handle_msg(uint8_t cmd, const uint8_t *p, uint16_t len) {
    switch (cmd) {
    case MSG_RESET:
        memset(g_ram, 0, sizeof g_ram);
        g_latch = 0;
        g_dirty = 1;
        if (g_verbose) printf("VIO: reset\n");
        return 1;
    case MSG_MODE:
        if (len >= 1) {
            g_latch = (uint8_t)(p[0] & 0x1F);
            g_dirty = 1;
            if (g_verbose) printf("VIO: mode %02X\n", g_latch);
        }
        return 1;
    case MSG_FRAME: {
        if (len < 2) return 0;
        int off = p[0] | (p[1] << 8);
        int n = len - 2;
        if (off >= RAM_SIZE) return 0;
        if (off + n > RAM_SIZE) n = RAM_SIZE - off;
        memcpy(g_ram + off, p + 2, (size_t)n);
        g_dirty = 1;
        return 0;
    }
    default:
        fprintf(stderr, "VIO: unknown cmd %02X (len %u)\n", cmd, len);
        return 0;
    }
}

/* ------------------------------------------------------------ main */

static void try_attach_parent_console(void) {
#ifdef _WIN32
    /* Output already going to a file or a pipe (cpmemu's autostart sends
     * it to logs\vio-display.log): keep it. */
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
            int pn = atoi(argv[i]);
            if (pn > 0 && pn <= 65535) port = (uint16_t)pn;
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
    settings_path_init();
    if (!g_dump) settings_load();     /* a test run draws in the defaults */

    SDL_Window *win = SDL_CreateWindow("VIO - waiting for emulator  (F1 keys)",
                                       WIN_DEFAULT_W, WIN_DEFAULT_H,
                                       SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowAspectRatio(win, (float)TEX_W / TEX_H, (float)TEX_W / TEX_H);
    SDL_SetWindowMinimumSize(win, TEX_W / 4, TEX_H / 4);

    static winpos_t wp;
    char wpkey[8];
    snprintf(wpkey, sizeof wpkey, "%u", (unsigned)port);
    if (!g_dump) {
        winpos_open(&wp, "vio-display", wpkey, 0);
        winpos_apply(&wp, win);
    }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);
    SDL_SetRenderLogicalPresentation(ren, TEX_W, TEX_H,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STREAMING, TEX_W, TEX_H);
    if (!tex) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return 1;
    }
    /* Smooth when the window is smaller than the texture (text stays
     * readable), crisp at full size. */
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    static uint32_t pixels[TEX_W * TEX_H];

    SOCKET lsock = listener_open(port);
    if (lsock == INVALID_SOCKET) return 2;
    printf("vio-display listening on 127.0.0.1:%d\n", port);
    SOCKET csock = INVALID_SOCKET;

    static uint8_t acc[16384];
    size_t acc_len = 0;
    int connected = 0;
    int running = 1;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (!g_dump) winpos_event(&wp, &ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                /* F-keys are this window's own; everything else is the
                 * VIO keyboard's (phase 3), so Esc does not close it. */
                if (ev.key.key == SDLK_F1) {
                    note(win, connected, "F2 colour (%s), F3 scanlines (%s)",
                         COLOURS[g_colour].name, g_scanlines ? "on" : "off");
                } else if (ev.key.key == SDLK_F2) {
                    g_colour = (g_colour + 1) % N_COLOURS;
                    if (!g_dump) settings_save();
                    g_dirty = 1;
                    note(win, connected, "colour: %s (F2 changes it)",
                         COLOURS[g_colour].name);
                } else if (ev.key.key == SDLK_F3) {
                    g_scanlines = !g_scanlines;
                    if (!g_dump) settings_save();
                    g_dirty = 1;
                    note(win, connected, "scanlines %s (F3 switches them)",
                         g_scanlines ? "on" : "off");
                }
            }
        }
        if (!g_dump) winpos_tick(&wp);
        if (g_note_until && SDL_GetTicks() >= g_note_until) {
            g_note_until = 0;
            update_title(win, connected);
        }

        if (csock == INVALID_SOCKET) {
            csock = accept(lsock, NULL, NULL);
            if (csock != INVALID_SOCKET) {
                sock_set_nonblock(csock);
                acc_len = 0;
                connected = 1;
                printf("emulator connected\n");
                update_title(win, 1);
            }
        }

        if (csock != INVALID_SOCKET) {
            for (;;) {
                if (acc_len >= sizeof acc) break;
                int rc = recv(csock, (char *)acc + acc_len,
                              (int)(sizeof acc - acc_len), 0);
                if (rc > 0) {
                    acc_len += (size_t)rc;
                } else if (rc == 0) {
                    closesocket(csock);
                    csock = INVALID_SOCKET;
                    connected = 0;
                    if (g_keep) {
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
                    connected = 0;
                    fprintf(stderr, "recv error: %d - exiting\n", err);
                    running = 0;
                    break;
                }
            }

            size_t off = 0;
            int title_dirty = 0;
            while (acc_len - off >= 4) {
                if (acc[off] != WIRE_MAGIC) { off++; continue; }   /* resync */
                uint8_t  cmd = acc[off + 1];
                uint16_t len = (uint16_t)(acc[off + 2] | (acc[off + 3] << 8));
                if (len > sizeof acc - 4) { off++; continue; }      /* garbage */
                if (acc_len - off < (size_t)4 + len) break;
                title_dirty |= handle_msg(cmd, acc + off + 4, len);
                off += 4 + len;
            }
            if (off > 0) {
                memmove(acc, acc + off, acc_len - off);
                acc_len -= off;
            }
            if (title_dirty) update_title(win, connected);
        }

        if (g_dirty) {
            g_dirty = 0;
            render_dots();
            render_pixels(pixels);
            SDL_UpdateTexture(tex, NULL, pixels, TEX_W * 4);
        }
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        if (g_dump) SDL_Delay(5);      /* offscreen: no vsync to pace us */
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
