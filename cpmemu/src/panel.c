/* panel.c - link to frontpanel-display (FRONT_PANEL.md, Phase 2: lights).
 *
 * cpmemu is the TCP client, frontpanel-display the listener, like the
 * Dazzler and SDI displays: a non-blocking connect that retries every
 * couple of seconds and warns once per disconnection, so the CPU is never
 * held up by the display.
 *
 * Wire: frames of [type u8][length u16 LE][payload].
 *   0x01 HELLO   version u8 (1), then the model name (imsai|altair|cromemco)
 *   0x02 LIGHTS  45 bytes, 0-255 brightness: A0-A15, D0-D7, S0-S7,
 *                DATOUT0-7, RUN, WAIT, INTE, HOLD, PROT
 * The display's own frames (0x81..) are read and, for now, ignored.
 *
 * Brightness: while the CPU runs, every bus cycle cpu.c reports lands in
 * four byte-value histograms (address low / high, data, status) - four
 * increments per cycle. Each frame turns them into per-bit "fraction of
 * cycles this line was high". While the CPU is stopped (control pause, or
 * the MON> prompt) the lights show the next opcode fetch: address = PC,
 * data = its byte, status M1 / MEMR / WO, WAIT lit. */

#include "panel.h"
#include "s100.h"
#include "memory.h"
#include "cpu.h"
#include "config.h"
#include "control.h"
#include "monitor.h"
#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#define PANEL_DEFAULT_PORT 13785
#define PANEL_RETRY_MS     2000
#define PANEL_PROTO        1

enum { T_HELLO = 0x01, T_LIGHTS = 0x02 };
enum { L_ADDR = 0, L_DATA = 16, L_STAT = 24, L_DOUT = 32,
       L_RUN = 40, L_WAIT, L_INTE, L_HOLD, L_PROT, L_COUNT };

static const char *const g_model_names[] = { "imsai", "altair", "cromemco" };

int g_panel_active = 0;
panel_hist_t g_panel_hist;   /* bus cycles since the last frame */

static struct {
    char      host[64];
    uint16_t  port;
    int       model;
    DWORD     frame_ms;

    SOCKET    sock;
    int       connected;
    int       warned;
    ULONGLONG last_try;
    ULONGLONG next_frame;

    uint8_t   datout;             /* CP-A OUT FFh latch (active low) */
    uint8_t   last[L_COUNT];      /* last frame sent, reused when idle */

    uint8_t   tx[512];            /* unsent bytes of the current frame */
    int       tx_len, tx_off;
} P;

/* ------------------------------------------------------------ bus */

void panel_bus(uint16_t addr, uint8_t data, uint8_t status) {
    PANEL_BUS(addr, data, status);
}

void panel_set_datout(uint8_t val) { P.datout = val; }
int  panel_connected(void)         { return P.connected; }

static void clear_hist(void) {
    memset(&g_panel_hist, 0, sizeof g_panel_hist);
}

/* Fraction of cycles with each of the 8 bits set, as 0..255. */
static void hist_bits(const uint32_t *h, uint32_t n, uint8_t *out) {
    uint64_t on[8] = {0};
    for (int v = 1; v < 256; v++) {
        uint32_t c = h[v];
        if (!c) continue;
        for (int b = 0; b < 8; b++) if (v & (1 << b)) on[b] += c;
    }
    for (int b = 0; b < 8; b++)
        out[b] = (uint8_t)((on[b] * 255u + n / 2) / n);
}

static void steady_bits(uint32_t v, int nbits, uint8_t *out) {
    for (int b = 0; b < nbits; b++) out[b] = (v >> b) & 1 ? 255 : 0;
}

/* ------------------------------------------------------------ socket */

static void close_link(void) {
    if (P.sock != INVALID_SOCKET) closesocket(P.sock);
    P.sock = INVALID_SOCKET;
    if (P.connected) {
        fprintf(stderr, "frontpanel: display disconnected\n");
        trace_printf("FRONTPANEL: display disconnected");
    }
    P.connected = 0;
    g_panel_active = 0;
    P.tx_len = P.tx_off = 0;
    clear_hist();
}

static void warn_once(void) {
    if (!P.warned) {
        fprintf(stderr, "frontpanel: display not reachable at %s:%u "
                        "(start frontpanel-display; will retry)\n", P.host, P.port);
        P.warned = 1;
    }
}

static void queue_frame(uint8_t type, const uint8_t *payload, int len) {
    if (P.tx_len + 3 + len > (int)sizeof P.tx) return;   /* still flushing: drop */
    uint8_t *p = P.tx + P.tx_len;
    p[0] = type;
    p[1] = (uint8_t)(len & 0xFF);
    p[2] = (uint8_t)(len >> 8);
    memcpy(p + 3, payload, (size_t)len);
    P.tx_len += 3 + len;
}

static void flush_tx(void) {
    while (P.connected && P.tx_off < P.tx_len) {
        int rc = send(P.sock, (const char *)P.tx + P.tx_off, P.tx_len - P.tx_off, 0);
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) close_link();
            return;                                       /* rest goes next tick */
        }
        P.tx_off += rc;
    }
    if (P.tx_off >= P.tx_len) P.tx_len = P.tx_off = 0;
}

static void on_connected(void) {
    P.connected = 1;
    P.warned = 0;
    g_panel_active = 1;
    clear_hist();
    fprintf(stderr, "frontpanel: connected to %s:%u (%s panel)\n",
            P.host, P.port, g_model_names[P.model]);
    trace_printf("FRONTPANEL: connected to %s:%u", P.host, P.port);

    uint8_t hello[32];
    size_t n = strlen(g_model_names[P.model]);
    hello[0] = PANEL_PROTO;
    memcpy(hello + 1, g_model_names[P.model], n);
    queue_frame(T_HELLO, hello, (int)(1 + n));
    P.next_frame = 0;                                     /* first frame now */
}

static void start_connect(void) {
    P.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (P.sock == INVALID_SOCKET) return;
    u_long nb = 1;
    ioctlsocket(P.sock, FIONBIO, &nb);
    BOOL nodelay = TRUE;
    setsockopt(P.sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port   = htons(P.port);
    if (inet_pton(AF_INET, P.host, &a.sin_addr) != 1) {
        if (!P.warned) {
            fprintf(stderr, "frontpanel: bad host '%s' (use a dotted-quad IPv4 address)\n", P.host);
            P.warned = 1;
        }
        closesocket(P.sock);
        P.sock = INVALID_SOCKET;
        return;
    }
    if (connect(P.sock, (struct sockaddr *)&a, sizeof a) == 0) { on_connected(); return; }
    if (WSAGetLastError() == WSAEWOULDBLOCK) return;      /* finish in poll_connect */
    warn_once();
    closesocket(P.sock);
    P.sock = INVALID_SOCKET;
}

static void poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(P.sock, &wr); FD_SET(P.sock, &ex);
    struct timeval tv = {0, 0};
    if (select(0, NULL, &wr, &ex, &tv) <= 0) return;
    int err = 0, len = (int)sizeof err;
    if (FD_ISSET(P.sock, &wr) &&
        getsockopt(P.sock, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 && err == 0) {
        on_connected();
        return;
    }
    warn_once();
    closesocket(P.sock);
    P.sock = INVALID_SOCKET;
}

/* Drain whatever the display sent; notice a closed link. */
static void poll_rx(void) {
    char buf[256];
    for (;;) {
        int rc = recv(P.sock, buf, sizeof buf, 0);
        if (rc > 0) continue;                              /* Phase 3: switches */
        if (rc == 0) { close_link(); return; }
        if (WSAGetLastError() != WSAEWOULDBLOCK) close_link();
        return;
    }
}

/* ------------------------------------------------------------ frames */

static void build_frame(uint8_t *L) {
    int stopped = control_cpu_stopped() || monitor_is_active();
    memset(L, 0, L_COUNT);

    const panel_hist_t *h = &g_panel_hist;
    if (!stopped && h->cycles) {
        hist_bits(h->alo,  h->cycles, L + L_ADDR);
        hist_bits(h->ahi,  h->cycles, L + L_ADDR + 8);
        hist_bits(h->data, h->cycles, L + L_DATA);
        hist_bits(h->stat, h->cycles, L + L_STAT);
        L[L_RUN] = 255;
    } else if (!stopped) {
        /* running but no bus cycles this frame (CPU blocked in a console
         * read, say): hold the last picture rather than flash dark */
        memcpy(L + L_ADDR, P.last + L_ADDR, L_DOUT - L_ADDR);
        L[L_RUN] = 255;
    } else {
        uint16_t pc = cpu.pc;
        uint8_t st = cpu.halted ? (PST_HLTA | PST_MEMR | PST_WO)
                                : (PST_M1 | PST_MEMR | PST_WO);
        steady_bits(pc, 16, L + L_ADDR);
        steady_bits(mem_read(pc), 8, L + L_DATA);
        steady_bits(st, 8, L + L_STAT);
        L[L_WAIT] = 255;
    }

    /* Cromemco Z-1: status bit 2 is the 4 MHZ light, not STACK
     * (FRONT_PANEL §7.2). CPU_SPEED 0 = unlimited counts as fast. */
    if (P.model == 2)
        L[L_STAT + 2] = (g_config.cpu_speed_mhz == 0 || g_config.cpu_speed_mhz >= 4) ? 255 : 0;

    for (int b = 0; b < 8; b++)                           /* active low */
        L[L_DOUT + b] = (P.datout >> b) & 1 ? 0 : 255;
    L[L_INTE] = cpu.iff1 ? 255 : 0;
    L[L_HOLD] = 0;                                        /* no DMA in cpmemu */
    L[L_PROT] = mem_prot_1k_is_set(cpu.pc) ? 255 : 0;
}

static void panel_tick(void) {
    ULONGLONG now = GetTickCount64();

    if (P.sock == INVALID_SOCKET) {
        if (now - P.last_try >= PANEL_RETRY_MS) { P.last_try = now; start_connect(); }
        return;
    }
    if (!P.connected) { poll_connect(); return; }

    poll_rx();
    if (!P.connected) return;

    if (now >= P.next_frame && P.tx_len == 0) {
        P.next_frame = now + P.frame_ms;
        uint8_t L[L_COUNT];
        build_frame(L);
        memcpy(P.last, L, L_COUNT);
        queue_frame(T_LIGHTS, L, L_COUNT);
        clear_hist();
    }
    flush_tx();
}

static void panel_shutdown(void) {
    if (P.sock != INVALID_SOCKET) closesocket(P.sock);
    P.sock = INVALID_SOCKET;
    P.connected = 0;
    g_panel_active = 0;
}

static const char *panel_status(void) {
    static char s[96];
    snprintf(s, sizeof s, "%s panel, display %s:%u %s", g_model_names[P.model],
             P.host, P.port, P.connected ? "connected" : "not connected");
    return s;
}

static s100_card_t panel_card = {
    .name     = "FRONTPANEL",
    .tick     = panel_tick,
    .shutdown = panel_shutdown,
    .status   = panel_status,
};

void panel_init(void) {
    memset(&P, 0, sizeof P);
    P.sock  = INVALID_SOCKET;
    P.model = (g_config.frontpanel_model >= 0 && g_config.frontpanel_model <= 2)
              ? g_config.frontpanel_model : 0;
    snprintf(P.host, sizeof P.host, "%s",
             g_config.frontpanel_host ? g_config.frontpanel_host : "127.0.0.1");
    P.port = g_config.frontpanel_port ? g_config.frontpanel_port : PANEL_DEFAULT_PORT;
    int fps = g_config.frontpanel_fps ? g_config.frontpanel_fps : 30;
    P.frame_ms = (DWORD)(1000 / fps);
    P.datout = 0x00;            /* the 8212 latch powers up clear: all lit */

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);   /* reference-counted; harmless if done */

    s100_register(&panel_card, NULL, 0, 0, 0);
    log_status("frontpanel: %s panel, display %s:%u\n",
               g_model_names[P.model], P.host, P.port);
}
