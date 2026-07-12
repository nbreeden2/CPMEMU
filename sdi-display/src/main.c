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

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT   13752
#define WIRE_MAGIC     'S'
#define MSG_RESET      0x01
#define MSG_MODE       0x02
#define MSG_PALETTE    0x03
#define MSG_FRAME      0x04

/* Nybble-mapped 48K native grid = 378x241; default window is 2x. */
#define IMG_W          378
#define IMG_H          241
#define WIN_DEFAULT_W  (IMG_W * 2)
#define WIN_DEFAULT_H  (IMG_H * 2)

/* Frame buffer: the SDI's 48K DMA window, base 0x4000. The image area
 * starts at 0x4300 (768-byte control area first) and is laid out
 * column-major - addr = 0x4000 + (col<<8) + row, one 256-byte column
 * per vertical strip, each byte = two horizontally-adjacent pixels
 * (upper nybble = left). Cols 0x43..0xFF span the 378 wide picture. */
#define FB_BASE        0x4000
#define FB_SIZE        0xC000        /* 49152 */
#define IMG_COL0       0x43          /* first image column (high byte) */

/* Control-register (port 82h) bit helpers. */
#define CTRL_E(c)  (((c) & 0x80) != 0)   /* display enable */
#define CTRL_S(c)  (((c) & 0x40) != 0)   /* 0 = 12K, 1 = 48K */
#define CTRL_F(c)  (((c) & 0x04) != 0)   /* 0 = nybble, 1 = bit */
/* Secondary control (port 83h) bit helpers. */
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
static uint8_t  g_fb[FB_SIZE]; /* 48K DMA window shadow */
static int      g_scene_dirty = 1;  /* re-decode the picture when set */

/* Expand a 4-bit intensity (0-15) to 8-bit (0,17,34,...,255). */
static uint32_t rgb444(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u
         | ((uint32_t)(r * 17) << 16)
         | ((uint32_t)(g * 17) << 8)
         |  (uint32_t)(b * 17);
}

/* Decode the nybble-mapped 48K image area into an ARGB pixel grid.
 *
 * Auto-Fill (port 83h AF bit): when set, a 0 nybble no longer means
 * "colour 0" - it means "copy the colour of the pixel to the left"
 * (manual 2.8), so a solid region is drawn from just its left edge.
 * Codes 1-15 keep their colours. Reset to the left edge each scanline
 * (a leading 0 seeds from colour 0). */
static void decode_nybble48(uint32_t *pixels) {
    int af = CTRL2_AF(g_ctrl2);
    for (int y = 0; y < IMG_H; y++) {
        uint32_t left = g_palette[0];                /* leading-0 seed */
        for (int x = 0; x < IMG_W; x++) {
            int col  = IMG_COL0 + (x >> 1);          /* high address byte */
            int idx  = (col << 8) + y - FB_BASE;     /* offset into g_fb  */
            uint8_t byte = g_fb[idx];
            uint8_t nyb  = (x & 1) ? (byte & 0x0F)   /* odd  x = right px */
                                   : (byte >> 4);    /* even x = left  px */
            uint32_t c;
            if (af && nyb == 0) {
                c = left;                            /* copy pixel to the left */
            } else {
                c = g_palette[nyb];
                left = c;
            }
            pixels[y * IMG_W + x] = c;
        }
    }
}

static void update_title(SDL_Window *win, int connected) {
    char t[96];
    if (!connected) {
        SDL_SetWindowTitle(win, "SDI - waiting for emulator");
        return;
    }
    snprintf(t, sizeof t, "SDI - %s, %s, %s",
             CTRL_E(g_ctrl) ? "on"  : "off",
             CTRL_S(g_ctrl) ? "48K" : "12K",
             CTRL_F(g_ctrl) ? "bit" : "nybble");
    SDL_SetWindowTitle(win, t);
}

/* Handle one complete message. Returns 1 if the display state changed
 * enough to warrant a title refresh. */
static int handle_msg(uint8_t cmd, const uint8_t *payload, uint16_t len) {
    switch (cmd) {
    case MSG_RESET:
        g_ctrl = g_ctrl2 = 0;
        g_scene_dirty = 1;
        printf("SDI: reset\n");
        return 1;
    case MSG_MODE:
        if (len >= 2) {
            g_ctrl  = payload[0];
            g_ctrl2 = payload[1];
            g_scene_dirty = 1;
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
    case MSG_FRAME: {
        /* [u16 offset][bytes] spliced into the 48K window shadow. */
        if (len < 2) return 0;
        uint16_t offset = (uint16_t)(payload[0] | (payload[1] << 8));
        int n = len - 2;
        if (offset + n > FB_SIZE) n = FB_SIZE - offset;   /* clamp */
        if (n > 0) memcpy(g_fb + offset, payload + 2, (size_t)n);
        g_scene_dirty = 1;
        return 0;
    }
    default:
        fprintf(stderr, "SDI: unknown cmd %02X (len %u)\n", cmd, len);
        return 0;
    }
}

/* ------------------------------------------------------------ main */

static void try_attach_parent_console(void) {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        freopen("CONIN$",  "r", stdin);
    }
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
        "SDI - waiting for emulator",
        WIN_DEFAULT_W, WIN_DEFAULT_H,
        SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);

    /* Render target: the native 378x241 nybble-48K grid, blitted to
     * the window letterboxed with nearest-neighbour so the pixels stay
     * chunky. (12K + bit-mapped grids recreate this in S5.) */
    SDL_SetRenderLogicalPresentation(ren, IMG_W, IMG_H,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STREAMING,
                                         IMG_W, IMG_H);
    if (!tex) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);

    static uint32_t pixels[IMG_W * IMG_H];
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
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN &&
                     ev.key.key == SDLK_ESCAPE) running = 0;
        }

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

        /* Re-decode the picture when something changed. When the card
         * is disabled (E=0) the screen is black, matching a blanked
         * monitor. Only 48K nybble mode renders in S3. */
        if (g_scene_dirty) {
            g_scene_dirty = 0;
            if (CTRL_E(g_ctrl) && CTRL_S(g_ctrl) && !CTRL_F(g_ctrl))
                decode_nybble48(pixels);
            else
                memset(pixels, 0, sizeof pixels);
            SDL_UpdateTexture(tex, NULL, pixels, IMG_W * 4);
        }

        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
    }

    if (csock != INVALID_SOCKET) closesocket(csock);
    closesocket(lsock);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    WSACleanup();
    return 0;
}
