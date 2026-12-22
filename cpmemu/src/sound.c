#include "sound.h"
#include "s100.h"
#include "trace.h"
#include "config.h"

#include <stdio.h>
#include <string.h>

/* winsock2.h must come before windows.h to avoid winsock.h collision */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>     /* GetTickCount for sound_query_cart's deadline */
#endif
#include "plat.h"

/* ====================================================================== */
/* Wire-protocol constants — must match SOUND_CARD.md §6.1 and the
 * Python sound-player frame codes. Length-prefixed binary frames:
 *   [u16 BE length][type byte][payload bytes]   length covers type+payload
 */
/* ====================================================================== */

/* cpmemu → player */
#define FRAME_PLAY        0x01
#define FRAME_STOP        0x02
#define FRAME_PING        0x03
#define FRAME_CART_QUERY  0x04

/* player → cpmemu */
#define FRAME_NOW_PLAYING 0x80
#define FRAME_NOW_STOPPED 0x81
#define FRAME_PONG        0x82
#define FRAME_CART_INFO   0x83

/* ====================================================================== */
/* State                                                                   */
/* ====================================================================== */

/* Bus state register. Driven by NOW_PLAYING / NOW_STOPPED frames from
 * the player; port_in returns this verbatim. Never updated speculatively
 * from a port_out write — the player is the source of truth. */
static uint8_t state = 0x00;

/* TCP target for the sound-player. */
static char     tcp_host_name[128] = "127.0.0.1";
static uint16_t tcp_host_port      = 13751;

/* TCP socket. INVALID_SOCKET when disconnected (initial, after error,
 * after explicit close on shutdown / disconnect). */
static SOCKET   sock = INVALID_SOCKET;

/* Refcount-friendly winsock init. fif.c may also call WSAStartup —
 * Winsock allows multiple inits and matches each with a WSACleanup. */
static int      wsa_started = 0;

/* Receive scratch: buffers partial frames so a recv() that returns less
 * than a full frame doesn't lose bytes. After a complete frame is
 * dispatched, the residue (bytes belonging to the next frame) is
 * memmoved down to offset 0. Sized to fit a full CART_INFO reply
 * (up to 16 slots × ~35 bytes + header ≈ 580 bytes) with headroom. */
static uint8_t  rx_buf[1024];
static size_t   rx_len = 0;

/* ====================================================================== */
/* Socket helpers                                                          */
/* ====================================================================== */

static void sock_close(void) {
    if (sock != INVALID_SOCKET) {
        closesocket(sock);
        sock = INVALID_SOCKET;
    }
    rx_len = 0;
    /* Disconnect drops state — see SOUND_CARD.md §7 ("Player connection
     * drops mid-song" / "8080 writes ... while player is offline"). */
    if (state != 0x00) {
        state = 0x00;
        trace_printf("SOUND: disconnect → state cleared");
    }
}

/* Best-effort connect. Sets sock to INVALID_SOCKET on failure. */
static int do_connect(void) {
    sock_close();

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return -1;

    /* Resolve and connect. Short send/recv timeouts so a stuck player
     * can't freeze the emulator if it disappears mid-frame. */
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
    int rc = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
    freeaddrinfo(ai);
    if (rc != 0) { closesocket(s); return -1; }

    DWORD tmo = 1000;     /* 1 s — long enough for localhost, short
                             enough that a flaky player doesn't stall
                             the emulator's tick loop. */
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof tmo);
    /* recv timeout doesn't matter — we read non-blockingly via select. */

    /* Disable Nagle so PLAY/STOP frames go out instantly. */
    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);

    sock = s;
    rx_len = 0;
    trace_printf("SOUND: connected to %s:%u", tcp_host_name, (unsigned)tcp_host_port);
    return 0;
}

/* Lazy connect: returns 0 if a usable socket exists (or was just made). */
static int ensure_connected(void) {
    if (sock != INVALID_SOCKET) return 0;
    return do_connect();
}

/* Send all bytes; close socket on any error. */
static int sock_send_all(const uint8_t *buf, size_t len) {
    while (len > 0) {
        int n = send(sock, (const char *)buf, (int)len, 0);
        if (n <= 0) { sock_close(); return -1; }
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

/* Send a length-prefixed frame: [u16 BE length][type][payload].
 * On send failure the socket is closed; caller's next activity will
 * try to reconnect. */
static int send_frame(uint8_t frame_type, const uint8_t *payload, size_t plen) {
    if (ensure_connected() != 0) return -1;
    uint16_t length = (uint16_t)(1 + plen);
    uint8_t header[3] = {
        (uint8_t)(length >> 8),
        (uint8_t)(length & 0xFF),
        frame_type,
    };
    if (sock_send_all(header, 3) != 0) return -1;
    if (plen > 0 && sock_send_all(payload, plen) != 0) return -1;
    return 0;
}

/* ====================================================================== */
/* Receive — drains any complete frames from the socket without blocking. */
/* ====================================================================== */

static void apply_frame(uint8_t type, const uint8_t *payload, size_t plen) {
    switch (type) {
    case FRAME_NOW_PLAYING:
        /* Payload is [u8 song, u8 flags] per SOUND_CARD.md §6.1.
         * Flags bit 0 = 1 ⇒ loop mode (state bit 5 set); bit 1 = 1 ⇒
         * playing the whole cart in turn (state 0101_nnnn). */
        if (plen == 2 && payload[0] < 16) {
            uint8_t mode = (uint8_t)((payload[1] & 0x02) ? 0x40
                                   : (payload[1] & 0x01) ? 0x20 : 0x00);
            state = (uint8_t)(0x10 | mode | payload[0]);
            trace_printf("SOUND: NOW_PLAYING song=%u flags=%02X → state=%02X",
                         (unsigned)payload[0], (unsigned)payload[1],
                         (unsigned)state);
        }
        break;
    case FRAME_NOW_STOPPED:
        state = 0x00;
        trace_printf("SOUND: NOW_STOPPED → state=00");
        break;
    case FRAME_PONG:
        /* Diagnostic only; no state change. */
        trace_printf("SOUND: PONG");
        break;
    default:
        trace_printf("SOUND: unknown player frame type=%02X plen=%zu",
                     (unsigned)type, plen);
        break;
    }
}

/* Pull as many complete frames out of rx_buf as are present, dispatching
 * each through apply_frame. Returns 0; rx_buf retains any partial
 * trailing frame for the next drain. */
static int drain_frames(void) {
    size_t off = 0;
    while (rx_len - off >= 2) {
        uint16_t length = (uint16_t)((rx_buf[off] << 8) | rx_buf[off + 1]);
        if (length == 0) {
            /* Malformed frame — drop the connection. The player should
             * never send a zero-length frame. */
            sock_close();
            return -1;
        }
        if (rx_len - off < (size_t)(2 + length)) break;   /* not yet complete */
        uint8_t type = rx_buf[off + 2];
        const uint8_t *payload = &rx_buf[off + 3];
        size_t plen = (size_t)(length - 1);
        apply_frame(type, payload, plen);
        off += 2 + length;
    }
    if (off > 0) {
        memmove(rx_buf, rx_buf + off, rx_len - off);
        rx_len -= off;
    }
    return 0;
}

/* Non-blocking poll: any readable bytes get pulled into rx_buf, then
 * drain_frames dispatches whichever frames are now complete. */
static void poll_recv(void) {
    if (sock == INVALID_SOCKET) return;
    for (;;) {
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(sock, &rd);
        struct timeval tv = { 0, 0 };       /* 0 = poll, no wait */
        int r = select(PLAT_NFDS(sock), &rd, NULL, NULL, &tv);
        if (r <= 0) break;                  /* nothing readable, or error */

        size_t room = sizeof rx_buf - rx_len;
        if (room == 0) {
            /* Buffer full but no complete frame fits — drop the socket
             * to recover. */
            sock_close();
            return;
        }
        int n = recv(sock, (char *)(rx_buf + rx_len), (int)room, 0);
        if (n <= 0) { sock_close(); return; }
        rx_len += (size_t)n;
    }
    drain_frames();
}

/* ====================================================================== */
/* s100_card_t callbacks                                                   */
/* ====================================================================== */

static uint8_t sound_port_in(uint8_t port) {
    (void)port;
    return state;
}

static void sound_port_out(uint8_t port, uint8_t val) {
    (void)port;

    /* Bit 7 set: ignored. 0100_nnnn: PLAY ALL - the whole cart in
     * order from song N, round and round (wire flags bit 1); other
     * values with bit 6 set (50-7F) are ignored. Otherwise bit 5 is the
     * loop modifier (only meaningful when bit 4 = 1); bit 4 is the
     * play/stop bit; bits 3..0 are the song index. */
    if (val & 0x80) return;
    if (val & 0x40) {
        uint8_t payload[2];
        if (val & 0x30) return;
        payload[0] = (uint8_t)(val & 0x0F);
        payload[1] = 0x02;
        (void)send_frame(FRAME_PLAY, payload, 2);
        return;
    }

    if (val & 0x10) {
        /* PLAY song N. The state register is NOT updated here — we wait
         * for the player's NOW_PLAYING / NOW_STOPPED ack to set it. The
         * empty-slot case is an immediate NOW_STOPPED from the player,
         * which leaves state = 0x00.
         *
         * Wire payload is [u8 song, u8 flags] per SOUND_CARD.md §6.1;
         * flags bit 0 = 1 means loop forever, 0 means play once. */
        uint8_t payload[2];
        payload[0] = (uint8_t)(val & 0x0F);
        payload[1] = (uint8_t)((val & 0x20) ? 0x01 : 0x00);
        if (send_frame(FRAME_PLAY, payload, 2) != 0) {
            /* Player offline / send failed: state stays at whatever the
             * last ack set it to (typically 0x00 after sock_close). */
            return;
        }
    } else {
        /* STOP. Bit 5 and the low nibble are "don't care" on STOP. */
        if (send_frame(FRAME_STOP, NULL, 0) != 0) {
            return;
        }
    }
}

static void sound_reset(void) {
    /* S-100 RESET broadcast (MON> RESET or cpu.reset over control protocol).
     * Send STOP best-effort and clear state. We don't disconnect — the
     * player stays connected so subsequent PLAYs work without reconnect. */
    (void)send_frame(FRAME_STOP, NULL, 0);
    state = 0x00;
}

static void sound_tick(void) {
    /* Drain any pending player frames into the state mirror. Called
     * roughly once per CPU batch (~1 ms). */
    poll_recv();
}

static void sound_shutdown(void) {
    if (sock != INVALID_SOCKET) {
        /* Best-effort STOP so the player tears down the song cleanly. */
        (void)send_frame(FRAME_STOP, NULL, 0);
    }
    sock_close();
    if (wsa_started) {
        WSACleanup();
        wsa_started = 0;
    }
}

/* One-line status string surfaced by MON> CARDS. */
static const char *sound_status(void) {
    return (sock != INVALID_SOCKET) ? "[player connected]" : "[no player]";
}

/* Snapshot: just the bus-visible state register (one byte). The
 * player socket / connection state is transient - rebound by the
 * tick callback - and not worth preserving across save/restore.
 * Any in-flight song will continue playing through the snapshot
 * (we're not telling the player to stop), and on restore the state
 * register matches whatever the snapshot recorded. */
#define SOUND_SNAPSHOT_VERSION 1

static void sound_serialize(FILE *f) {
    fputc(SOUND_SNAPSHOT_VERSION & 0xFF, f);
    fputc((SOUND_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(state, f);
}

static void sound_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f), st = fgetc(f);
    if (lo < 0 || hi < 0 || st < 0) return;
    int version = lo | (hi << 8);
    if (version != SOUND_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "sound: snapshot version %d unsupported; state unchanged\n",
            version);
        return;
    }
    state = (uint8_t)st;
}

static s100_card_t sound_card = {
    .name        = "cpmemu SOUND",
    .port_in     = sound_port_in,
    .port_out    = sound_port_out,
    .reset       = sound_reset,
    .tick        = sound_tick,
    .shutdown    = sound_shutdown,
    .status      = sound_status,
    .serialize   = sound_serialize,
    .deserialize = sound_deserialize,
};

/* ====================================================================== */
/* Cart introspection (MON> CART; SOUND_CARD.md §6.1 CART_QUERY/INFO)      */
/* ====================================================================== */

/* Parse a CART_INFO payload into out. Returns 0 on success, -1 on
 * malformed payload (truncated). out is zeroed regardless on entry. */
static int parse_cart_info(const uint8_t *payload, size_t plen,
                           sound_cart_info_t *out) {
    memset(out, 0, sizeof *out);
    if (plen < 1) return -1;
    int n = payload[0];
    if (n < 0 || n > SOUND_CART_MAX_SLOTS) return -1;
    size_t off = 1;
    for (int i = 0; i < n; i++) {
        if (plen - off < 3) return -1;
        uint8_t slot     = payload[off];
        uint8_t format   = payload[off + 1];
        uint8_t name_len = payload[off + 2];
        off += 3;
        if (plen - off < name_len) return -1;
        if (slot >= SOUND_CART_MAX_SLOTS) return -1;
        if (i >= SOUND_CART_MAX_SLOTS) return -1;
        out->slots[i].slot   = slot;
        out->slots[i].format = format;
        size_t copy_len = name_len;
        if (copy_len > SOUND_CART_NAME_MAX) copy_len = SOUND_CART_NAME_MAX;
        memcpy(out->slots[i].name, &payload[off], copy_len);
        out->slots[i].name[copy_len] = 0;
        off += name_len;
    }
    out->n_slots  = n;
    out->connected = 1;
    return 0;
}

int sound_query_cart(sound_cart_info_t *out) {
    memset(out, 0, sizeof *out);

    if (ensure_connected() != 0) return -1;
    if (send_frame(FRAME_CART_QUERY, NULL, 0) != 0) return -1;

    /* Block up to ~500ms waiting for CART_INFO. Other frames that
     * arrive in that window are dispatched normally so the state
     * mirror stays accurate. */
    DWORD deadline = GetTickCount() + 500;

    for (;;) {
        DWORD now = GetTickCount();
        if ((int32_t)(now - deadline) >= 0) return -1;   /* timeout */
        DWORD remaining = deadline - now;

        fd_set rd; FD_ZERO(&rd); FD_SET(sock, &rd);
        struct timeval tv;
        tv.tv_sec  = (long)(remaining / 1000);
        tv.tv_usec = (long)((remaining % 1000) * 1000);
        int r = select(PLAT_NFDS(sock), &rd, NULL, NULL, &tv);
        if (r <= 0) return -1;

        size_t room = sizeof rx_buf - rx_len;
        if (room == 0) { sock_close(); return -1; }
        int n = recv(sock, (char *)(rx_buf + rx_len), (int)room, 0);
        if (n <= 0) { sock_close(); return -1; }
        rx_len += (size_t)n;

        /* Drain whole frames; if one is CART_INFO, parse and return. */
        size_t off = 0;
        int got = 0;
        while (rx_len - off >= 2) {
            uint16_t length = (uint16_t)((rx_buf[off] << 8) | rx_buf[off + 1]);
            if (length == 0) { sock_close(); return -1; }
            if (rx_len - off < (size_t)(2 + length)) break;
            uint8_t type = rx_buf[off + 2];
            const uint8_t *payload = &rx_buf[off + 3];
            size_t plen = (size_t)(length - 1);
            if (type == FRAME_CART_INFO) {
                if (parse_cart_info(payload, plen, out) == 0) got = 1;
            } else {
                apply_frame(type, payload, plen);
            }
            off += 2 + length;
            if (got) break;
        }
        if (off > 0) {
            memmove(rx_buf, rx_buf + off, rx_len - off);
            rx_len -= off;
        }
        if (got) return 0;
    }
}

/* ====================================================================== */
/* Public init                                                             */
/* ====================================================================== */

void sound_init(uint8_t bus_port, const char *tcp_host, uint16_t tcp_port) {
    if (!wsa_started) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            fprintf(stderr, "sound_init: WSAStartup failed\n");
            return;
        }
        wsa_started = 1;
    }

    if (tcp_host && *tcp_host) {
        strncpy(tcp_host_name, tcp_host, sizeof tcp_host_name - 1);
        tcp_host_name[sizeof tcp_host_name - 1] = 0;
    }
    tcp_host_port = tcp_port ? tcp_port : 13751;

    uint8_t ports[1] = { bus_port };
    s100_register(&sound_card, ports, sizeof ports, 0, 0);

    /* Best-effort eager connect so the startup banner reflects whether
     * the player is up. Failure here is fine — lazy reconnect on the
     * first port_out picks up automatically. */
    int connected = (do_connect() == 0);
    log_status("sound @ %02X: %s (%s:%u)\n",
            bus_port,
            connected ? "connected to player" : "no player (will retry)",
            tcp_host_name, (unsigned)tcp_host_port);
}
