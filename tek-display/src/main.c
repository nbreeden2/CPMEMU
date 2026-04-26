/*
 * tek-display — SDL3 renderer for the Tektronix 4010/4014 emulation.
 *
 * Step 4 (this build): TCP client connecting to cpmemu's
 * `tcp-listen:PORT` SIO backend. Bytes the 8080 writes to that
 * channel arrive over the socket as Tek 4010/4014 escape stream;
 * we push them into the decoder's input ring and the storage-tube
 * renderer paints. The --input FILE flag is still here for
 * offline corpus testing.
 *
 * See ../TEK_DISPLAY.md for the full design.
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

#include "tube.h"

#define TEK_W   1024
#define TEK_H    780

#define DEFAULT_HOST     "127.0.0.1"
#define DEFAULT_PORT     13770

static const uint8_t BG_R = 0;
static const uint8_t BG_G = (uint8_t)(0.08 * 255);
static const uint8_t BG_B = 0;

/* ---- TCP client state machine ----------------------------------
 *
 * Three sub-states, all non-blocking so the SDL event loop never
 * stalls:
 *   1. sock invalid, last_attempt > 1s ago → start a new connect.
 *   2. sock valid, not connected         → poll connect via select.
 *   3. sock valid, connected             → recv pending bytes.
 *
 * Same shape as cpmemu's sound.c TCP client. */
typedef enum {
    NET_OFF = 0,        /* user didn't pass --connect */
    NET_DISCONNECTED,   /* trying to connect / waiting to retry */
    NET_CONNECTING,     /* connect in flight (WSAEWOULDBLOCK) */
    NET_CONNECTED,      /* recv'ing bytes */
} net_state_t;

static net_state_t net_state = NET_OFF;
static SOCKET      net_sock  = INVALID_SOCKET;
static char        net_host[128] = DEFAULT_HOST;
static uint16_t    net_port      = DEFAULT_PORT;
static DWORD       net_last_attempt = 0;
static int         net_warned_unreach = 0;

static void net_close(void) {
    if (net_sock != INVALID_SOCKET) { closesocket(net_sock); net_sock = INVALID_SOCKET; }
    net_state = NET_DISCONNECTED;
}

static void net_warn_unreach(void) {
    if (!net_warned_unreach) {
        fprintf(stderr, "tek-display: cannot reach %s:%u (will retry)\n",
                net_host, (unsigned)net_port);
        net_warned_unreach = 1;
    }
}

/* Start a non-blocking connect attempt. */
static void net_start_connect(void) {
    if (net_sock != INVALID_SOCKET) closesocket(net_sock);
    net_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (net_sock == INVALID_SOCKET) return;

    u_long nb = 1;
    ioctlsocket(net_sock, FIONBIO, &nb);

    struct addrinfo hints = {0};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char portstr[16];
    snprintf(portstr, sizeof portstr, "%u", (unsigned)net_port);

    struct addrinfo *ai = NULL;
    if (getaddrinfo(net_host, portstr, &hints, &ai) != 0 || !ai) {
        net_warn_unreach();
        net_close();
        return;
    }
    int rc = connect(net_sock, ai->ai_addr, (int)ai->ai_addrlen);
    freeaddrinfo(ai);
    if (rc == 0) {
        BOOL nodelay = TRUE;
        setsockopt(net_sock, IPPROTO_TCP, TCP_NODELAY,
                   (const char *)&nodelay, sizeof nodelay);
        net_state = NET_CONNECTED;
        net_warned_unreach = 0;
        fprintf(stderr, "tek-display: connected to %s:%u\n",
                net_host, (unsigned)net_port);
        return;
    }
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) {
        net_state = NET_CONNECTING;
        return;
    }
    net_warn_unreach();
    net_close();
}

/* Check an in-flight connect by selecting for writable. */
static void net_poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(net_sock, &wr);
    FD_SET(net_sock, &ex);
    struct timeval tv = {0, 0};
    int n = select(0, NULL, &wr, &ex, &tv);
    if (n <= 0) return;
    if (FD_ISSET(net_sock, &ex)) { net_warn_unreach(); net_close(); return; }
    if (FD_ISSET(net_sock, &wr)) {
        int sockerr = 0;
        int len = (int)sizeof sockerr;
        if (getsockopt(net_sock, SOL_SOCKET, SO_ERROR,
                       (char *)&sockerr, &len) == 0 && sockerr == 0) {
            BOOL nodelay = TRUE;
            setsockopt(net_sock, IPPROTO_TCP, TCP_NODELAY,
                       (const char *)&nodelay, sizeof nodelay);
            net_state = NET_CONNECTED;
            net_warned_unreach = 0;
            fprintf(stderr, "tek-display: connected to %s:%u\n",
                    net_host, (unsigned)net_port);
            return;
        }
        net_warn_unreach();
        net_close();
    }
}

/* Send n bytes over the socket if we're connected. Best-effort:
 * non-blocking send, partial sends just drop the remainder. The
 * keystroke channel is low-volume (one byte per typed character),
 * so a partial send on a healthy localhost connection is essentially
 * impossible. Returns 0 on success, -1 if not connected or send
 * failed (which closes the socket). */
static int net_send(const uint8_t *data, size_t n) {
    if (net_state != NET_CONNECTED) return -1;
    int sent = send(net_sock, (const char *)data, (int)n, 0);
    if (sent == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK) return -1;   /* drop */
        fprintf(stderr, "tek-display: send error %d, closing\n", err);
        net_close();
        return -1;
    }
    return 0;
}

/* Drain whatever bytes are available on the socket (non-blocking)
 * and push them into the decoder. */
static void net_drain(void) {
    uint8_t buf[4096];
    for (;;) {
        int n = recv(net_sock, (char *)buf, (int)sizeof buf, 0);
        if (n > 0) {
            tube_push_input(buf, (size_t)n);
            continue;
        }
        if (n == 0) {
            fprintf(stderr, "tek-display: peer closed connection\n");
            net_close();
            return;
        }
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK) return;     /* no more for now */
        fprintf(stderr, "tek-display: recv error %d, closing\n", err);
        net_close();
        return;
    }
}

/* Per-frame: drive the state machine. Cheap on every state. */
static void net_tick(void) {
    if (net_state == NET_OFF) return;
    DWORD now = GetTickCount();

    if (net_state == NET_CONNECTED) {
        net_drain();
        return;
    }
    if (net_state == NET_CONNECTING) {
        net_poll_connect();
        return;
    }
    /* DISCONNECTED — retry every 1 s. */
    if (now - net_last_attempt >= 1000) {
        net_last_attempt = now;
        net_start_connect();
    }
}

/* Parse host:port — returns 0 on success. */
static int parse_host_port(const char *spec, char *host, size_t hostsz,
                           uint16_t *port) {
    const char *colon = strrchr(spec, ':');
    if (!colon || colon == spec) {
        /* No host part — assume default host with given port. */
        char *end;
        long p = strtol(spec, &end, 10);
        if (*end != 0 || p <= 0 || p > 65535) return -1;
        snprintf(host, hostsz, "%s", DEFAULT_HOST);
        *port = (uint16_t)p;
        return 0;
    }
    size_t hl = (size_t)(colon - spec);
    if (hl >= hostsz) return -1;
    memcpy(host, spec, hl);
    host[hl] = 0;
    char *end;
    long p = strtol(colon + 1, &end, 10);
    if (*end != 0 || p <= 0 || p > 65535) return -1;
    *port = (uint16_t)p;
    return 0;
}

/* ---- Window title management ---------------------------------- */

static void update_title(SDL_Window *win) {
    static net_state_t last = (net_state_t)-1;
    if (last == net_state) return;
    last = net_state;
    char buf[160];
    switch (net_state) {
    case NET_OFF:          snprintf(buf, sizeof buf, "Tek 4010 - offline (use --connect or --input)"); break;
    case NET_DISCONNECTED: snprintf(buf, sizeof buf, "Tek 4010 - waiting for %s:%u", net_host, (unsigned)net_port); break;
    case NET_CONNECTING:   snprintf(buf, sizeof buf, "Tek 4010 - connecting to %s:%u", net_host, (unsigned)net_port); break;
    case NET_CONNECTED:    snprintf(buf, sizeof buf, "Tek 4010 - connected to %s:%u", net_host, (unsigned)net_port); break;
    }
    SDL_SetWindowTitle(win, buf);
}

/* ---- Usage / argv parsing ------------------------------------ */

static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s [--connect [HOST:]PORT | --input FILE] [options]\n"
        "  --connect TARGET   Connect to cpmemu's tcp-listen serial\n"
        "                     backend. TARGET is HOST:PORT or just\n"
        "                     PORT (HOST defaults to 127.0.0.1).\n"
        "                     Default if --connect given without an\n"
        "                     argument: 127.0.0.1:%d.\n"
        "  --input FILE       Offline mode: feed FILE (a .plt or raw\n"
        "                     escape stream) to the decoder. Mutually\n"
        "                     exclusive with --connect.\n"
        "  --baud N           Throttle the decoder to N baud (default\n"
        "                     19200, matches upstream rricharz). 0\n"
        "                     disables throttling. Above 19200 the\n"
        "                     fade is auto-skipped to keep up.\n"
        "  --fast             Skip the temporary-surface fade and\n"
        "                     just clear it each frame. Recommended\n"
        "                     on slower hosts; auto-enabled at high\n"
        "                     baud rates.\n"
        "  --keepsize         Don't reset the font size on screen\n"
        "                     erase. Some historic plot files don't\n"
        "                     re-issue the size escape after a clear\n"
        "                     and look wrong without this.\n"
        "  -h, --help         This help.\n",
        prog, DEFAULT_PORT);
}

int main(int argc, char *argv[]) {
    const char *input_path = NULL;
    int want_connect = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
            input_path = argv[++i];
        } else if (strcmp(argv[i], "--connect") == 0) {
            want_connect = 1;
            /* Optional argument: host:port or port. */
            if (i + 1 < argc && argv[i+1][0] != '-') {
                if (parse_host_port(argv[i+1], net_host, sizeof net_host,
                                    &net_port) != 0) {
                    fprintf(stderr, "bad --connect target: %s\n", argv[i+1]);
                    return 2;
                }
                i++;
            }
        } else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc) {
            char *end;
            long v = strtol(argv[++i], &end, 10);
            if (*end != 0 || v < 0 || v > 1000000) {
                fprintf(stderr, "bad --baud value: %s\n", argv[i]);
                return 2;
            }
            argBaud = (int)v;
        } else if (strcmp(argv[i], "--fast") == 0) {
            argFast = 1;
        } else if (strcmp(argv[i], "--keepsize") == 0) {
            argKeepSize = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]); return 0;
        } else {
            fprintf(stderr, "unknown arg: %s\n", argv[i]);
            usage(argv[0]); return 2;
        }
    }
    if (input_path && want_connect) {
        fprintf(stderr, "--input and --connect are mutually exclusive\n");
        return 2;
    }
    if (input_path && tube_load_input_file(input_path) != 0) return 1;
    if (want_connect) net_state = NET_DISCONNECTED;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    if (want_connect) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            fprintf(stderr, "WSAStartup failed\n");
            SDL_Quit(); return 1;
        }
    }

    SDL_Window *win = SDL_CreateWindow(
        "Tek 4010", TEK_W, TEK_H, SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); SDL_Quit(); return 1; }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); SDL_DestroyWindow(win); SDL_Quit(); return 1; }
    SDL_SetRenderVSync(ren, 1);
    SDL_SetRenderLogicalPresentation(
        ren, TEK_W, TEK_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);

    SDL_Texture *tex_perm = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, TEK_W, TEK_H);
    SDL_Texture *tex_temp = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, TEK_W, TEK_H);
    if (!tex_perm || !tex_temp) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetTextureBlendMode(tex_perm, SDL_BLENDMODE_NONE);
    SDL_SetTextureBlendMode(tex_temp, SDL_BLENDMODE_ADD);
    SDL_SetTextureScaleMode(tex_perm, SDL_SCALEMODE_LINEAR);
    SDL_SetTextureScaleMode(tex_temp, SDL_SCALEMODE_LINEAR);

    tube_set_textures(tex_perm, tex_temp);

    if (want_connect) {
        printf("tek-display: TCP client mode, target %s:%u\n",
               net_host, (unsigned)net_port);
    } else if (input_path) {
        printf("tek-display: offline mode, --input %s\n", input_path);
    } else {
        printf("tek-display: idle (use --connect or --input)\n");
    }
    printf("  ESC or Ctrl-Q to quit.\n");
    update_title(win);

    /* Enable SDL text-input events so we receive UTF-8 strings for
     * each typed character. SDL_EVENT_KEY_DOWN gives us the raw key,
     * which is fine for special keys (Enter, Backspace, Ctrl+letter)
     * but doesn't apply Shift / capslock for printable chars. */
    SDL_StartTextInput(win);

    int first = 1;
    int running = 1;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN) {
                /* App-level shortcuts first — these never go on the
                 * wire. */
                if (ev.key.key == SDLK_ESCAPE) { running = 0; continue; }
                if (ev.key.key == SDLK_Q && (ev.key.mod & SDL_KMOD_CTRL)) {
                    running = 0; continue;
                }
                if (ev.key.key == SDLK_HOME ||
                    ev.key.key == SDLK_PAGEUP ||
                    ev.key.key == SDLK_PAGEDOWN) {
                    tube_doClearPersistent = 1;
                    continue;
                }

                /* Special keys we send to CP/M as their canonical
                 * byte values. Printable characters arrive separately
                 * via SDL_EVENT_TEXT_INPUT so Shift/CapsLock mapping
                 * is handled by the OS. */
                uint8_t b = 0;
                int     have_byte = 1;
                if (ev.key.key == SDLK_RETURN ||
                    ev.key.key == SDLK_KP_ENTER)        b = 0x0D;
                else if (ev.key.key == SDLK_BACKSPACE)  b = 0x08;
                else if (ev.key.key == SDLK_TAB)        b = 0x09;
                else if (ev.key.mod & SDL_KMOD_CTRL) {
                    /* Ctrl+letter → 0x01..0x1A. SDLK_A..SDLK_Z map
                     * directly to ASCII 'a'..'z' (lowercase). Mask
                     * down to 1..26 for control codes. */
                    int k = ev.key.key;
                    if (k >= SDLK_A && k <= SDLK_Z) b = (uint8_t)(k - SDLK_A + 1);
                    else have_byte = 0;
                } else have_byte = 0;
                if (have_byte) net_send(&b, 1);
            }
            else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                /* Printable text — UTF-8 string. For our 7-bit ASCII
                 * world, just forward each byte that fits in 0x20..0x7F.
                 * Non-ASCII bytes are dropped (the user's CP/M apps
                 * don't expect them). */
                const char *s = ev.text.text;
                while (*s) {
                    uint8_t b = (uint8_t)*s++;
                    if (b >= 0x20 && b < 0x7F) net_send(&b, 1);
                }
            }
        }

        net_tick();
        update_title(win);

        tube_begin_frame();
        tek4010_draw(NULL, NULL, first);
        tube_end_frame();
        first = 0;

        SDL_SetRenderDrawColor(ren, BG_R, BG_G, BG_B, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex_perm, NULL, NULL);
        SDL_RenderTexture(ren, tex_temp, NULL, NULL);
        SDL_RenderPresent(ren);
    }

    if (net_sock != INVALID_SOCKET) closesocket(net_sock);
    if (want_connect) WSACleanup();

    SDL_DestroyTexture(tex_perm);
    SDL_DestroyTexture(tex_temp);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("tek-display: closed cleanly.\n");
    return 0;
}
