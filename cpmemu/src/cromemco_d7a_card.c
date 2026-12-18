#include "cromemco_d7a_card.h"
#include "s100.h"
#include "config.h"
#include "io.h"          /* io_add_wait - 5us analog settling delay */
#include "trace.h"

#include <stdio.h>
#include <string.h>

/* winsock2.h must come before windows.h. */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>     /* GetTickCount for reconnect backoff */
#endif
#include "plat.h"

/* ======================================================================
 * Cromemco D+7A I/O card.
 *
 * Phase C7.4: TCP client to d7a-player. Forwards every port write
 * as a typed event over the wire; receives DIGITAL_IN / ANALOG_IN
 * messages from the player to update the read-side state. No audio
 * mixing - that's the player's job (D7A_CARD.md Section 8).
 *
 * Wire framing matches sound-player's convention:
 *   [u16 BE length][type byte][payload bytes]   length covers type+payload
 *
 * Frame types:
 *   01  RESET         (no payload)              cpmemu -> player
 *   02  DIGITAL_OUT   (u8 byte)                 cpmemu -> player
 *   03  DIGITAL_IN    (u8 byte)                 player -> cpmemu
 *   04  ANALOG_OUT    (u8 chan 1-7, u8 byte)    cpmemu -> player
 *   05  ANALOG_IN     (u8 chan 1-7, u8 byte)    player -> cpmemu
 *   06  HELLO         (u16 BE version)          bidirectional
 *
 * Real-time considerations (NOT shared with sound.c which is event-
 * trigger):
 *   - Reconnect with backoff. Never try to connect on every port_out;
 *     PLAYZ80 produces ~8000 writes/sec and a per-write connect()
 *     would freeze the CPU loop when the player is offline.
 *   - Short send timeout. A 1s stall on send = 8000 lost samples
 *     and audible silence. Use a tight SO_SNDTIMEO so a stuck
 *     player can't take cpmemu down.
 *   - Silent drop on send failure. Close the socket; the next tick's
 *     backoff window decides when to retry. Audio glitches > a CPU
 *     stall any day.
 * ====================================================================== */

#define D7A_NUM_ANALOG   7
#define D7A_PROTO_VERSION 1

#define FRAME_RESET        0x01
#define FRAME_DIGITAL_OUT  0x02
#define FRAME_DIGITAL_IN   0x03
#define FRAME_ANALOG_OUT   0x04
#define FRAME_ANALOG_IN    0x05
#define FRAME_HELLO        0x06

/* Real D+7A hardware imposes a 5us settling delay on every analog
 * port access. At 4 MHz, 5us = 20 T-states. See D7A_CARD.md §6. */
#define D7A_ANALOG_WAIT_TSTATES 20

/* Don't try to connect more often than this when the player is
 * offline. 2 seconds: tight enough that a player started after
 * cpmemu picks up the connection quickly, loose enough that a
 * permanently-absent player doesn't burn CPU on connect() syscalls. */
#define D7A_RECONNECT_BACKOFF_MS 2000

static uint8_t g_port_base = 0x18;

/* Write side - last byte CPU wrote to each DAC / digital port.
 * Updated on port_out; also resent to the player on (re)connect so
 * widgets resync. */
static uint8_t g_digital_out;
static uint8_t g_analog_out[D7A_NUM_ANALOG];

/* Read side - what the CPU will see on port_in. Player drives these
 * via DIGITAL_IN / ANALOG_IN frames; defaults stand in until a
 * player connects and pushes values. */
static uint8_t g_digital_in_default = 0x00;
static uint8_t g_analog_in_default  = 0x80;     /* mid-voltage for bipolar */
static uint8_t g_digital_in;
static uint8_t g_analog_in[D7A_NUM_ANALOG];

/* TCP target for the player. */
static char     tcp_host_name[128] = "127.0.0.1";
static uint16_t tcp_host_port      = 13753;

static SOCKET   sock = INVALID_SOCKET;
static SOCKET   pending = INVALID_SOCKET;   /* connect() in progress */
static int      wsa_started = 0;
static uint8_t  rx_buf[256];
static size_t   rx_len = 0;
static DWORD    last_connect_ms = 0;
static int      ever_tried_connect = 0;

/* Forward decl for resync. */
static int send_frame(uint8_t type, const uint8_t *payload, size_t plen);

/* ---- Socket helpers ---------------------------------------------------- */

static void sock_close(void) {
    if (sock != INVALID_SOCKET) {
        closesocket(sock);
        sock = INVALID_SOCKET;
    }
    rx_len = 0;
    /* Read-side state falls back to defaults on disconnect - matches
     * "no player attached" semantics from D7A_CARD.md §10. */
    g_digital_in = g_digital_in_default;
    for (int i = 0; i < D7A_NUM_ANALOG; i++) g_analog_in[i] = g_analog_in_default;
}

/* The connection is up: back to a blocking socket (the send path relies
 * on SO_SNDTIMEO), then the resync burst. */
static void connected(SOCKET s) {
    u_long nb = 0;
    ioctlsocket(s, FIONBIO, &nb);

    /* Tight send timeout - a stuck player must not stall an 8 kHz
     * sample stream. 50ms is plenty for localhost and short enough
     * to drop into a visible glitch rather than a long pause. */
    DWORD tmo = 50;
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof tmo);

    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);

    sock = s;
    rx_len = 0;
    trace_printf("D7A: connected to %s:%u", tcp_host_name, (unsigned)tcp_host_port);

    /* Resync burst: HELLO + current DAC + digital state so the player
     * starts with our view rather than nothing. Per D7A_CARD.md §11. */
    uint8_t hello[2] = {
        (uint8_t)(D7A_PROTO_VERSION >> 8),
        (uint8_t)(D7A_PROTO_VERSION & 0xFF),
    };
    send_frame(FRAME_HELLO, hello, sizeof hello);
    send_frame(FRAME_DIGITAL_OUT, &g_digital_out, 1);
    for (int i = 0; i < D7A_NUM_ANALOG; i++) {
        uint8_t pay[2] = { (uint8_t)(i + 1), g_analog_out[i] };
        send_frame(FRAME_ANALOG_OUT, pay, sizeof pay);
    }
}

/* Start a connection. Non-blocking: a blocking connect() to a closed port
 * on Windows takes about 2 s to fail, which froze the whole emulator on
 * every retry while d7a-player wasn't running (0.02 MHz effective).
 * Returns 0 if connected at once, else -1 (in progress, or failed). */
static int do_connect(void) {
    sock_close();
    last_connect_ms = GetTickCount();
    ever_tried_connect = 1;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return -1;

    struct addrinfo hints = {0};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char portstr[16];
    snprintf(portstr, sizeof portstr, "%u", (unsigned)tcp_host_port);
    struct addrinfo *ai = NULL;
    if (getaddrinfo(tcp_host_name, portstr, &hints, &ai) != 0 || ai == NULL) {
        closesocket(s);
        return -1;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    int rc = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
    freeaddrinfo(ai);
    if (rc == 0) { connected(s); return 0; }
    if (WSAGetLastError() == WSAEWOULDBLOCK) { pending = s; return -1; }
    closesocket(s);
    return -1;
}

/* A connect() in progress: 0 once it is up, -1 while waiting or refused
 * (the backoff window from do_connect then applies). */
static int poll_pending(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(pending, &wr); FD_SET(pending, &ex);
    struct timeval tv = {0, 0};
    if (select(PLAT_NFDS(pending), NULL, &wr, &ex, &tv) <= 0) return -1;     /* still going */
    SOCKET s = pending;
    pending = INVALID_SOCKET;
    int err = 0;
    socklen_t len = (socklen_t)sizeof err;
    if (FD_ISSET(s, &wr) &&
        getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 && err == 0) {
        connected(s);
        return 0;
    }
    closesocket(s);                                          /* refused */
    return -1;
}

/* Lazy connect with backoff. Returns 0 if a usable socket exists. */
static int ensure_connected(void) {
    if (sock != INVALID_SOCKET) return 0;
    if (pending != INVALID_SOCKET) return poll_pending();
    DWORD now = GetTickCount();
    if (ever_tried_connect &&
        (DWORD)(now - last_connect_ms) < D7A_RECONNECT_BACKOFF_MS) {
        return -1;  /* still within backoff window */
    }
    return do_connect();
}

static int sock_send_all(const uint8_t *buf, size_t len) {
    while (len > 0) {
        int n = send(sock, (const char *)buf, (int)len, 0);
        if (n <= 0) {
            /* On any error - including the short SO_SNDTIMEO above -
             * close the socket and let the backoff window decide when
             * to retry. */
            sock_close();
            return -1;
        }
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

static int send_frame(uint8_t type, const uint8_t *payload, size_t plen) {
    if (ensure_connected() != 0) return -1;
    uint16_t length = (uint16_t)(1 + plen);
    uint8_t header[3] = {
        (uint8_t)(length >> 8),
        (uint8_t)(length & 0xFF),
        type,
    };
    if (sock_send_all(header, 3) != 0) return -1;
    if (plen > 0 && sock_send_all(payload, plen) != 0) return -1;
    return 0;
}

/* ---- Receive --------------------------------------------------------- */

static void apply_frame(uint8_t type, const uint8_t *payload, size_t plen) {
    switch (type) {
    case FRAME_DIGITAL_IN:
        if (plen == 1) {
            g_digital_in = payload[0];
            trace_printf("D7A: DIGITAL_IN <- %02X", (unsigned)payload[0]);
        }
        break;
    case FRAME_ANALOG_IN:
        if (plen == 2 && payload[0] >= 1 && payload[0] <= D7A_NUM_ANALOG) {
            g_analog_in[payload[0] - 1] = payload[1];
            trace_printf("D7A: ANALOG_IN ch=%u <- %02X",
                         (unsigned)payload[0], (unsigned)payload[1]);
        }
        break;
    case FRAME_HELLO:
        trace_printf("D7A: HELLO from player");
        break;
    default:
        trace_printf("D7A: unknown player frame type=%02X plen=%zu",
                     (unsigned)type, plen);
        break;
    }
}

static void drain_frames(void) {
    size_t off = 0;
    while (rx_len - off >= 2) {
        uint16_t length = (uint16_t)((rx_buf[off] << 8) | rx_buf[off + 1]);
        if (length == 0 || length > 64) {
            /* Malformed frame - drop the connection. */
            sock_close();
            return;
        }
        if (rx_len - off < (size_t)(2 + length)) break;  /* not yet complete */
        uint8_t type = rx_buf[off + 2];
        const uint8_t *payload = &rx_buf[off + 3];
        size_t plen = length - 1;
        apply_frame(type, payload, plen);
        off += 2 + length;
    }
    if (off > 0) {
        memmove(rx_buf, rx_buf + off, rx_len - off);
        rx_len -= off;
    }
}

static void recv_pump(void) {
    if (sock == INVALID_SOCKET) return;

    /* Non-blocking poll via select. */
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(sock, &rd);
    struct timeval tv = {0, 0};
    int n = select(PLAT_NFDS(sock), &rd, NULL, NULL, &tv);
    if (n <= 0) return;

    if (rx_len >= sizeof rx_buf) {
        /* Buffer full and no progress - drop the connection. */
        sock_close();
        return;
    }
    int got = recv(sock, (char *)(rx_buf + rx_len),
                   (int)(sizeof rx_buf - rx_len), 0);
    if (got <= 0) {
        sock_close();
        return;
    }
    rx_len += (size_t)got;
    drain_frames();
}

/* ---- Port dispatch ---------------------------------------------------- */

static uint8_t d7a_port_in(uint8_t port) {
    uint8_t off = (uint8_t)(port - g_port_base);
    if (off == 0) return g_digital_in;
    if (off <= D7A_NUM_ANALOG) {
        io_add_wait(D7A_ANALOG_WAIT_TSTATES);
        return g_analog_in[off - 1];
    }
    return 0xFF;
}

static void d7a_port_out(uint8_t port, uint8_t val) {
    uint8_t off = (uint8_t)(port - g_port_base);
    if (off == 0) {
        g_digital_out = val;
        send_frame(FRAME_DIGITAL_OUT, &val, 1);
        return;
    }
    if (off <= D7A_NUM_ANALOG) {
        io_add_wait(D7A_ANALOG_WAIT_TSTATES);
        g_analog_out[off - 1] = val;
        uint8_t pay[2] = { off, val };  /* channel 1..7, value */
        send_frame(FRAME_ANALOG_OUT, pay, sizeof pay);
        return;
    }
}

static void d7a_reset(void) {
    g_digital_out = 0;
    memset(g_analog_out, 0x80, sizeof g_analog_out);  /* bipolar silence */
    g_digital_in = g_digital_in_default;
    for (int i = 0; i < D7A_NUM_ANALOG; i++) g_analog_in[i] = g_analog_in_default;
    if (sock != INVALID_SOCKET) {
        send_frame(FRAME_RESET, NULL, 0);
        /* Also resync state - we just zeroed g_analog_out so the
         * player sees our reset position. */
        send_frame(FRAME_DIGITAL_OUT, &g_digital_out, 1);
        for (int i = 0; i < D7A_NUM_ANALOG; i++) {
            uint8_t pay[2] = { (uint8_t)(i + 1), g_analog_out[i] };
            send_frame(FRAME_ANALOG_OUT, pay, sizeof pay);
        }
    }
}

static void d7a_tick(void) {
    /* Drive (re)connect attempts via tick too, not just lazy-on-
     * port_out. A read-only workload (CPU only does IN A,(19h)
     * to read ADC values, never writes) would otherwise never
     * open the TCP socket and never see the player's ANALOG_IN
     * frames. ensure_connected has its own backoff window so
     * polling here is cheap when the player is offline. */
    ensure_connected();
    recv_pump();
}

static void d7a_shutdown(void) {
    sock_close();
    if (pending != INVALID_SOCKET) { closesocket(pending); pending = INVALID_SOCKET; }
    if (wsa_started) {
        WSACleanup();
        wsa_started = 0;
    }
}

/* Snapshot format: 2-byte version header + 16 bytes of state
 * (digital_out, digital_in, 7x analog_out, 7x analog_in). port_base
 * intentionally NOT serialized - it's a startup-config decision
 * driven by the current CNF, not state-machine state to restore. */
#define D7A_SNAPSHOT_VERSION 1

static void d7a_serialize(FILE *f) {
    fputc(D7A_SNAPSHOT_VERSION & 0xFF, f);
    fputc((D7A_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(g_digital_out, f);
    fputc(g_digital_in,  f);
    for (int i = 0; i < D7A_NUM_ANALOG; i++) fputc(g_analog_out[i], f);
    for (int i = 0; i < D7A_NUM_ANALOG; i++) fputc(g_analog_in[i],  f);
}

static void d7a_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != D7A_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "d7a: snapshot version %d unsupported; state unchanged\n",
            version);
        return;
    }
    int dout = fgetc(f);
    int din  = fgetc(f);
    if (dout < 0 || din < 0) return;
    uint8_t a_out[D7A_NUM_ANALOG];
    uint8_t a_in[D7A_NUM_ANALOG];
    for (int i = 0; i < D7A_NUM_ANALOG; i++) {
        int v = fgetc(f);
        if (v < 0) return;
        a_out[i] = (uint8_t)v;
    }
    for (int i = 0; i < D7A_NUM_ANALOG; i++) {
        int v = fgetc(f);
        if (v < 0) return;
        a_in[i] = (uint8_t)v;
    }
    /* All-or-nothing apply: only commit after every byte read OK,
     * so a truncated snapshot leaves the live card untouched. */
    g_digital_out = (uint8_t)dout;
    g_digital_in  = (uint8_t)din;
    memcpy(g_analog_out, a_out, sizeof a_out);
    memcpy(g_analog_in,  a_in,  sizeof a_in);

    /* If a player is connected, push the restored OUT state so its
     * LEDs / audio mix engine reflect the restored values. (The
     * player's UI inputs - slider positions, buttons - live in the
     * player process and aren't part of cpmemu's snapshot. On
     * reconnect the player will re-push them via its accept-time
     * resync.) */
    if (sock != INVALID_SOCKET) {
        send_frame(FRAME_DIGITAL_OUT, &g_digital_out, 1);
        for (int i = 0; i < D7A_NUM_ANALOG; i++) {
            uint8_t pay[2] = { (uint8_t)(i + 1), g_analog_out[i] };
            send_frame(FRAME_ANALOG_OUT, pay, sizeof pay);
        }
    }
}

static s100_card_t d7a_card = {
    /* "D+7AIO" not "D+7A I/O" - the slash in I/O would make
     * fopen("card-Cromemco D+7A I/O.bin", "w") try to traverse a
     * non-existent "card-Cromemco D+7A I/" directory. Cromemco
     * marketed the card as "D+7AIO" anyway. */
    .name        = "Cromemco D+7AIO",
    .port_in     = d7a_port_in,
    .port_out    = d7a_port_out,
    .reset       = d7a_reset,
    .tick        = d7a_tick,
    .shutdown    = d7a_shutdown,
    .serialize   = d7a_serialize,
    .deserialize = d7a_deserialize,
};

void cromemco_d7a_card_init(uint8_t port_base) {
    g_port_base = port_base;

    /* WSAStartup is refcount-friendly - sound.c and fif.c may have
     * also called it. Each successful call needs a matching cleanup. */
    if (!wsa_started) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
            wsa_started = 1;
        } else {
            fprintf(stderr, "d7a: WSAStartup failed\n");
        }
    }

    /* Read CNF-provided TCP target. Defaults are 127.0.0.1:13753. */
    if (g_config.d7a_host && *g_config.d7a_host) {
        snprintf(tcp_host_name, sizeof tcp_host_name, "%s", g_config.d7a_host);
    }
    if (g_config.d7a_port_tcp > 0) {
        tcp_host_port = (uint16_t)g_config.d7a_port_tcp;
    }
    g_digital_in_default = g_config.d7a_dig_in_default;

    d7a_reset();

    uint8_t ports[8];
    for (int i = 0; i < 8; i++) ports[i] = (uint8_t)(port_base + i);
    s100_register(&d7a_card, ports, sizeof ports, 0, 0);

    /* CPU_SPEED=4 warning per D7A_CARD.md §5. Audio playback at
     * unlimited CPU produces samples way too fast and the player
     * will play them at the wrong pitch. */
    if (g_config.cpu_speed_mhz == 0) {
        fprintf(stderr,
            "d7a: CPU_SPEED is unlimited - analog port timing will be wrong.\n"
            "     For real-time audio set CPU_SPEED = 4 in your profile.\n");
    }

    log_status("d7a: port base=%02X player=%s:%u (will connect lazily)\n",
               port_base, tcp_host_name, (unsigned)tcp_host_port);
}
