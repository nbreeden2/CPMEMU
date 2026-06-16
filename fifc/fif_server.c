/* fif_server.c — standalone C FIF disk server (Path B): cpmfifd.
 *
 * A drop-in replacement for fifDirSrv's --socket transport + control API:
 *   - the FIF disk wire (default 13740): cpmemu's fif.c connects here
 *   - an HTTP control API (default 8000): /reload /save /mount /unmount
 *     /timing /files /loglevel /guide  (see fif_http.c)
 * Single-threaded select() loop — FIF disk I/O and HTTP control ops serialize
 * on the one drive map, so no locks. LOCAL USE ONLY (see README.md).
 *
 * Build (MinGW):
 *   gcc -O2 -o cpmfifd.exe fif_geom.c fif_disk.c fif_image.c fif_directory.c \
 *       fif_dirfs.c fif_diskmap.c fif_wire.c fif_http.c fif_server.c -lws2_32
 * Run:
 *   cpmfifd.exe [--port N] [--http-port N] [--diskmap PATH] [-v]
 */

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fif_disk.h"
#include "fif_diskmap.h"
#include "fif_wire.h"
#include "fif_http.h"

static int g_verbose = 0;

static SOCKET make_listener(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    BOOL reuse = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof reuse);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   /* 127.0.0.1 only */
    sa.sin_port = htons((unsigned short)port);
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) != 0) { closesocket(s); return INVALID_SOCKET; }
    if (listen(s, 4) != 0) { closesocket(s); return INVALID_SOCKET; }
    return s;
}

int main(int argc, char **argv) {
    int port = 13740, http_port = 8000;
    const char *diskmap = "diskmap.json";

    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--port")      && i+1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--http-port") && i+1 < argc) http_port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--diskmap")   && i+1 < argc) diskmap = argv[++i];
        else if (!strcmp(argv[i], "--verbose") || !strcmp(argv[i], "-v")) g_verbose = 1;
        else {
            fprintf(stderr, "usage: %s [--port N] [--http-port N] [--diskmap PATH] [-v]\n", argv[0]);
            return 2;
        }
    }

    fif_drivemap_t *dm = malloc(sizeof *dm);
    if (!dm) { fprintf(stderr, "out of memory\n"); return 1; }
    fif_drivemap_init(dm);
    int nm = fif_drivemap_load_diskmap(dm, diskmap);
    if (nm < 0) fprintf(stderr, "cpmfifd: WARNING no diskmap at %s (all drives LOCAL)\n", diskmap);
    else        fprintf(stderr, "cpmfifd: %d drive(s) from %s\n", nm, diskmap);

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { fprintf(stderr, "WSAStartup failed\n"); return 1; }

    SOCKET fif_listen = make_listener(port);
    if (fif_listen == INVALID_SOCKET) { fprintf(stderr, "cpmfifd: bind FIF :%d failed\n", port); return 1; }
    SOCKET http_listen = (http_port > 0) ? make_listener(http_port) : INVALID_SOCKET;
    if (http_port > 0 && http_listen == INVALID_SOCKET)
        fprintf(stderr, "cpmfifd: WARNING bind HTTP :%d failed (control API off)\n", http_port);

    fprintf(stderr, "cpmfifd: FIF wire on 127.0.0.1:%d", port);
    if (http_listen != INVALID_SOCKET) fprintf(stderr, ", HTTP control on 127.0.0.1:%d", http_port);
    fprintf(stderr, " (Ctrl-C to stop)\n");

    SOCKET fif_client = INVALID_SOCKET;
    char rx[2048];
    size_t rxlen = 0;

    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fif_listen, &rfds);
        if (http_listen != INVALID_SOCKET) FD_SET(http_listen, &rfds);
        if (fif_client != INVALID_SOCKET)  FD_SET(fif_client, &rfds);

        if (select(0, &rfds, NULL, NULL, NULL) <= 0) continue;

        /* new FIF client (only one at a time, like the reference) */
        if (FD_ISSET(fif_listen, &rfds)) {
            SOCKET cs = accept(fif_listen, NULL, NULL);
            if (cs != INVALID_SOCKET) {
                if (fif_client != INVALID_SOCKET) closesocket(fif_client);
                BOOL nodelay = TRUE;
                setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);
                fif_client = cs; rxlen = 0;
                if (g_verbose) fprintf(stderr, "cpmfifd: FIF client connected\n");
            }
        }

        /* HTTP control request: handle fully + close */
        if (http_listen != INVALID_SOCKET && FD_ISSET(http_listen, &rfds)) {
            SOCKET hc = accept(http_listen, NULL, NULL);
            if (hc != INVALID_SOCKET) {
                fif_http_handle(hc, dm, diskmap, &g_verbose);
                closesocket(hc);
            }
        }

        /* FIF disk traffic */
        if (fif_client != INVALID_SOCKET && FD_ISSET(fif_client, &rfds)) {
            int n = recv(fif_client, rx + rxlen, (int)(sizeof rx - rxlen), 0);
            if (n <= 0) {
                closesocket(fif_client); fif_client = INVALID_SOCKET; rxlen = 0;
                if (g_verbose) fprintf(stderr, "cpmfifd: FIF client disconnected\n");
            } else {
                rxlen += (size_t)n;
                /* process every complete line in the buffer */
                for (;;) {
                    char *nl = memchr(rx, '\n', rxlen);
                    if (!nl) {
                        if (rxlen >= sizeof rx) rxlen = 0;  /* overlong: drop */
                        break;
                    }
                    size_t linelen = (size_t)(nl - rx);
                    if (linelen > 0 && rx[linelen-1] == '\r') linelen--;

                    char resp[300];
                    int rl = fif_wire_dispatch(dm, rx, linelen, resp, sizeof resp);
                    int sent = 0;
                    while (sent < rl) {
                        int s = send(fif_client, resp + sent, rl - sent, 0);
                        if (s <= 0) { closesocket(fif_client); fif_client = INVALID_SOCKET; rxlen = 0; break; }
                        sent += s;
                    }
                    if (fif_client == INVALID_SOCKET) break;

                    size_t consumed = (size_t)(nl - rx) + 1;
                    memmove(rx, rx + consumed, rxlen - consumed);
                    rxlen -= consumed;
                }
            }
        }
    }
    /* not reached */
}
