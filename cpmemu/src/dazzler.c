#include "bglog.h"
#include "dazzler.h"
#include "s100.h"
#include "memory.h"
#include "cpu.h"
#include "trace.h"
#include "config.h"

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

/* ---------------------------------------------------------- wire protocol */

/* One message type for now: 'D', ver 1, a fixed-layout state+frame
 * packet. 2054 bytes. Fixed size keeps the display's read loop trivial. */
#pragma pack(push, 1)
typedef struct {
    uint8_t  magic;             /* 'D' = 0x44 */
    uint8_t  version;           /* 1 */
    uint8_t  enable;
    uint8_t  mode;
    uint16_t fbbase;            /* little-endian, informational */
    uint8_t  framebuffer[2048];
} dazzler_msg_t;
#pragma pack(pop)

/* ----------------------------------------------------------------- state */

typedef struct {
    /* Register shadow */
    uint8_t   enable;          /* port 0E bit 7 */
    uint8_t   mode;             /* port 0F write */
    uint16_t  fbbase;           /* derived from port 0E bits 6:0 */

    /* Display target (NULL host = no external display wanted) */
    char     *host;
    uint16_t  port_tcp;

    /* Socket */
    SOCKET    sock;
    int       connected;
    int       warned_unreach;   /* only log once per disconnection */

    /* Timing */
    DWORD     last_reconnect_ms;
    DWORD     last_frame_ms;

    /* V-sync phase reference — used to drive bit 6 of port 0E read */
    DWORD     start_tick_ms;

    /* The packet the display already holds. A tick that would rebuild a
     * byte-identical packet sends nothing, so a motionless screen costs
     * no traffic at all - the card used to push all 2054 bytes every
     * 33 ms regardless of whether anything had changed.
     *
     * Note this is all-or-nothing: the wire format has no partial-update
     * message, so a single changed pixel still costs a whole packet.
     * Only a genuinely static screen saves anything.
     *
     * last_sent_valid is only set once a packet is out *in full* - a
     * half-delivered packet must never be deduped against, and must be
     * finished before anything else goes out, or the display's
     * fixed-size read loop desyncs permanently. */
    dazzler_msg_t last_sent;
    int           last_sent_valid;
    int           tx_active;    /* last_sent queued but not fully delivered */
    int           pending_off;  /* bytes of last_sent already delivered */
} dazzler_t;

static dazzler_t dz;

/* Strapped port pair: dz_base is the "0E" register, dz_base + 1 the
 * "0F" one. Kept outside dz (which init memsets). */
static uint8_t dz_base = 0x0E;

uint8_t dazzler_port_base(void) { return dz_base; }

/* --------------------------------------------------------------- port I/O */

/* Synthesize bit 6 (active-scan flag) from cpu.cycles rather than wall
 * time. Windows GetTickCount only has ~15ms resolution, which is too
 * coarse against a 17ms vsync period — consecutive polls would cluster
 * on the same phase and DZWAIT loops would behave erratically. Driving
 * this from emulated CPU cycles also matches what a real CRT sees:
 * vsync pacing doesn't change with host speed, only with emulated
 * clock speed.
 *
 *   2 MHz / 60 Hz = 33333 cycles per frame
 *   Vblank window: first 2000 cycles (~1 ms at 2 MHz, ~6% of frame) */
#define DZ_CYCLES_PER_FRAME  33333u
#define DZ_VBLANK_CYCLES      2000u

static uint8_t vsync_bit(void) {
    uint32_t phase = (uint32_t)(cpu.cycles % DZ_CYCLES_PER_FRAME);
    return (phase >= DZ_VBLANK_CYCLES) ? 0x40 : 0x00;  /* HIGH = active */
}

static uint8_t dazzler_port_in(uint8_t port) {
    if (port == dz_base) {
        /* bit 7 mirrors enable, bit 6 = active-scan flag. Other bits 0. */
        uint8_t v = vsync_bit();
        if (dz.enable) v |= 0x80;
        return v;
    }
    if (port == (uint8_t)(dz_base + 1)) {
        /* No documented read-side semantics; return last written mode. */
        return dz.mode;
    }
    return 0xFF;
}

static void dazzler_port_out(uint8_t port, uint8_t val) {
    if (port == dz_base) {
        uint8_t  new_enable = (val & 0x80) ? 1 : 0;
        uint16_t new_base   = (uint16_t)((val & 0x7F) << 9);
        if (new_enable != dz.enable || new_base != dz.fbbase) {
            trace_printf("DAZZLER: OUT 0E=%02X  enable=%d  FBBASE=%04X",
                         val, new_enable, new_base);
            dz.enable = new_enable;
            dz.fbbase = new_base;
        }
        return;
    }
    if (port == (uint8_t)(dz_base + 1)) {
        if (val != dz.mode) {
            trace_printf("DAZZLER: OUT 0F=%02X (mode)", val);
            dz.mode = val;
        }
        return;
    }
}

/* --------------------------------------------------------------- network */

static void close_socket(void) {
    if (dz.sock != INVALID_SOCKET) {
        closesocket(dz.sock);
        dz.sock = INVALID_SOCKET;
    }
    dz.connected = 0;
    /* Whatever the old display had seen is irrelevant to the next one,
     * and a half-delivered packet dies with the link. */
    dz.last_sent_valid = 0;
    dz.tx_active       = 0;
    dz.pending_off     = 0;
}

/* Warn once per disconnection, then stay quiet on repeated retries. */
static void warn_unreach(void) {
    if (!dz.warned_unreach) {
        bglog("dazzler: cannot reach display at %s:%d (will retry)\n",
                dz.host, dz.port_tcp);
        dz.warned_unreach = 1;
    }
}

/* Start a non-blocking connect attempt. The socket is set FIONBIO
 * *before* connect() so connect returns immediately — with 0 if the
 * listener was waiting (common for localhost) or WSAEWOULDBLOCK if a
 * SYN is in flight. In the in-flight case dz.sock stays valid but
 * dz.connected stays 0; poll_connect() finishes the handshake on a
 * later tick. Either way the CPU is never blocked waiting on TCP. */
static void start_connect(void) {
    if (!dz.host) return;

    /* WSAStartup is reference-counted — fif.c may already have run it,
     * but a redundant call here costs nothing and keeps this module
     * self-contained. Paired with WSACleanup in shutdown. */
    static int wsa_inited = 0;
    if (!wsa_inited) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            fprintf(stderr, "dazzler: WSAStartup failed\n");
            return;
        }
        wsa_inited = 1;
    }

    dz.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (dz.sock == INVALID_SOCKET) return;

    /* Non-blocking mode set BEFORE connect — the whole point of this
     * routine. Also keeps subsequent send() calls non-blocking so the
     * display stalling doesn't stall the CPU. */
    u_long nb = 1;
    ioctlsocket(dz.sock, FIONBIO, &nb);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(dz.port_tcp);
    if (inet_pton(AF_INET, dz.host, &addr.sin_addr) != 1) {
        /* Not a valid dotted-quad; no DNS fallback yet. */
        if (!dz.warned_unreach) {
            fprintf(stderr, "dazzler: invalid host '%s' (use dotted-quad IPv4)\n", dz.host);
            dz.warned_unreach = 1;
        }
        close_socket();
        return;
    }

    int rc = connect(dz.sock, (struct sockaddr *)&addr, sizeof addr);
    if (rc == 0) {
        /* Synchronous success — can happen on localhost when the
         * listener is already accepting. */
        dz.connected     = 1;
        dz.warned_unreach = 0;
        trace_printf("DAZZLER: connected to %s:%d (sync)", dz.host, dz.port_tcp);
        return;
    }
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) {
        /* In flight — poll_connect() will finish this on a later tick.
         * Intentionally silent on stderr: if the display is about to
         * come up we don't want to warn about a transient retry. */
        trace_printf("DAZZLER: connect pending to %s:%d", dz.host, dz.port_tcp);
        return;
    }
    /* Immediate hard failure (fast-path ECONNREFUSED on localhost). */
    warn_unreach();
    close_socket();
}

/* Check an in-flight connect. Called every tick while dz.sock is
 * valid but dz.connected is still 0. select() with a zero timeout
 * never blocks — it just reports whether the socket has become
 * writable (connected or failed). getsockopt(SO_ERROR) disambiguates. */
static void poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(dz.sock, &wr);
    FD_SET(dz.sock, &ex);
    struct timeval tv = {0, 0};
    int n = select(PLAT_NFDS(dz.sock), NULL, &wr, &ex, &tv);
    if (n <= 0) return;                /* still pending — or select error */

    if (FD_ISSET(dz.sock, &ex)) {
        warn_unreach();
        close_socket();
        return;
    }
    if (FD_ISSET(dz.sock, &wr)) {
        int sockerr = 0;
        socklen_t len = (socklen_t)sizeof sockerr;
        if (getsockopt(dz.sock, SOL_SOCKET, SO_ERROR,
                       (char *)&sockerr, &len) == 0 && sockerr == 0) {
            dz.connected      = 1;
            dz.warned_unreach = 0;
            /* A fresh display shows nothing yet, so the first frame must
             * go out even if the guest has not touched the screen. */
            dz.last_sent_valid = 0;
            dz.tx_active       = 0;
            dz.pending_off     = 0;
            trace_printf("DAZZLER: connected to %s:%d", dz.host, dz.port_tcp);
            return;
        }
        /* Writable but with a pending error — connect failed. */
        warn_unreach();
        close_socket();
    }
}

/* Is the display still on the other end? Returns 1 if the link looks
 * live, 0 if it was torn down (socket already closed by this call).
 * See the call site in dazzler_tick for why this exists. */
static int poll_peer_alive(void) {
    char b;
    int rc = recv(dz.sock, &b, 1, 0);
    if (rc == 0) {
        trace_printf("DAZZLER: display closed the connection");
        bglog("dazzler: display disconnected\n");
        close_socket();
        return 0;
    }
    if (rc == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) {
            trace_printf("DAZZLER: display link error %d", err);
            bglog("dazzler: display disconnected (err %d)\n", err);
            close_socket();
            return 0;
        }
    }
    /* rc > 0 would be unexpected chatter from a receive-only peer.
     * Harmless - drop it and carry on. */
    return 1;
}

/* Push whatever of dz.last_sent has not gone out yet. Never blocks: a
 * WOULDBLOCK just leaves the rest queued for the next tick, so CP/M is
 * never stalled by a slow display.
 *
 * The card used to fire and forget, on the reasoning that a partial send
 * of 2 KB was unlikely and "the next frame overwrites". It does not: the
 * display reads fixed 2054-byte blocks, so a short write shifts it by
 * the shortfall and every later packet is parsed misaligned. Resuming at
 * the exact byte offset is what keeps that from happening - and it
 * matters more now, because a deduped stream may have no next frame to
 * paper over the damage. */
static void deliver(void) {
    const uint8_t *p = (const uint8_t *)&dz.last_sent;
    const int total = (int)sizeof dz.last_sent;

    while (dz.pending_off < total) {
        int rc = send(dz.sock, (const char *)p + dz.pending_off,
                      total - dz.pending_off, 0);
        if (rc == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) return;   /* resume on a later tick */
            trace_printf("DAZZLER: send failed, err=%d, dropping display", err);
            bglog("dazzler: display disconnected (err %d)\n", err);
            close_socket();
            return;
        }
        dz.pending_off += rc;
    }
    dz.tx_active      = 0;
    dz.last_sent_valid = 1;      /* out in full: safe to dedup against */
}

static void send_frame(void) {
    /* Finish an in-flight packet before building a new one. */
    if (dz.tx_active) {
        deliver();
        return;
    }

    dazzler_msg_t msg;
    msg.magic   = 'D';
    msg.version = 1;
    msg.enable  = dz.enable;
    msg.mode    = dz.mode;
    msg.fbbase  = dz.fbbase;
    for (int i = 0; i < 2048; i++) {
        msg.framebuffer[i] = mem_read((uint16_t)(dz.fbbase + i));
    }

    /* Nothing changed - enable, mode, base and every pixel - so the
     * display already shows exactly this. Say nothing. */
    if (dz.last_sent_valid && memcmp(&msg, &dz.last_sent, sizeof msg) == 0)
        return;

    dz.last_sent       = msg;
    dz.last_sent_valid = 0;
    dz.tx_active       = 1;
    dz.pending_off     = 0;
    deliver();
}

/* --------------------------------------------------------- card callbacks */

static void dazzler_tick(void) {
    if (!dz.host) return;  /* no display configured */

    DWORD now = GetTickCount();

    if (!dz.connected) {
        /* Three sub-states, all non-blocking:
         *   1. sock valid, not connected = attempt in flight — poll it.
         *   2. sock invalid, 1s since last attempt = start a new one.
         *   3. sock invalid, too soon = wait.
         * None of these can block for more than a syscall's worth of
         * work, so CP/M never stalls when the display is absent. */
        if (dz.sock != INVALID_SOCKET) {
            poll_connect();
        }
        if (dz.sock == INVALID_SOCKET &&
            now - dz.last_reconnect_ms >= 1000) {
            dz.last_reconnect_ms = now;
            start_connect();
        }
        return;
    }

    /* Liveness. The old unconditional 30 Hz push doubled as the only
     * check that the display was still there: a dead peer surfaced as a
     * send() error. Now that an unchanged screen sends nothing, a
     * display that dies while the picture is static would otherwise go
     * unnoticed indefinitely - cpmemu would still believe it was
     * connected and never re-enter the reconnect path, so restarting
     * dazzler-display would leave it sitting unconnected.
     *
     * The display is receive-only, so anything readable on this socket
     * can only be a close (FIN -> 0) or an error. Polling for it costs
     * nothing and is prompter than the old scheme, which had to wait for
     * a send to fail. */
    if (!poll_peer_alive()) return;

    /* ~30Hz cadence. Send state regardless of enable so the display
     * sees disable transitions promptly and can blank the window. */
    if (now - dz.last_frame_ms < 33) return;
    dz.last_frame_ms = now;
    send_frame();
}

static void dazzler_reset(void) {
    /* Real DAZZLER resets with enable=0 (no video) on power-up. */
    dz.enable = 0;
    dz.mode   = 0;
    dz.fbbase = 0;
    /* Connection stays up across CPU reset. */
}

static void dazzler_shutdown(void) {
    close_socket();
}

void dazzler_get_state(int *enable, uint16_t *fbbase, uint8_t *mode) {
    if (enable) *enable = dz.enable ? 1 : 0;
    if (fbbase) *fbbase = dz.fbbase;
    if (mode)   *mode   = dz.mode;
}

/* Snapshot: just the writable bus-visible registers (enable + mode +
 * fbbase). The framebuffer itself lives in g_mem and is already
 * captured in ram.bin. Socket / connection state and warned_unreach
 * are transient and re-established on the next tick. */
#define DAZZLER_SNAPSHOT_VERSION 1

static void dazzler_serialize(FILE *f) {
    fputc(DAZZLER_SNAPSHOT_VERSION & 0xFF, f);
    fputc((DAZZLER_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(dz.enable ? 1 : 0, f);
    fputc(dz.mode, f);
    fputc(dz.fbbase & 0xFF, f);
    fputc((dz.fbbase >> 8) & 0xFF, f);
}

static void dazzler_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != DAZZLER_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "dazzler: snapshot version %d unsupported; state unchanged\n",
            version);
        return;
    }
    int en   = fgetc(f);
    int mode = fgetc(f);
    int blo  = fgetc(f);
    int bhi  = fgetc(f);
    if (en < 0 || mode < 0 || blo < 0 || bhi < 0) return;
    dz.enable = en ? 1 : 0;
    dz.mode   = (uint8_t)mode;
    dz.fbbase = (uint16_t)(blo | (bhi << 8));
}

static s100_card_t dazzler_card = {
    .name        = "Cromemco DAZZLER",
    .reset       = dazzler_reset,
    .shutdown    = dazzler_shutdown,
    .port_in     = dazzler_port_in,
    .port_out    = dazzler_port_out,
    .tick        = dazzler_tick,
    .serialize   = dazzler_serialize,
    .deserialize = dazzler_deserialize,
};

/* ----------------------------------------------------------------- init */

void dazzler_init(const char *host, uint16_t port, uint8_t base) {
    memset(&dz, 0, sizeof dz);
    dz_base = base;
    dz.sock = INVALID_SOCKET;
    dz.start_tick_ms = GetTickCount();
    if (host) {
        size_t hl = strlen(host);
        dz.host = (char *)malloc(hl + 1);
        if (dz.host) memcpy(dz.host, host, hl + 1);
        dz.port_tcp = port ? port : 13750;
    }

    uint8_t ports[2] = { base, (uint8_t)(base + 1) };
    s100_register(&dazzler_card, ports, (int)sizeof ports, 0, 0);
    if (base != 0x0E)
        log_status("dazzler: strapped at %02X/%02X (stock software expects "
                   "0E/0F)\n", base, (uint8_t)(base + 1));

    if (dz.host) {
        log_status("dazzler: card registered, display target %s:%d\n",
                dz.host, dz.port_tcp);
    } else {
        log_status("dazzler: card registered, no display configured\n");
    }
    trace_printf("DAZZLER: init host=%s port=%d",
                 dz.host ? dz.host : "(none)", (int)dz.port_tcp);
}
