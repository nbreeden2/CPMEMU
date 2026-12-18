/* diskview.c - link to disk-display (DISK_DISPLAY.md section 7).
 *
 * cpmemu is the TCP client, disk-display the listener, like the front
 * panel: a non-blocking connect that retries every couple of seconds and
 * warns once per disconnection, so the CPU is never held up by the
 * display. Everything sent comes from disk_activity.c; the controllers
 * know nothing about this file.
 *
 * Wire: frames of [type u8][length u16 LE][payload], little-endian.
 * A "str" is a length u8 followed by that many bytes (no NUL).
 *   cpmemu -> display
 *     0x01 HELLO     version u8 (1); controllers u8; per controller:
 *                    id u8 (0 FIF, 1 88-DCDD, 2 16FDC, 3 WDI-II), title str
 *     0x02 DRIVES    count u8; per drive: ctrl u8, unit u8, label str,
 *                    kind u8 (1 8", 2 5.25", 3 hard disk), cylinders u16,
 *                    heads u8, sectors u16, sector bytes u16,
 *                    flags u8 (bit0 mounted, bit1 R/O, bit2 DMA), name str,
 *                    rpm u16 (the timing model's speed for the drive).
 *                    On connect and whenever the list changes. The order
 *                    is the drive index ACTIVITY uses.
 *     0x03 ACTIVITY  at most 30 a second, only when something changed
 *                    (every frame while any timing is on: the disks turn):
 *                    selected: ctrl u8, unit u8 (FF FF = none);
 *                    last access: ctrl u8 (FF = none yet), unit u8, op u8,
 *                      cyl u16, head u8, sec u16, dma u16 (FFFF = none),
 *                      result u8;
 *                    drives u8; per drive: head cyl u16 (FFFF = unknown),
 *                      rotation angle u16 (FFFF = timing off);
 *                    records u8 (<= 64), each: ctrl u8, unit u8, op u8,
 *                      cyl u16, head u8, sec u16, result u8;
 *                    dropped u16 (accesses since the last frame that
 *                      didn't fit, saturating).
 *     0x04 TIMING    u8 0/1: timing on for any controller. On connect and
 *                    whenever it changes (MON> TIMING, control port, here).
 *   display -> cpmemu
 *     0x81 HELLO     version u8 (ignored)
 *     0x82 SET_TIMING u8 0/1: switch the FIF's disk timing. */

#include "diskview.h"
#include "disk_activity.h"
#include "disk_timing.h"
#include "bglog.h"
#include "config.h"
#include "s100.h"
#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"

#define DV_DEFAULT_PORT  13795
#define DV_RETRY_MS      2000
#define DV_FRAME_MS      33        /* ~30 frames a second */
#define DV_DRIVES_MS     500       /* how often the drive lists are re-read */
#define DV_PROTO         1
#define DV_MAX_DRIVES    (DA_NCTRL * DA_MAX_UNITS)
#define DV_MAX_RECS      64

enum { T_HELLO = 0x01, T_DRIVES = 0x02, T_ACTIVITY = 0x03, T_TIMING = 0x04,
       R_HELLO = 0x81, R_SET_TIMING = 0x82 };

typedef struct { uint8_t ctrl, unit; } drive_ref_t;

static struct {
    char      host[64];
    uint16_t  port;

    SOCKET    sock;
    int       connected;
    int       warned;
    ULONGLONG last_try;
    ULONGLONG next_frame;
    ULONGLONG next_drives;

    /* What the display has been sent. */
    uint8_t   drives[4096];       /* last DRIVES payload */
    int       drives_len;
    drive_ref_t ref[DV_MAX_DRIVES];
    int       nref;
    uint64_t  seq;                /* da_since cursor */
    uint32_t  dropped;
    uint32_t  gen;                /* da_state_gen at the last ACTIVITY */
    int       sent_any;
    int       resend;             /* send ACTIVITY even if unchanged */
    int       timing;             /* TIMING value last sent, -1 = none */

    uint8_t   tx[16384];          /* unsent bytes */
    int       tx_len, tx_off;
    uint8_t   rx[256];            /* partial frame from the display */
    int       rx_len;
} V;

int diskview_connected(void) { return V.connected; }

/* ------------------------------------------------------------ payload */

typedef struct { uint8_t *p; int n, cap, bad; } buf_t;

static void put8(buf_t *b, unsigned v) {
    if (b->n + 1 > b->cap) { b->bad = 1; return; }
    b->p[b->n++] = (uint8_t)v;
}
static void put16(buf_t *b, unsigned v) { put8(b, v & 0xFF); put8(b, (v >> 8) & 0xFF); }
static void putstr(buf_t *b, const char *s) {
    size_t n = strlen(s);
    if (n > 255) n = 255;
    put8(b, (unsigned)n);
    for (size_t i = 0; i < n; i++) put8(b, (uint8_t)s[i]);
}

static int ctrl_has_dma(int ctrl) { return ctrl == DA_FIF || ctrl == DA_WDI; }

/* ------------------------------------------------------------ socket */

static void close_link(void) {
    if (V.sock != INVALID_SOCKET) closesocket(V.sock);
    V.sock = INVALID_SOCKET;
    if (V.connected) {
        bglog("diskview: display disconnected\n");
        trace_printf("DISKVIEW: display disconnected");
    }
    V.connected = 0;
    V.tx_len = V.tx_off = 0;
    V.rx_len = 0;
}

static void warn_once(void) {
    if (!V.warned) {
        bglog("diskview: display not reachable at %s:%u "
              "(start disk-display; will retry)\n", V.host, V.port);
        V.warned = 1;
    }
}

/* Queue a frame; 0 when there isn't room (the caller tries again later). */
static int queue_frame(uint8_t type, const uint8_t *payload, int len) {
    if (!V.connected) return 0;
    if (V.tx_len + 3 + len > (int)sizeof V.tx) return 0;
    uint8_t *p = V.tx + V.tx_len;
    p[0] = type;
    p[1] = (uint8_t)(len & 0xFF);
    p[2] = (uint8_t)(len >> 8);
    memcpy(p + 3, payload, (size_t)len);
    V.tx_len += 3 + len;
    return 1;
}

static void flush_tx(void) {
    while (V.connected && V.tx_off < V.tx_len) {
        int rc = send(V.sock, (const char *)V.tx + V.tx_off, V.tx_len - V.tx_off, 0);
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) close_link();
            return;                                       /* rest goes next tick */
        }
        V.tx_off += rc;
    }
    if (V.tx_off >= V.tx_len) V.tx_len = V.tx_off = 0;
}

/* ------------------------------------------------------------ frames */

static void send_hello(void) {
    uint8_t p[512];
    buf_t b = { p, 0, (int)sizeof p, 0 };
    int n = 0;
    for (int c = 0; c < DA_NCTRL; c++) n += da_registered(c);
    put8(&b, DV_PROTO);
    put8(&b, (unsigned)n);
    for (int c = 0; c < DA_NCTRL; c++)
        if (da_registered(c)) { put8(&b, (unsigned)c); putstr(&b, da_title(c)); }
    if (!b.bad) queue_frame(T_HELLO, p, b.n);
}

/* Build the DRIVES payload from the controllers' listers; send it when it
 * differs from the last one sent (or `force`). */
static void check_drives(int force) {
    uint8_t p[sizeof V.drives];
    buf_t b = { p, 0, (int)sizeof p, 0 };
    drive_ref_t ref[DV_MAX_DRIVES];
    int nref = 0;

    put8(&b, 0);                                          /* count, patched */
    for (int c = 0; c < DA_NCTRL; c++) {
        da_drive_t d[DA_MAX_UNITS];
        int k = da_drives(c, d, DA_MAX_UNITS);
        for (int i = 0; i < k && nref < DV_MAX_DRIVES; i++) {
            put8(&b, (unsigned)c);
            put8(&b, (unsigned)d[i].unit);
            putstr(&b, d[i].label);
            put8(&b, (unsigned)d[i].kind);
            put16(&b, (unsigned)d[i].cyls);
            put8(&b, (unsigned)d[i].heads);
            put16(&b, (unsigned)d[i].spt);
            put16(&b, (unsigned)d[i].secsize);
            put8(&b, (d[i].mounted ? 1u : 0u) | (d[i].ro ? 2u : 0u) |
                     (ctrl_has_dma(c) ? 4u : 0u));
            putstr(&b, d[i].mounted ? d[i].name : "");
            put16(&b, (unsigned)dt_rpm(c, d[i].unit));
            ref[nref].ctrl = (uint8_t)c;
            ref[nref].unit = (uint8_t)d[i].unit;
            nref++;
        }
    }
    if (b.bad) return;
    p[0] = (uint8_t)nref;
    if (!force && b.n == V.drives_len && memcmp(p, V.drives, (size_t)b.n) == 0) return;
    if (!queue_frame(T_DRIVES, p, b.n)) return;           /* retry next time */
    memcpy(V.drives, p, (size_t)b.n);
    V.drives_len = b.n;
    memcpy(V.ref, ref, sizeof ref[0] * (size_t)nref);
    V.nref = nref;
    V.resend = 1;                                         /* heads per new list */
}

/* Tell the display when "timing on for any controller" changes. */
static void check_timing(void) {
    int t = dt_any_enabled() ? 1 : 0;
    if (t == V.timing) return;
    uint8_t b = (uint8_t)t;
    if (queue_frame(T_TIMING, &b, 1)) V.timing = t;
}

static void send_activity(void) {
    uint32_t gen = da_state_gen();
    if (V.sent_any && !V.resend && !dt_any_enabled() &&
        da_seq() == V.seq && gen == V.gen) return;                  /* nothing new */

    static da_rec_t recs[DV_MAX_RECS];
    uint64_t seq = V.seq;
    uint32_t dropped = V.dropped;
    int n = da_since(&seq, recs, DV_MAX_RECS, &dropped);

    uint8_t p[64 + DV_MAX_DRIVES * 4 + DV_MAX_RECS * 9];
    buf_t b = { p, 0, (int)sizeof p, 0 };

    int sc = da_last_ctrl();
    int su = sc >= 0 ? da_selected(sc) : -1;
    put8(&b, sc >= 0 && su >= 0 ? (unsigned)sc : 0xFF);
    put8(&b, sc >= 0 && su >= 0 ? (unsigned)su : 0xFF);

    da_rec_t last;
    if (da_recent(&last, 1) == 1) {
        put8(&b, last.ctrl); put8(&b, last.unit); put8(&b, last.op);
        put16(&b, last.cyl); put8(&b, last.head); put16(&b, last.sec);
        put16(&b, last.dma < 0 ? 0xFFFFu : (unsigned)last.dma & 0xFFFF);
        put8(&b, last.result);
    } else {
        put8(&b, 0xFF); put8(&b, 0); put8(&b, 0); put16(&b, 0); put8(&b, 0);
        put16(&b, 0); put16(&b, 0xFFFF); put8(&b, 0);
    }

    put8(&b, (unsigned)V.nref);
    for (int i = 0; i < V.nref; i++) {
        int h = da_head(V.ref[i].ctrl, V.ref[i].unit);
        put16(&b, h < 0 ? 0xFFFFu : (unsigned)h);
        int a = dt_angle(V.ref[i].ctrl, V.ref[i].unit);
        put16(&b, a < 0 ? 0xFFFFu : (unsigned)a);
    }

    put8(&b, (unsigned)n);
    for (int i = 0; i < n; i++) {
        put8(&b, recs[i].ctrl); put8(&b, recs[i].unit); put8(&b, recs[i].op);
        put16(&b, recs[i].cyl); put8(&b, recs[i].head); put16(&b, recs[i].sec);
        put8(&b, recs[i].result);
    }
    put16(&b, dropped > 0xFFFF ? 0xFFFFu : dropped);
    if (b.bad) return;

    if (!queue_frame(T_ACTIVITY, p, b.n)) return;         /* still flushing */
    V.seq = seq;                                          /* committed */
    V.dropped = 0;
    V.gen = gen;
    V.sent_any = 1;
    V.resend = 0;
}

/* ------------------------------------------------------------ link */

static void on_connected(void) {
    V.connected = 1;
    V.warned = 0;
    V.rx_len = 0;
    V.sent_any = 0;
    V.seq = da_seq();                     /* no backlog from before the window */
    V.dropped = 0;
    bglog_info("diskview: connected to %s:%u\n", V.host, V.port);
    trace_printf("DISKVIEW: connected to %s:%u", V.host, V.port);

    send_hello();
    check_drives(1);
    V.timing = -1;
    check_timing();
    V.next_frame = 0;
    V.next_drives = GetTickCount64() + DV_DRIVES_MS;
}

static void start_connect(void) {
    V.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (V.sock == INVALID_SOCKET) return;
    u_long nb = 1;
    ioctlsocket(V.sock, FIONBIO, &nb);
    BOOL nodelay = TRUE;
    setsockopt(V.sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port   = htons(V.port);
    if (inet_pton(AF_INET, V.host, &a.sin_addr) != 1) {
        if (!V.warned) {
            fprintf(stderr, "diskview: bad host '%s' (use a dotted-quad IPv4 address)\n", V.host);
            V.warned = 1;
        }
        closesocket(V.sock);
        V.sock = INVALID_SOCKET;
        return;
    }
    if (connect(V.sock, (struct sockaddr *)&a, sizeof a) == 0) { on_connected(); return; }
    if (WSAGetLastError() == WSAEWOULDBLOCK) return;      /* finish in poll_connect */
    warn_once();
    closesocket(V.sock);
    V.sock = INVALID_SOCKET;
}

static void poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(V.sock, &wr); FD_SET(V.sock, &ex);
    struct timeval tv = {0, 0};
    if (select(PLAT_NFDS(V.sock), NULL, &wr, &ex, &tv) <= 0) return;
    int err = 0;
    socklen_t len = (socklen_t)sizeof err;
    if (FD_ISSET(V.sock, &wr) &&
        getsockopt(V.sock, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 && err == 0) {
        on_connected();
        return;
    }
    warn_once();
    closesocket(V.sock);
    V.sock = INVALID_SOCKET;
}

static void on_frame(uint8_t type, const uint8_t *p, int len) {
    if (type == R_SET_TIMING && len >= 1) {
        int on = p[0] != 0;
        dt_set(DA_FIF, on);                  /* the only controller with timing */
        log_status("diskview: timing %s from the display\n", on ? "on" : "off");
        check_timing();
    }
    /* R_HELLO: nothing to do. */
}

/* Read the display's frames; notice a closed link. */
static void poll_rx(void) {
    for (;;) {
        if (V.rx_len == (int)sizeof V.rx) { close_link(); return; }   /* garbage */
        int rc = recv(V.sock, (char *)V.rx + V.rx_len, (int)sizeof V.rx - V.rx_len, 0);
        if (rc == 0) { close_link(); return; }
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) close_link();
            break;
        }
        V.rx_len += rc;
    }
    int off = 0;
    while (V.rx_len - off >= 3) {
        int n = V.rx[off + 1] | (V.rx[off + 2] << 8);
        if (V.rx_len - off < 3 + n) break;
        on_frame(V.rx[off], V.rx + off + 3, n);
        off += 3 + n;
    }
    if (off) { memmove(V.rx, V.rx + off, (size_t)(V.rx_len - off)); V.rx_len -= off; }
}

static void diskview_tick(void) {
    ULONGLONG now = GetTickCount64();

    if (V.sock == INVALID_SOCKET) {
        if (now - V.last_try >= DV_RETRY_MS) { V.last_try = now; start_connect(); }
        return;
    }
    if (!V.connected) { poll_connect(); return; }

    poll_rx();
    if (!V.connected) return;

    if (now >= V.next_drives) {
        V.next_drives = now + DV_DRIVES_MS;
        check_drives(0);
    }
    check_timing();
    if (now >= V.next_frame) {
        V.next_frame = now + DV_FRAME_MS;
        send_activity();
    }
    flush_tx();
}

static void diskview_shutdown(void) {
    if (V.sock != INVALID_SOCKET) closesocket(V.sock);
    V.sock = INVALID_SOCKET;
    V.connected = 0;
}

static const char *diskview_status(void) {
    static char s[128];
    snprintf(s, sizeof s, "display %s:%u %s", V.host, V.port,
             V.connected ? "connected" : "not connected");
    return s;
}

static s100_card_t diskview_card = {
    .name     = "Disk activity display",
    .tick     = diskview_tick,
    .shutdown = diskview_shutdown,
    .status   = diskview_status,
};

void diskview_init(void) {
    memset(&V, 0, sizeof V);
    V.sock = INVALID_SOCKET;
    snprintf(V.host, sizeof V.host, "%s",
             g_config.diskview_host ? g_config.diskview_host : "127.0.0.1");
    V.port = g_config.diskview_port ? g_config.diskview_port : DV_DEFAULT_PORT;

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);   /* reference-counted; harmless if done */

    s100_register(&diskview_card, NULL, 0, 0, 0);
    log_status("diskview: display %s:%u\n", V.host, V.port);
}
