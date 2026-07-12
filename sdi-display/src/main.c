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

/* Default window: 2x the nybble-48K native grid (378x241). Real pixel
 * layout arrives in S3; for now the window is just a black canvas. */
#define WIN_DEFAULT_W  756
#define WIN_DEFAULT_H  482

/* Control-register (port 82h) bit helpers. */
#define CTRL_E(c)  (((c) & 0x80) != 0)   /* display enable */
#define CTRL_S(c)  (((c) & 0x40) != 0)   /* 0 = 12K, 1 = 48K */
#define CTRL_F(c)  (((c) & 0x04) != 0)   /* 0 = nybble, 1 = bit */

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

static uint8_t g_ctrl  = 0;    /* last MODE ctrl (port 82h) */
static uint8_t g_ctrl2 = 0;    /* last MODE ctrl2 (port 83h) */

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
        printf("SDI: reset\n");
        return 1;
    case MSG_MODE:
        if (len >= 2) {
            g_ctrl  = payload[0];
            g_ctrl2 = payload[1];
            printf("SDI: mode ctrl=%02X ctrl2=%02X (%s %s %s)\n",
                   g_ctrl, g_ctrl2,
                   CTRL_E(g_ctrl) ? "on"  : "off",
                   CTRL_S(g_ctrl) ? "48K" : "12K",
                   CTRL_F(g_ctrl) ? "bit" : "nybble");
        }
        return 1;
    case MSG_PALETTE:
    case MSG_FRAME:
        /* S3 payloads - accepted and ignored for now so the stream
         * stays in sync if a newer emulator sends them. */
        return 0;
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

        /* S2: black canvas. Pixels arrive in S3. */
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderPresent(ren);
    }

    if (csock != INVALID_SOCKET) closesocket(csock);
    closesocket(lsock);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    WSACleanup();
    return 0;
}
