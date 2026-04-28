/*
 * dazzler-display — SDL3 renderer for the Cromemco DAZZLER emulation.
 *
 * Listens on a TCP port (default 13750). When cpmemu connects, it
 * streams fixed-size 2054-byte packets describing the DAZZLER card's
 * current state (enable, mode, FBBASE) plus the 2K framebuffer. This
 * program decodes the quadrant-packed 64x64 16-color layout and paints
 * it to an SDL window.
 *
 * Protocol (see cpmemu/src/dazzler.c for emitter):
 *   byte  0     magic 'D' = 0x44
 *   byte  1     version = 1
 *   byte  2     enable (0/1)
 *   byte  3     mode byte (informational)
 *   bytes 4-5   FBBASE, little-endian (informational)
 *   bytes 6-2053  framebuffer (2048 bytes)
 *
 * Build: see build.bat. Requires SDL3 dev package; set SDL2_DIR (kept
 * that name for continuity with earlier versions) to its root before
 * running the build script.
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

#define DEFAULT_PORT   13750
#define WIN_SCALE      8
#define FB_W           64
#define FB_H           64
#define MSG_SIZE       2054
#define FB_OFFSET      6       /* offset of framebuffer bytes in a message */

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

/* Decode a 64x64 16-color quadrant-packed framebuffer into a linear
 * ARGB8888 pixel array. Per the DAZZLER memory model:
 *   Q0 (0-31, 0-31)    offset 0
 *   Q1 (32-63, 0-31)   offset 512
 *   Q2 (0-31, 32-63)   offset 1024
 *   Q3 (32-63, 32-63)  offset 1536
 * Within each 512-byte quadrant: 32 rows × 16 bytes, 2 pixels per byte.
 * Even-X pixel in the low nibble, odd-X pixel in the high nibble. */
static void decode_64x64_16color(const uint8_t *fb, uint32_t *pixels) {
    for (int y = 0; y < FB_H; y++) {
        int yo = (y & 32) ? 1024 : 0;
        int ly = y & 31;
        for (int x = 0; x < FB_W; x++) {
            int xo = (x & 32) ? 512 : 0;
            int lx = x & 31;
            uint8_t byte  = fb[xo + yo + ly * 16 + (lx >> 1)];
            uint8_t color = (lx & 1) ? (byte >> 4) : (byte & 0x0F);
            pixels[y * FB_W + x] = PALETTE[color];
        }
    }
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

int main(int argc, char **argv) {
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
        FB_W * WIN_SCALE, FB_H * WIN_SCALE,
        SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    /* Lock the window to a 1:1 aspect ratio (FB is 64x64). Without
     * this the user could drag to any rectangle and INTEGER_SCALE
     * would letterbox huge bands of black; pinning aspect keeps the
     * pixels square at every size. min == max == 1.0 fixes it. */
    SDL_SetWindowAspectRatio(win, 1.0f, 1.0f);
    /* Floor: 4x scale = 256x256, still readable. */
    SDL_SetWindowMinimumSize(win, FB_W * 4, FB_H * 4);

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);

    /* 64x64 streaming texture; SDL scales via SDL_RenderTexture with
     * NULL dst rect. INTEGER_SCALE gives pixel-perfect scaling — what
     * we want for authentic chunky pixels. */
    SDL_SetRenderLogicalPresentation(
        ren, FB_W, FB_H, SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);

    SDL_Texture *tex = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
        FB_W, FB_H);
    if (!tex) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);

    SOCKET lsock = listener_open(port);
    if (lsock == INVALID_SOCKET) return 2;
    printf("dazzler-display listening on 127.0.0.1:%d\n", port);

    SOCKET csock = INVALID_SOCKET;
    uint8_t msg[MSG_SIZE];
    size_t  msg_have = 0;
    uint32_t pixels[FB_W * FB_H];
    memset(pixels, 0, sizeof pixels);
    int last_enable = -1;    /* sentinel to force initial title update */

    int running = 1;
    while (running) {
        /* SDL event pump — essential for the window to stay responsive. */
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN &&
                     ev.key.key == SDLK_ESCAPE) running = 0;
        }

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
                    printf("emulator closed\n");
                    break;
                } else {
                    int err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK) break;
                    closesocket(csock);
                    csock = INVALID_SOCKET;
                    SDL_SetWindowTitle(win, "DAZZLER - error");
                    fprintf(stderr, "recv error: %d\n", err);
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
                    int enable = msg[2];
                    if (enable != last_enable) {
                        last_enable = enable;
                        SDL_SetWindowTitle(win, enable
                            ? "DAZZLER - connected (on)"
                            : "DAZZLER - connected (off)");
                    }
                    if (enable) {
                        decode_64x64_16color(&msg[FB_OFFSET], pixels);
                    } else {
                        memset(pixels, 0, sizeof pixels);
                    }
                    SDL_UpdateTexture(tex, NULL, pixels, FB_W * 4);
                }
            }
        }

        /* Repaint. VSync-capped by SDL_SetRenderVSync above. */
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
