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
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "tube.h"

#define TEK_W   1024

/* Storage-tube canvas height. Default 780 is the period-correct 4:3
 * Tek 4010 CRT; --TEK1024 / --square switch to the full 1024x1024 1:1
 * addressable square (revealing the normally-off-tube top band).
 *
 * TEK_H is #defined to the g_tek_h *variable*, not a constant: every
 * geometry macro below (WIN_LOGICAL_H, HUD_TOP, the HUD_*_Y controls)
 * and the texture sizes are written as (TEK_H + ...), so they all
 * follow g_tek_h automatically as runtime expressions. tube.c needs no
 * change at all — it sizes its buffers from the textures we hand it
 * and clips out-of-range plots. g_tek_h is set once during arg parsing,
 * before any of these macros are used (first use is window creation). */
#define TEK_H_DEFAULT  780
#define TEK_H_SQUARE   1024
static int g_tek_h = TEK_H_DEFAULT;
#define TEK_H          g_tek_h

/* Control strip (HUD) below the plot area.
 *
 * Lives in the same SDL logical-presentation coordinate space as the
 * plot, so it scales proportionally with the window: dragging the
 * window from 600px to 2000px wide stretches plot and strip together.
 * Storage-tube textures stay sized to TEK_W x TEK_H (the Tek decoder's
 * coordinate math is untouched); we just render them into the top
 * portion of the window and draw the control strip directly underneath
 * with SDL3 renderer primitives. The fade/erase machinery never
 * touches this region, so there's zero interference.
 *
 * Three controls, hit-tested in HUD-local coords on every mouse-down:
 *   - Power switch (rocker, ON/OFF). Click OFF closes the window.
 *   - Intensity thumbwheel. Top half = +5, bottom = -5, range 5..100.
 *   - [HARDCOPY] button. Captures the storage-tube area to a
 *     timestamped BMP next to the exe.
 *
 * Status messages from the Hardcopy action surface inline in the strip
 * (right of the button) for ~5 s — works regardless of how the program
 * was launched (no console required for the user to see them).
 */
#define HUD_GAP             8     /* blank rows between plot and divider */
#define HUD_H               60
#define WIN_LOGICAL_H       (TEK_H + HUD_GAP + HUD_H)

#define HUD_TOP             (TEK_H + HUD_GAP)   /* y of divider line */

#define HUD_POW_X           20
#define HUD_POW_Y           (HUD_TOP + 10)
#define HUD_POW_W           140
#define HUD_POW_H           40

#define HUD_WHEEL_X         200
#define HUD_WHEEL_Y         (HUD_TOP + 5)
#define HUD_WHEEL_W         44
#define HUD_WHEEL_H         50

#define HUD_HC_X            420
#define HUD_HC_Y            (HUD_TOP + 10)
#define HUD_HC_W            160
#define HUD_HC_H            40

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
    int n = select(PLAT_NFDS(net_sock), NULL, &wr, &ex, &tv);
    if (n <= 0) return;
    if (FD_ISSET(net_sock, &ex)) { net_warn_unreach(); net_close(); return; }
    if (FD_ISSET(net_sock, &wr)) {
        int sockerr = 0;
        socklen_t len = sizeof sockerr;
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

/* ---- Serial transport (host COM port <-> a physical machine) ------
 * Same role as the TCP client, for wiring tek-display to a real IMSAI /
 * Z80 over RS-232: the machine's serial port streams the Tek escape
 * stream in, keystrokes + GIN reports go back out. Reuses net_state
 * (CONNECTED = port open, DISCONNECTED = retry every 1 s). */
static int    ser_mode   = 0;                  /* 1 once --serial given */
static char   ser_name[64] = "";               /* "COM3" - for messages */
static char   ser_path[80] = "";               /* "\\.\COM3" - CreateFile */
static DWORD  ser_baud   = 9600;

#ifdef _WIN32
static HANDLE ser_handle = INVALID_HANDLE_VALUE;

static void ser_close(void) {
    if (ser_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(ser_handle);
        ser_handle = INVALID_HANDLE_VALUE;
    }
    net_state = NET_DISCONNECTED;
}

/* Open the COM port 8N1 at ser_baud with non-blocking reads. On failure,
 * warn once and stay DISCONNECTED so net_tick retries - tek-display and
 * the machine can be started in either order. */
static void ser_open(void) {
    ser_handle = CreateFileA(ser_path, GENERIC_READ | GENERIC_WRITE,
                             0, NULL, OPEN_EXISTING, 0, NULL);
    if (ser_handle == INVALID_HANDLE_VALUE) {
        if (!net_warned_unreach) {
            fprintf(stderr, "tek-display: cannot open %s (will retry)\n",
                    ser_name);
            net_warned_unreach = 1;
        }
        net_state = NET_DISCONNECTED;
        return;
    }
    DCB dcb;
    memset(&dcb, 0, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    GetCommState(ser_handle, &dcb);
    dcb.BaudRate        = ser_baud;
    dcb.ByteSize        = 8;
    dcb.Parity          = NOPARITY;
    dcb.StopBits        = ONESTOPBIT;
    dcb.fBinary         = TRUE;
    dcb.fParity         = FALSE;
    dcb.fOutxCtsFlow    = FALSE;        /* no hardware/software handshake */
    dcb.fOutxDsrFlow    = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fDtrControl     = DTR_CONTROL_ENABLE;   /* assert DTR/RTS - some  */
    dcb.fRtsControl     = RTS_CONTROL_ENABLE;   /* adapters need it       */
    dcb.fInX            = FALSE;
    dcb.fOutX           = FALSE;
    if (!SetCommState(ser_handle, &dcb)) {
        fprintf(stderr, "tek-display: SetCommState(%s) failed %lu\n",
                ser_name, (unsigned long)GetLastError());
        ser_close();
        return;
    }
    COMMTIMEOUTS to;
    memset(&to, 0, sizeof to);
    to.ReadIntervalTimeout        = MAXDWORD;   /* return at once with    */
    to.ReadTotalTimeoutMultiplier = 0;          /* whatever is buffered   */
    to.ReadTotalTimeoutConstant   = 0;
    SetCommTimeouts(ser_handle, &to);
    PurgeComm(ser_handle, PURGE_RXCLEAR | PURGE_TXCLEAR);
    net_state = NET_CONNECTED;
    net_warned_unreach = 0;
    fprintf(stderr, "tek-display: opened %s @ %lu baud 8N1\n",
            ser_name, (unsigned long)ser_baud);
}

static int ser_send(const uint8_t *data, size_t n) {
    if (ser_handle == INVALID_HANDLE_VALUE) return -1;
    DWORD wrote = 0;
    if (!WriteFile(ser_handle, data, (DWORD)n, &wrote, NULL)) {
        fprintf(stderr, "tek-display: serial write error %lu, closing\n",
                (unsigned long)GetLastError());
        ser_close();
        return -1;
    }
    return 0;
}

/* Drain available bytes from the port into the decoder (non-blocking). */
static void ser_drain(void) {
    uint8_t buf[4096];
    DWORD n;
    for (;;) {
        if (!ReadFile(ser_handle, buf, (DWORD)sizeof buf, &n, NULL)) {
            fprintf(stderr, "tek-display: serial read error %lu, closing\n",
                    (unsigned long)GetLastError());
            ser_close();
            return;
        }
        if (n == 0) return;
        tube_push_input(buf, (size_t)n);
        if (n < sizeof buf) return;
    }
}
#else
/* Linux: host serial ports come in LINUX_PORT.md phase 3 (hostserial.h);
 * --serial is refused in parse_serial until then. */
static void ser_close(void) { net_state = NET_DISCONNECTED; }
static void ser_open(void)  { net_state = NET_DISCONNECTED; }
static int  ser_send(const uint8_t *data, size_t n) { (void)data; (void)n; return -1; }
static void ser_drain(void) { }
#endif

/* Send n bytes over the socket if we're connected. Best-effort:
 * non-blocking send, partial sends just drop the remainder. The
 * keystroke channel is low-volume (one byte per typed character),
 * so a partial send on a healthy localhost connection is essentially
 * impossible. Returns 0 on success, -1 if not connected or send
 * failed (which closes the socket). */
static int net_send(const uint8_t *data, size_t n) {
    if (ser_mode) return ser_send(data, n);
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

    if (ser_mode) {
        if (net_state == NET_CONNECTED) ser_drain();
        else if (now - net_last_attempt >= 1000) {
            net_last_attempt = now;
            ser_open();
        }
        return;
    }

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

/* Parse "COM3" or "COM3:19200" into ser_name/ser_path/ser_baud. */
static int parse_serial(const char *spec) {
#ifndef _WIN32
    fprintf(stderr, "tek-display: --serial is not on Linux yet\n");
    return -1;
#endif
    const char *colon = strchr(spec, ':');
    size_t nl = colon ? (size_t)(colon - spec) : strlen(spec);
    if (nl == 0 || nl >= sizeof ser_name) return -1;
    memcpy(ser_name, spec, nl);
    ser_name[nl] = 0;
    if (colon) {
        char *end;
        long b = strtol(colon + 1, &end, 10);
        if (*end != 0 || b <= 0 || b > 4000000) return -1;
        ser_baud = (DWORD)b;
    }
    /* The \\.\COMx form is required for COM10+ (plain "COMx" caps at 9). */
    snprintf(ser_path, sizeof ser_path, "\\\\.\\%s", ser_name);
    return 0;
}

/* ---- Window title management ---------------------------------- */

static void update_title(SDL_Window *win) {
    static net_state_t last = (net_state_t)-1;
    if (last == net_state) return;
    last = net_state;
    char buf[160];
    if (ser_mode) {
        if (net_state == NET_CONNECTED)
            snprintf(buf, sizeof buf, "Tek 4010 - %s @ %lu 8N1",
                     ser_name, (unsigned long)ser_baud);
        else
            snprintf(buf, sizeof buf, "Tek 4010 - opening %s...", ser_name);
        SDL_SetWindowTitle(win, buf);
        return;
    }
    switch (net_state) {
    case NET_OFF:          snprintf(buf, sizeof buf, "Tek 4010 - offline (use --connect, --serial or --input)"); break;
    case NET_DISCONNECTED: snprintf(buf, sizeof buf, "Tek 4010 - waiting for %s:%u", net_host, (unsigned)net_port); break;
    case NET_CONNECTING:   snprintf(buf, sizeof buf, "Tek 4010 - connecting to %s:%u", net_host, (unsigned)net_port); break;
    case NET_CONNECTED:    snprintf(buf, sizeof buf, "Tek 4010 - connected to %s:%u", net_host, (unsigned)net_port); break;
    }
    SDL_SetWindowTitle(win, buf);
}

/* ---- HUD: control strip below the plot --------------------------- */

extern const uint8_t font_8x16[128][16];

static char  g_hud_status[80] = "";
static DWORD g_hud_status_until = 0;
static int   g_hardcopy_pending = 0;

/* When non-empty, the next hardcopy is an external screenshot request
 * and is saved to this path instead of a timestamped file. */
static char  g_capture_path[MAX_PATH] = "";

/* Directory of this exe, no trailing separator. 1 on success. */
static int exe_dir(char *buf, size_t buflen) {
    char exepath[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exepath, sizeof exepath);
    if (n == 0 || n >= sizeof exepath) return 0;
    char *sep = strrchr(exepath, '\\');
    if (!sep) sep = strrchr(exepath, '/');
    int dirlen = sep ? (int)(sep - exepath) : 0;
    if ((size_t)dirlen >= buflen) return 0;
    memcpy(buf, exepath, (size_t)dirlen);
    buf[dirlen] = '\0';
    return 1;
}

/* External screenshot trigger: a requester (the tek_screenshot MCP
 * tool, or any script) drops an empty "tek-shot.req" next to the exe.
 * We arm a hardcopy to the fixed "tek-shot.bmp" and, once saved, touch
 * "tek-shot.ok" so the requester knows the BMP is complete. Polled a
 * few times a second from the main loop. */
static void poll_capture_request(void) {
    char dir[MAX_PATH];
    if (!exe_dir(dir, sizeof dir)) return;
    char req[MAX_PATH + 32];
    snprintf(req, sizeof req, "%s" PLAT_SEP_S "tek-shot.req", dir);
    if (GetFileAttributesA(req) == INVALID_FILE_ATTRIBUTES) return;
    DeleteFileA(req);                       /* consume the request */
    char okf[MAX_PATH + 32];
    snprintf(okf, sizeof okf, "%s" PLAT_SEP_S "tek-shot.ok", dir);
    DeleteFileA(okf);                       /* clear any stale marker */
    snprintf(g_capture_path, sizeof g_capture_path, "%s" PLAT_SEP_S "tek-shot.bmp", dir);
    g_hardcopy_pending = 1;                 /* render loop does the save */
}

static void hud_set_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_hud_status, sizeof g_hud_status, fmt, ap);
    va_end(ap);
    g_hud_status_until = GetTickCount() + 5000;
}

/* --- GIN (Tektronix graphic input) --------------------------------
 * The decoder enters GIN on ESC SUB (sets isGinMode=1, mode=60). We
 * drive the rest from the SDL side: a crosshair overlay follows the
 * mouse, and a click reports the position back to the host, which reads
 * it off SIO-2 channel B. Left click = a corner (key char ' '), right
 * click = reset (key 'R'). One click ends GIN, exactly like striking a
 * key on a real 4010. */
extern int mode;            /* decoder mode; 60 = GIN/crosshair */
extern int isGinMode;       /* set to 1 by the decoder's ginMode() */

static float g_mouse_lx = 0.f, g_mouse_ly = 0.f;  /* last mouse pos, logical */

/* Report a GIN strike at logical (lx,ly): key char + 4 packed coordinate
 * bytes + CR, over the socket. Byte order matches the decoder's
 * sendCoordinates(): Xhi, Xlo, Yhi, Ylo. The Tek origin is bottom-left,
 * so screen Y is flipped. Then leave GIN so subsequent host bytes parse
 * as normal graphics again. */
static void gin_report(uint8_t key, float lx, float ly) {
    int tx = (int)(lx + 0.5f);
    int ty = (TEK_H - 1) - (int)(ly + 0.5f);
    if (tx < 0) tx = 0; else if (tx > 1023) tx = 1023;
    if (ty < 0) ty = 0; else if (ty > 1023) ty = 1023;
    uint8_t rep[6] = {
        key,
        (uint8_t)(0x20 + (tx >> 5)), (uint8_t)(0x20 + (tx & 31)),
        (uint8_t)(0x20 + (ty >> 5)), (uint8_t)(0x20 + (ty & 31)),
        0x0D,
    };
    net_send(rep, sizeof rep);
    isGinMode = 0;              /* one strike ends GIN */
    mode = 0;
}

/* Render an 8x16 ASCII glyph string at integer logical coords with a
 * given pixel scale. SDL_RenderFillRect each lit pixel — fine for the
 * dozen-glyph order we have on the HUD per frame. Caller sets the draw
 * colour first. */
static void hud_draw_text(SDL_Renderer *ren, int x, int y,
                          const char *s, int scale) {
    SDL_FRect r;
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        if (c >= 128) c = '?';
        const uint8_t *g = font_8x16[c];
        for (int row = 0; row < 16; row++) {
            uint8_t bits = g[row];
            if (!bits) continue;
            for (int col = 0; col < 8; col++) {
                if (!(bits & (0x80u >> col))) continue;
                r.x = (float)(x + col * scale);
                r.y = (float)(y + row * scale);
                r.w = (float)scale;
                r.h = (float)scale;
                SDL_RenderFillRect(ren, &r);
            }
        }
        x += 8 * scale;
    }
}

static void hud_render(SDL_Renderer *ren) {
    /* Bezel background — very dark green, matching the storage-tube
     * BLACK_INTENSITY flood gun a touch dimmer. The HUD_GAP rows above
     * the divider stay at SDL_RenderClear's BG color (the flood-gun
     * green), so the seam reads as a continuation of the storage tube
     * with a few rows of breathing room before the trim line. */
    SDL_FRect bg = { 0.f, (float)HUD_TOP + 1.f,
                     (float)TEK_W, (float)HUD_H };
    SDL_SetRenderDrawColor(ren, 0, 18, 0, 255);
    SDL_RenderFillRect(ren, &bg);

    /* Hairline divider between plot and strip. */
    SDL_SetRenderDrawColor(ren, 0, 70, 0, 255);
    SDL_RenderLine(ren, 0.f, (float)HUD_TOP, (float)TEK_W, (float)HUD_TOP);

    /* --- Power switch (rocker) -------------------------------- */
    SDL_FRect pow_r = { HUD_POW_X, (float)HUD_POW_Y, HUD_POW_W, HUD_POW_H };
    /* ON half (left) — currently active, brighter background. */
    SDL_FRect pow_on  = { HUD_POW_X+1, (float)(HUD_POW_Y+1),
                          HUD_POW_W/2 - 1, HUD_POW_H - 2 };
    SDL_FRect pow_off = { HUD_POW_X + HUD_POW_W/2, (float)(HUD_POW_Y+1),
                          HUD_POW_W/2 - 1, HUD_POW_H - 2 };
    SDL_SetRenderDrawColor(ren, 0, 70, 0, 255);
    SDL_RenderFillRect(ren, &pow_on);
    SDL_SetRenderDrawColor(ren, 0, 30, 0, 255);
    SDL_RenderFillRect(ren, &pow_off);
    SDL_SetRenderDrawColor(ren, 0, 110, 0, 255);
    SDL_RenderRect(ren, &pow_r);
    SDL_RenderLine(ren,
        (float)(HUD_POW_X + HUD_POW_W/2), (float)HUD_POW_Y,
        (float)(HUD_POW_X + HUD_POW_W/2),
        (float)(HUD_POW_Y + HUD_POW_H));
    /* "ON" 32px wide @ scale 2, half-width 70 → x offset (70-32)/2=19;
     * "OFF" 48px wide @ scale 2 → x offset (70-48)/2=11.
     * Both 32 tall in a 40-tall control → y offset (40-32)/2=4. */
    SDL_SetRenderDrawColor(ren, 30, 200, 30, 255);
    hud_draw_text(ren, HUD_POW_X + 19,                HUD_POW_Y + 4, "ON",  2);
    SDL_SetRenderDrawColor(ren, 80, 130, 80, 255);
    hud_draw_text(ren, HUD_POW_X + HUD_POW_W/2 + 11,  HUD_POW_Y + 4, "OFF", 2);

    /* --- Intensity thumbwheel --------------------------------- */
    SDL_FRect wh = { HUD_WHEEL_X, (float)HUD_WHEEL_Y, HUD_WHEEL_W, HUD_WHEEL_H };
    SDL_SetRenderDrawColor(ren, 0, 40, 0, 255);
    SDL_RenderFillRect(ren, &wh);
    SDL_SetRenderDrawColor(ren, 0, 110, 0, 255);
    SDL_RenderRect(ren, &wh);
    /* Horizontal ribs to suggest a knurled wheel. */
    SDL_SetRenderDrawColor(ren, 0, 80, 0, 255);
    for (int yy = 4; yy < HUD_WHEEL_H - 1; yy += 4) {
        SDL_RenderLine(ren,
            (float)(HUD_WHEEL_X + 2),                (float)(HUD_WHEEL_Y + yy),
            (float)(HUD_WHEEL_X + HUD_WHEEL_W - 3),  (float)(HUD_WHEEL_Y + yy));
    }
    /* Center divider — separates click halves visually. */
    SDL_SetRenderDrawColor(ren, 80, 200, 80, 255);
    SDL_RenderLine(ren,
        (float)HUD_WHEEL_X,                  (float)(HUD_WHEEL_Y + HUD_WHEEL_H/2),
        (float)(HUD_WHEEL_X + HUD_WHEEL_W),  (float)(HUD_WHEEL_Y + HUD_WHEEL_H/2));
    /* +/- labels in the two halves. Scale 1 (8x16) since each wheel
     * half is only HUD_WHEEL_H/2 = 25 tall; scale 2 (32 tall) would
     * overflow the half. Centered: x = (44-8)/2 = 18 from wheel left,
     * y = (25-16)/2 = 4 from each half's top. */
    SDL_SetRenderDrawColor(ren, 30, 200, 30, 255);
    hud_draw_text(ren, HUD_WHEEL_X + 18, HUD_WHEEL_Y + 4,                "+", 1);
    hud_draw_text(ren, HUD_WHEEL_X + 18, HUD_WHEEL_Y + HUD_WHEEL_H/2 + 4,"-", 1);

    /* INTENSITY readout next to the wheel. */
    char ilabel[24];
    snprintf(ilabel, sizeof ilabel, "INTENSITY %3d", user_intensity);
    SDL_SetRenderDrawColor(ren, 30, 200, 30, 255);
    hud_draw_text(ren, HUD_WHEEL_X + HUD_WHEEL_W + 12,
                  HUD_WHEEL_Y + (HUD_WHEEL_H - 16)/2, ilabel, 1);

    /* --- HARDCOPY button -------------------------------------- */
    SDL_FRect hc = { HUD_HC_X, (float)HUD_HC_Y, HUD_HC_W, HUD_HC_H };
    SDL_SetRenderDrawColor(ren, 0, 50, 0, 255);
    SDL_RenderFillRect(ren, &hc);
    SDL_SetRenderDrawColor(ren, 0, 110, 0, 255);
    SDL_RenderRect(ren, &hc);
    SDL_SetRenderDrawColor(ren, 30, 200, 30, 255);
    /* "HARDCOPY" 128px wide @ scale 2 in 160-wide button → x offset 16.
     * 32 tall in 40-tall button → y offset 4. */
    hud_draw_text(ren, HUD_HC_X + 16, HUD_HC_Y + 4, "HARDCOPY", 2);

    /* --- Status line (right of the button) ------------------- */
    if (g_hud_status[0] && GetTickCount() < g_hud_status_until) {
        SDL_SetRenderDrawColor(ren, 30, 200, 30, 255);
        /* Scale-1 text 16 tall in 40-tall area → y offset 12. */
        hud_draw_text(ren, HUD_HC_X + HUD_HC_W + 16,
                      HUD_HC_Y + 12, g_hud_status, 1);
    }
}

/* Capture the storage-tube area to a timestamped BMP next to the exe.
 * Always saves at the active canvas resolution (1024x780, or 1024x1024
 * in --TEK1024/--square mode) regardless of the current window size —
 * by rendering the storage textures into an offscreen target of that
 * size and reading pixels from it. The naive
 * approach (SDL_RenderReadPixels on the backbuffer with a 1024x780
 * rect) would only capture the upper-left fragment when the user has
 * resized the window larger, since the rect is in physical window
 * pixels and the storage tube is now scaled to a bigger region. */
static void hud_save_hardcopy(SDL_Renderer *ren,
                              SDL_Texture *perm,
                              SDL_Texture *temp) {
    SDL_Texture *cap = SDL_CreateTexture(ren,
        SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, TEK_W, TEK_H);
    if (!cap) {
        hud_set_status("create target failed: %s", SDL_GetError());
        return;
    }

    SDL_Texture *prev_target = SDL_GetRenderTarget(ren);
    if (!SDL_SetRenderTarget(ren, cap)) {
        hud_set_status("set target failed: %s", SDL_GetError());
        SDL_DestroyTexture(cap);
        return;
    }

    /* Re-render the storage tube into the offscreen target at full
     * canonical size. tex_perm and tex_temp are themselves TEK_W x
     * TEK_H, so NULL src/dst lets SDL composite them 1:1. */
    SDL_SetRenderDrawColor(ren, BG_R, BG_G, BG_B, 255);
    SDL_RenderClear(ren);
    SDL_RenderTexture(ren, perm, NULL, NULL);
    SDL_RenderTexture(ren, temp, NULL, NULL);

    SDL_Surface *surf = SDL_RenderReadPixels(ren, NULL);

    SDL_SetRenderTarget(ren, prev_target);
    SDL_DestroyTexture(cap);

    if (!surf) {
        hud_set_status("read failed: %s", SDL_GetError());
        return;
    }

    char dir[MAX_PATH];
    if (!exe_dir(dir, sizeof dir)) {
        hud_set_status("path lookup failed");
        SDL_DestroySurface(surf);
        return;
    }

    int is_capture = (g_capture_path[0] != '\0');
    char path[MAX_PATH + 64];
    if (is_capture) {
        /* external screenshot request: the agreed capture path */
        snprintf(path, sizeof path, "%s", g_capture_path);
    } else {
        /* interactive HARDCOPY button: timestamped file next to the exe */
        SYSTEMTIME st;
        GetLocalTime(&st);
        snprintf(path, sizeof path,
            "%s" PLAT_SEP_S "tek-cap-%04d%02d%02d-%02d%02d%02d.bmp",
            dir, st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond);
    }

    if (SDL_SaveBMP(surf, path)) {
        const char *fname = strrchr(path, PLAT_SEP);
        hud_set_status("SAVED %s", fname ? fname + 1 : path);
        fprintf(stderr, "tek-display: hardcopy saved to %s\n", path);
        if (is_capture) {
            /* touch the done-marker so the requester reads a complete BMP */
            char okf[MAX_PATH + 32];
            snprintf(okf, sizeof okf, "%s" PLAT_SEP_S "tek-shot.ok", dir);
            FILE *f = fopen(okf, "wb");
            if (f) fclose(f);
        }
    } else {
        hud_set_status("save failed: %s", SDL_GetError());
    }
    if (is_capture) g_capture_path[0] = '\0';
    SDL_DestroySurface(surf);
}

/* Mouse-down dispatch. wx/wy are window pixels; convert to logical and
 * test the three rects. Returns:
 *    0 — not a HUD click, caller should ignore
 *    1 — handled, no further action
 *   -1 — handled, request quit (Power OFF). */
static int hud_handle_click(SDL_Renderer *ren, float wx, float wy) {
    float lx = 0, ly = 0;
    SDL_RenderCoordinatesFromWindow(ren, wx, wy, &lx, &ly);

    /* Power switch — split into ON / OFF halves. */
    if (lx >= HUD_POW_X && lx < HUD_POW_X + HUD_POW_W &&
        ly >= HUD_POW_Y && ly < HUD_POW_Y + HUD_POW_H) {
        if (lx >= HUD_POW_X + HUD_POW_W/2) return -1;   /* OFF half */
        return 1;                                       /* ON half no-op */
    }

    /* Thumbwheel — drives user_intensity (HUD knob, range 5..100,
     * default 50 = today's visual baseline). The escape-stream-driven
     * `intensity` global is left alone so historic plot files that
     * embed intensity escapes keep their own semantics. */
    if (lx >= HUD_WHEEL_X && lx < HUD_WHEEL_X + HUD_WHEEL_W &&
        ly >= HUD_WHEEL_Y && ly < HUD_WHEEL_Y + HUD_WHEEL_H) {
        if (ly < HUD_WHEEL_Y + HUD_WHEEL_H/2) {
            user_intensity += 5;
            if (user_intensity > 100) user_intensity = 100;
        } else {
            user_intensity -= 5;
            if (user_intensity < 5) user_intensity = 5;
        }
        return 1;
    }

    /* Hardcopy — defer the actual save to the render loop, since it
     * needs to run between plot-texture render and HUD render so the
     * captured frame is plot-only. */
    if (lx >= HUD_HC_X && lx < HUD_HC_X + HUD_HC_W &&
        ly >= HUD_HC_Y && ly < HUD_HC_Y + HUD_HC_H) {
        g_hardcopy_pending = 1;
        return 1;
    }
    return 0;
}

/* ---- Usage / argv parsing ------------------------------------ */

static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s [--connect [HOST:]PORT | --serial COMx[:BAUD] | --input FILE] [options]\n"
        "  --connect TARGET   Connect to cpmemu's tcp-listen serial\n"
        "                     backend. TARGET is HOST:PORT or just\n"
        "                     PORT (HOST defaults to 127.0.0.1).\n"
        "                     Default if --connect given without an\n"
        "                     argument: 127.0.0.1:%d.\n"
        "  --serial COMx[:BAUD]  Talk to a physical machine over a host\n"
        "                     serial port (e.g. a real IMSAI/Z80). 8N1,\n"
        "                     no flow control; BAUD default 9600. The\n"
        "                     port is (re)opened until present, so order\n"
        "                     of startup doesn't matter. For wires above\n"
        "                     ~19200 add --baud 0 so the decoder keeps up.\n"
        "  --input FILE       Offline mode: feed FILE (a .plt or raw\n"
        "                     escape stream) to the decoder. Mutually\n"
        "                     exclusive with --connect / --serial.\n"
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
        "  --TEK1024, --square  Full 1024x1024 1:1 square canvas\n"
        "                     instead of the default 4:3 storage-tube\n"
        "                     CRT (1024x780). Reveals the normally-off-\n"
        "                     tube top band; square 1:1 pixels.\n"
        "  --TEK780           Force the default 4:3 canvas (1024x780).\n"
        "  --user-intensity N Pre-set the HUD intensity wheel (5..100,\n"
        "                     default 50). Equivalent to opening the\n"
        "                     program and clicking the wheel up to N\n"
        "                     before the first byte plots. Useful for\n"
        "                     dim historical .plt files without editing\n"
        "                     them.\n"
        "  -h, --help         This help.\n",
        prog, DEFAULT_PORT);
}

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

int main(int argc, char *argv[]) {
    try_attach_parent_console();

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
        } else if (strcmp(argv[i], "--serial") == 0 && i + 1 < argc) {
            if (parse_serial(argv[++i]) != 0) {
                fprintf(stderr, "bad --serial port: %s "
                        "(expected COMx or COMx:BAUD)\n", argv[i]);
                return 2;
            }
            ser_mode = 1;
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
        } else if (strcmp(argv[i], "--user-intensity") == 0 && i + 1 < argc) {
            char *end;
            long v = strtol(argv[++i], &end, 10);
            if (*end != 0 || v < 5 || v > 100) {
                fprintf(stderr, "bad --user-intensity value: %s "
                        "(expected 5..100)\n", argv[i]);
                return 2;
            }
            user_intensity = (int)v;
        } else if (strcmp(argv[i], "--TEK1024") == 0 ||
                   strcmp(argv[i], "--square") == 0) {
            g_tek_h = TEK_H_SQUARE;
        } else if (strcmp(argv[i], "--TEK780") == 0) {
            g_tek_h = TEK_H_DEFAULT;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]); return 0;
        } else {
            fprintf(stderr, "unknown arg: %s\n", argv[i]);
            usage(argv[0]); return 2;
        }
    }
    if ((int)(input_path != NULL) + want_connect + ser_mode > 1) {
        fprintf(stderr, "--connect, --serial and --input are mutually "
                "exclusive\n");
        return 2;
    }
    if (input_path && tube_load_input_file(input_path) != 0) return 1;
    if (want_connect || ser_mode) net_state = NET_DISCONNECTED;

    /* Active canvas size. tube.c sizes its own buffers from the
     * textures created below; windowHeight drives alpha-mode text home,
     * so it must track the chosen height (780 or 1024). */
    windowWidth  = TEK_W;
    windowHeight = TEK_H;
    fprintf(stderr, "tek-display: canvas %dx%d %s\n", TEK_W, g_tek_h,
            (g_tek_h == TEK_H_SQUARE) ? "(square 1:1)" : "(4:3 CRT)");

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
        "Tek 4010", TEK_W, WIN_LOGICAL_H, SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); SDL_Quit(); return 1; }
    /* Stop the user from squishing the window so small the HUD becomes
     * unreadable. Half the default in each dimension is plenty. */
    SDL_SetWindowMinimumSize(win, TEK_W / 2, WIN_LOGICAL_H / 2);
    /* Lock the aspect ratio so resizing keeps plot:HUD proportions
     * intact — no letterbox bars on either axis. min == max pins it. */
    float win_aspect = (float)TEK_W / (float)WIN_LOGICAL_H;
    SDL_SetWindowAspectRatio(win, win_aspect, win_aspect);

    /* Reopen at the size and place the window last had: one place per
     * port (or serial line, or file playback), square canvas apart. */
    static winpos_t wp;
    char wpkey[32];
    if (ser_mode)        snprintf(wpkey, sizeof wpkey, "%s", ser_name);
    else if (input_path) snprintf(wpkey, sizeof wpkey, "file");
    else                 snprintf(wpkey, sizeof wpkey, "%u", (unsigned)net_port);
    if (g_tek_h == TEK_H_SQUARE) strncat(wpkey, "-square", sizeof wpkey - strlen(wpkey) - 1);
    winpos_open(&wp, "tek-display", wpkey, 0);
    winpos_apply(&wp, win);

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); SDL_DestroyWindow(win); SDL_Quit(); return 1; }
    SDL_SetRenderVSync(ren, 1);
    SDL_SetRenderLogicalPresentation(
        ren, TEK_W, WIN_LOGICAL_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);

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

    if (ser_mode) {
        printf("tek-display: serial mode, %s @ %lu baud 8N1\n",
               ser_name, (unsigned long)ser_baud);
    } else if (want_connect) {
        printf("tek-display: TCP client mode, target %s:%u\n",
               net_host, (unsigned)net_port);
    } else if (input_path) {
        printf("tek-display: offline mode, --input %s\n", input_path);
    } else {
        printf("tek-display: idle (use --connect, --serial or --input)\n");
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
    int capframe = 0;
    Uint64 swallow_until = 0;    /* eat mouse clicks until this tick: set on
                                  * FOCUS_GAINED so the window-activating
                                  * click (which can land a frame or two
                                  * later - e.g. a title-bar click) isn't
                                  * taken as a GIN corner / HUD press */
    while (running) {
        if ((++capframe % 10) == 0) poll_capture_request();
        SDL_Event ev;
        winpos_tick(&wp);
        while (SDL_PollEvent(&ev)) {
            winpos_event(&wp, &ev);
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                swallow_until = SDL_GetTicks() + 250;
            }
            else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                /* Track the mouse in logical coords for the GIN crosshair. */
                SDL_RenderCoordinatesFromWindow(ren, ev.motion.x, ev.motion.y,
                                                &g_mouse_lx, &g_mouse_ly);
            }
            else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (SDL_GetTicks() < swallow_until) { swallow_until = 0; continue; }
                float lx, ly;
                SDL_RenderCoordinatesFromWindow(ren, ev.button.x, ev.button.y,
                                                &lx, &ly);
                if (isGinMode && ly < (float)TEK_H) {
                    /* GIN strike: report the crosshair position (left = a
                     * corner, right = reset). */
                    uint8_t key = (ev.button.button == SDL_BUTTON_RIGHT)
                                  ? 'R' : ' ';
                    gin_report(key, lx, ly);
                }
                else if (ev.button.button == SDL_BUTTON_LEFT) {
                    int rc = hud_handle_click(ren, ev.button.x, ev.button.y);
                    if (rc == -1) running = 0;
                    /* HUD click swallowed regardless of rc; plot-area left
                     * clicks outside GIN fall through harmlessly (rc == 0). */
                }
            }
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
                /* Suppressed during GIN: a raw special-key byte would
                 * corrupt the 6-byte report stream the host is reading. */
                if (have_byte && !isGinMode) net_send(&b, 1);
            }
            else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                const char *s = ev.text.text;
                if (isGinMode) {
                    /* A typed key during GIN reports key + crosshair pos,
                     * exactly like striking a key on a real 4010 — so e.g.
                     * 'X' can mean "exit" to the host program. */
                    if (*s) gin_report((uint8_t)*s, g_mouse_lx, g_mouse_ly);
                } else {
                    /* Printable text -> forward each 0x20..0x7E byte. */
                    while (*s) {
                        uint8_t b = (uint8_t)*s++;
                        if (b >= 0x20 && b < 0x7F) net_send(&b, 1);
                    }
                }
            }
        }

        net_tick();
        update_title(win);

        tube_begin_frame();
        {
            int gin_was = isGinMode;
            tek4010_draw(NULL, NULL, first);
            /* Just entered GIN (crosshair) mode? Discard any mouse clicks
             * queued before now (focus/title-bar clicks, accidental clicks
             * during the render) so a stale one isn't taken as corner 1. */
            if (isGinMode && !gin_was) {
                SDL_FlushEvent(SDL_EVENT_MOUSE_BUTTON_DOWN);
                SDL_FlushEvent(SDL_EVENT_MOUSE_BUTTON_UP);
            }
        }
        tube_end_frame();
        first = 0;

        SDL_SetRenderDrawColor(ren, BG_R, BG_G, BG_B, 255);
        SDL_RenderClear(ren);
        /* Storage textures cover the top TEK_H rows only, leaving the
         * HUD strip below untouched. Without an explicit dst rect SDL3
         * would stretch them to the full WIN_LOGICAL_H. */
        SDL_FRect plot_dst = { 0.f, 0.f, (float)TEK_W, (float)TEK_H };
        SDL_RenderTexture(ren, tex_perm, NULL, &plot_dst);
        SDL_RenderTexture(ren, tex_temp, NULL, &plot_dst);

        /* Hardcopy capture point: between plot render and HUD render so
         * the saved BMP is plot-only (no controls on it). */
        if (g_hardcopy_pending) {
            hud_save_hardcopy(ren, tex_perm, tex_temp);
            g_hardcopy_pending = 0;
        }

        /* GIN crosshair overlay — live (not stored in the tube), follows
         * the mouse so the user can aim a zoom-box corner. */
        if (isGinMode && g_mouse_ly < (float)TEK_H) {
            SDL_SetRenderDrawColor(ren, 40, 255, 40, 255);
            SDL_RenderLine(ren, 0.f, g_mouse_ly, (float)TEK_W, g_mouse_ly);
            SDL_RenderLine(ren, g_mouse_lx, 0.f, g_mouse_lx, (float)TEK_H);
        }

        hud_render(ren);
        SDL_RenderPresent(ren);
    }

    if (net_sock != INVALID_SOCKET) closesocket(net_sock);
    if (ser_mode) ser_close();
    if (want_connect) WSACleanup();

    SDL_DestroyTexture(tex_perm);
    SDL_DestroyTexture(tex_temp);
    SDL_DestroyRenderer(ren);
    winpos_close(&wp);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("tek-display: closed cleanly.\n");
    return 0;
}
