#include "dazzler.h"
#include "s100.h"
#include "memory.h"
#include "cpu.h"
#include "trace.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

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
} dazzler_t;

static dazzler_t dz;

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
    if (port == 0x0E) {
        /* bit 7 mirrors enable, bit 6 = active-scan flag. Other bits 0. */
        uint8_t v = vsync_bit();
        if (dz.enable) v |= 0x80;
        return v;
    }
    if (port == 0x0F) {
        /* No documented read-side semantics; return last written mode. */
        return dz.mode;
    }
    return 0xFF;
}

static void dazzler_port_out(uint8_t port, uint8_t val) {
    if (port == 0x0E) {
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
    if (port == 0x0F) {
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
}

/* Warn once per disconnection, then stay quiet on repeated retries. */
static void warn_unreach(void) {
    if (!dz.warned_unreach) {
        fprintf(stderr, "dazzler: cannot reach display at %s:%d (will retry)\n",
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
    int n = select(0, NULL, &wr, &ex, &tv);
    if (n <= 0) return;                /* still pending — or select error */

    if (FD_ISSET(dz.sock, &ex)) {
        warn_unreach();
        close_socket();
        return;
    }
    if (FD_ISSET(dz.sock, &wr)) {
        int sockerr = 0;
        int len = (int)sizeof sockerr;
        if (getsockopt(dz.sock, SOL_SOCKET, SO_ERROR,
                       (char *)&sockerr, &len) == 0 && sockerr == 0) {
            dz.connected      = 1;
            dz.warned_unreach = 0;
            trace_printf("DAZZLER: connected to %s:%d", dz.host, dz.port_tcp);
            return;
        }
        /* Writable but with a pending error — connect failed. */
        warn_unreach();
        close_socket();
    }
}

static void send_frame(void) {
    dazzler_msg_t msg;
    msg.magic   = 'D';
    msg.version = 1;
    msg.enable  = dz.enable;
    msg.mode    = dz.mode;
    msg.fbbase  = dz.fbbase;
    for (int i = 0; i < 2048; i++) {
        msg.framebuffer[i] = mem_read((uint16_t)(dz.fbbase + i));
    }

    int rc = send(dz.sock, (const char *)&msg, sizeof msg, 0);
    if (rc == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK) {
            /* Display isn't keeping up — drop this frame. Not an error. */
            return;
        }
        /* Real failure: display gone. Drop connection, let tick retry. */
        trace_printf("DAZZLER: send failed, err=%d, dropping display", err);
        fprintf(stderr, "dazzler: display disconnected (err %d)\n", err);
        close_socket();
        return;
    }
    /* Partial sends on a non-blocking socket are technically possible but
     * unlikely for 2KB. Accept whatever went; the next frame overwrites. */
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

void dazzler_init(const char *host, uint16_t port) {
    memset(&dz, 0, sizeof dz);
    dz.sock = INVALID_SOCKET;
    dz.start_tick_ms = GetTickCount();
    if (host) {
        size_t hl = strlen(host);
        dz.host = (char *)malloc(hl + 1);
        if (dz.host) memcpy(dz.host, host, hl + 1);
        dz.port_tcp = port ? port : 13750;
    }

    static const uint8_t ports[] = { 0x0E, 0x0F };
    s100_register(&dazzler_card, ports, (int)sizeof ports, 0, 0);

    if (dz.host) {
        log_status("dazzler: card registered, display target %s:%d\n",
                dz.host, dz.port_tcp);
    } else {
        log_status("dazzler: card registered, no display configured\n");
    }
    trace_printf("DAZZLER: init host=%s port=%d",
                 dz.host ? dz.host : "(none)", (int)dz.port_tcp);
}
