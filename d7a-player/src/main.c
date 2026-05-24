/*
 * d7a-player - sibling process for the Cromemco D+7A I/O card.
 *
 * cpmemu's cromemco_d7a_card sends ANALOG_OUT / DIGITAL_OUT / etc.
 * messages over TCP to this process; we render them as audio
 * (analog channels mixed and played live), digital-port LEDs, and
 * an analog-input slider widget. See D7A_CARD.md for the full
 * design and wire protocol.
 *
 * Phase C7.3 (this file) is the *skeleton*: TCP listener on
 * port 13753, accepts one client at a time, hex-dumps every byte
 * received to stdout. No protocol parsing, no SDL3, no audio device
 * yet. Lets us validate that the cpmemu side will eventually be
 * able to connect and stream bytes; the C7.4 commit adds the wire
 * protocol framing on top of this skeleton and C7.5 adds SDL3
 * audio output.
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

static SOCKET g_listener = INVALID_SOCKET;
static volatile LONG g_shutdown = 0;

static BOOL WINAPI console_ctrl_handler(DWORD ctrl) {
    if (ctrl == CTRL_C_EVENT || ctrl == CTRL_BREAK_EVENT ||
        ctrl == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_shutdown, 1);
        /* Closing the listening socket wakes accept() so the main
         * loop can observe g_shutdown and exit cleanly. */
        if (g_listener != INVALID_SOCKET) closesocket(g_listener);
        return TRUE;
    }
    return FALSE;
}

static void hex_dump(const uint8_t *buf, int n) {
    /* Compact one-line-per-16-byte dump. Suitable for the small
     * message volumes C7.3-C7.4 produce; C7.5+ will replace this
     * with audio-device output and per-message decode. */
    for (int off = 0; off < n; off += 16) {
        printf("  %04X  ", off);
        for (int i = 0; i < 16; i++) {
            if (off + i < n) printf("%02X ", buf[off + i]);
            else             printf("   ");
        }
        printf(" |");
        for (int i = 0; i < 16 && off + i < n; i++) {
            uint8_t c = buf[off + i];
            printf("%c", (c >= 0x20 && c < 0x7F) ? c : '.');
        }
        printf("|\n");
    }
    fflush(stdout);
}

static int serve_client(SOCKET client) {
    uint8_t buf[1024];
    for (;;) {
        if (g_shutdown) return 0;
        int n = recv(client, (char *)buf, sizeof buf, 0);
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
        printf("[%d bytes]\n", n);
        hex_dump(buf, n);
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

    /* Allow quick rebind after a restart. */
    int yes = 1;
    setsockopt(g_listener, SOL_SOCKET, SO_REUSEADDR,
               (const char *)&yes, sizeof yes);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  /* 127.0.0.1 only */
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
    printf("d7a-player: phase C7.3 skeleton - hex-dump only,\n");
    printf("            no protocol parsing or audio yet.\n");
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
