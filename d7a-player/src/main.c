/*
 * d7a-player - sibling process for the Cromemco D+7A I/O card.
 *
 * cpmemu's cromemco_d7a_card sends ANALOG_OUT / DIGITAL_OUT / etc.
 * messages over TCP to this process; we render them as audio
 * (analog channels mixed and played live), digital-port LEDs, and
 * an analog-input slider widget. See D7A_CARD.md for the full
 * design and wire protocol.
 *
 * Phase C7.4 status: framed wire-protocol decoder. Every incoming
 * frame is parsed and pretty-printed to stdout (DIGITAL_OUT 5A,
 * ANALOG_OUT ch=3 val=80, etc.). Still no audio device, no
 * widgets, no SDL3 - those land in C7.5+.
 *
 * Wire framing matches sound-player's convention:
 *   [u16 BE length][type byte][payload bytes]   length covers type+payload
 *
 * Frame types (D7A_CARD.md Section 11):
 *   01  RESET         (no payload)              cpmemu -> player
 *   02  DIGITAL_OUT   (u8 byte)                 cpmemu -> player
 *   03  DIGITAL_IN    (u8 byte)                 player -> cpmemu
 *   04  ANALOG_OUT    (u8 chan 1-7, u8 byte)    cpmemu -> player
 *   05  ANALOG_IN     (u8 chan 1-7, u8 byte)    player -> cpmemu
 *   06  HELLO         (u16 BE version)          bidirectional
 *
 * Run from a console (no GUI yet); Ctrl-C to quit.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT  13753
#define PROTO_VERSION 1

#define FRAME_RESET        0x01
#define FRAME_DIGITAL_OUT  0x02
#define FRAME_DIGITAL_IN   0x03
#define FRAME_ANALOG_OUT   0x04
#define FRAME_ANALOG_IN    0x05
#define FRAME_HELLO        0x06

static SOCKET g_listener = INVALID_SOCKET;
static volatile LONG g_shutdown = 0;

static BOOL WINAPI console_ctrl_handler(DWORD ctrl) {
    if (ctrl == CTRL_C_EVENT || ctrl == CTRL_BREAK_EVENT ||
        ctrl == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_shutdown, 1);
        if (g_listener != INVALID_SOCKET) closesocket(g_listener);
        return TRUE;
    }
    return FALSE;
}

/* Per-client state. C7.4 keeps just the parser scratch and the
 * last-known DAC table for echo/sanity logging; C7.5 will add the
 * audio device and the mix config. */
typedef struct {
    SOCKET   sock;
    uint8_t  rx_buf[256];
    size_t   rx_len;
    uint8_t  last_dac[7];
    uint8_t  last_digital;
} client_state_t;

static void apply_frame(client_state_t *c, uint8_t type,
                        const uint8_t *payload, size_t plen) {
    switch (type) {
    case FRAME_RESET:
        if (plen != 0) goto bad_len;
        printf("RESET\n");
        memset(c->last_dac, 0x80, sizeof c->last_dac);
        c->last_digital = 0;
        break;
    case FRAME_DIGITAL_OUT:
        if (plen != 1) goto bad_len;
        c->last_digital = payload[0];
        printf("DIGITAL_OUT  %02X\n", (unsigned)payload[0]);
        break;
    case FRAME_ANALOG_OUT: {
        if (plen != 2) goto bad_len;
        unsigned ch = payload[0];
        unsigned val = payload[1];
        if (ch < 1 || ch > 7) {
            printf("ANALOG_OUT   ch=%u val=%02X  ** invalid channel\n",
                   ch, val);
            break;
        }
        c->last_dac[ch - 1] = (uint8_t)val;
        /* Show signed centered value too - that's what bipolar
         * audio math will look like later. */
        int centered = (int)val - 128;
        printf("ANALOG_OUT   ch=%u val=%02X (%+4d)\n", ch, val, centered);
        break;
    }
    case FRAME_HELLO: {
        if (plen != 2) goto bad_len;
        unsigned ver = ((unsigned)payload[0] << 8) | payload[1];
        printf("HELLO        version=%u\n", ver);
        if (ver != PROTO_VERSION) {
            printf("             ** warning: player understands v%u, peer sent v%u\n",
                   (unsigned)PROTO_VERSION, ver);
        }
        break;
    }
    default:
        printf("UNKNOWN      type=%02X plen=%zu\n", (unsigned)type, plen);
        break;
    }
    fflush(stdout);
    return;
bad_len:
    printf("BAD_LEN      type=%02X plen=%zu (expected fixed payload)\n",
           (unsigned)type, plen);
    fflush(stdout);
}

static void drain_frames(client_state_t *c) {
    size_t off = 0;
    while (c->rx_len - off >= 2) {
        uint16_t length = (uint16_t)((c->rx_buf[off] << 8) | c->rx_buf[off + 1]);
        if (length == 0 || length > 64) {
            printf("** malformed length=%u, closing connection\n",
                   (unsigned)length);
            fflush(stdout);
            closesocket(c->sock);
            c->sock = INVALID_SOCKET;
            return;
        }
        if (c->rx_len - off < (size_t)(2 + length)) break;  /* incomplete */
        uint8_t type = c->rx_buf[off + 2];
        const uint8_t *payload = &c->rx_buf[off + 3];
        size_t plen = length - 1;
        apply_frame(c, type, payload, plen);
        off += 2 + length;
    }
    if (off > 0) {
        memmove(c->rx_buf, c->rx_buf + off, c->rx_len - off);
        c->rx_len -= off;
    }
}

static int serve_client(SOCKET sock) {
    client_state_t c = {0};
    c.sock = sock;
    memset(c.last_dac, 0x80, sizeof c.last_dac);

    for (;;) {
        if (g_shutdown) return 0;
        if (c.rx_len >= sizeof c.rx_buf) {
            printf("** rx buffer full with no progress, closing\n");
            return -1;
        }
        int n = recv(sock, (char *)(c.rx_buf + c.rx_len),
                     (int)(sizeof c.rx_buf - c.rx_len), 0);
        if (n == 0) {
            printf("[client closed connection]\n");
            return 0;
        }
        if (n == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEINTR || e == WSAECONNRESET) {
                printf("[client reset]\n");
                return 0;
            }
            fprintf(stderr, "recv: WSA error %d\n", e);
            return -1;
        }
        c.rx_len += (size_t)n;
        drain_frames(&c);
        /* drain_frames may have closed the socket on a malformed
         * frame - notice that and stop reading. */
        if (c.sock == INVALID_SOCKET) return -1;
    }
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT;
    if (argc > 1) {
        port = atoi(argv[1]);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "usage: %s [port]   (default %d)\n",
                    argv[0], DEFAULT_PORT);
            return 1;
        }
    }

    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }

    g_listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listener == INVALID_SOCKET) {
        fprintf(stderr, "socket: WSA error %d\n", WSAGetLastError());
        WSACleanup();
        return 1;
    }

    int yes = 1;
    setsockopt(g_listener, SOL_SOCKET, SO_REUSEADDR,
               (const char *)&yes, sizeof yes);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((u_short)port);

    if (bind(g_listener, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "bind 127.0.0.1:%d failed: WSA %d\n",
                port, WSAGetLastError());
        closesocket(g_listener);
        WSACleanup();
        return 1;
    }

    if (listen(g_listener, 1) != 0) {
        fprintf(stderr, "listen failed: WSA %d\n", WSAGetLastError());
        closesocket(g_listener);
        WSACleanup();
        return 1;
    }

    printf("d7a-player: listening on 127.0.0.1:%d\n", port);
    printf("d7a-player: phase C7.4 - framed protocol decoder,\n");
    printf("            no audio device or widgets yet.\n");
    fflush(stdout);

    while (!g_shutdown) {
        struct sockaddr_in caddr;
        int caddr_len = (int)sizeof caddr;
        SOCKET client = accept(g_listener, (struct sockaddr *)&caddr,
                               &caddr_len);
        if (client == INVALID_SOCKET) {
            if (g_shutdown) break;
            int e = WSAGetLastError();
            if (e == WSAEINTR) continue;
            fprintf(stderr, "accept: WSA error %d\n", e);
            break;
        }

        char host[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &caddr.sin_addr, host, sizeof host);
        printf("[connected from %s:%d]\n", host, ntohs(caddr.sin_port));
        fflush(stdout);

        serve_client(client);
        closesocket(client);
    }

    closesocket(g_listener);
    WSACleanup();
    printf("d7a-player: bye\n");
    return 0;
}
