#include "bglog.h"
#include "serial_tcp.h"
#include "tty.h"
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

/* TCP serial backend — two modes, both non-blocking end-to-end:
 *
 *   CLIENT (is_listen=0): connect out to host:port as a client.
 *     Use for talking to an external TCP server (logger, modem
 *     simulator, Hercules TCP server). connect() is issued on a
 *     FIONBIO socket and completes on a later tick via
 *     select()+SO_ERROR, same pattern as dazzler.c.
 *
 *   LISTEN (is_listen=1): bind 127.0.0.1:port and accept one client.
 *     Use for letting PuTTY / teraterm / any raw-TCP terminal attach
 *     to cpmemu as the console. accept() is non-blocking; when a
 *     client disconnects, we go back to accepting.
 *
 * Both modes share the same rx/tx path:
 *   - recv() is pumped each tick into a ring buffer; rx()/rx_ready()
 *     read from the ring without ever touching the socket.
 *   - send() drops bytes on WSAEWOULDBLOCK — we're emulating a real
 *     serial line, and real UARTs discard TX when flow control is
 *     asserted.
 *
 * rx() blocks the CPU until a byte arrives, but while it spins it
 * calls tty_invoke_idle_hook() so dazzler ticks, the control
 * protocol responds, etc. */

#define RX_BUFSZ 256

typedef struct {
    serial_backend_t base;          /* vtable — must be first */
    char             name_buf[48];  /* "tcp:a.b.c.d:port" or "tcp-listen:port" */

    int              is_listen;     /* 0 = client, 1 = server */

    /* Client-mode only */
    char            *host;
    uint16_t         port_tcp;
    int              warned_unreach;
    DWORD            last_reconnect_ms;

    /* Listen-mode only */
    SOCKET           listen_sock;   /* passive listener, always open */

    /* Active connection (both modes) */
    SOCKET           sock;
    int              connected;
    /* Has this backend ever successfully connected? Used to suppress
     * repeated "connected"/"peer closed" diagnostics on reconnect
     * cycles — most network printers (Brother, HP JetDirect) close
     * idle TCP sessions and we transparently reconnect on next tx.
     * The user only cares about the *first* connect (config sanity
     * check) and persistent failures, not the routine churn that
     * would otherwise spam their CP/M console. */
    int              has_ever_connected;

    /* RX ring */
    uint8_t          rx_buf[RX_BUFSZ];
    int              rx_head;
    int              rx_tail;
    LONGLONG next_poll;      /* rx_ready: next QPC time recv() is asked */
} tcp_backend_t;

/* ----- WSA singleton init (reference-counted) -------------------------- */

static int wsa_inited = 0;
static void ensure_wsa(void) {
    if (wsa_inited) return;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) wsa_inited = 1;
}

/* ----- Ring buffer ---------------------------------------------------- */

static int ring_empty(tcp_backend_t *t) { return t->rx_head == t->rx_tail; }

static void ring_put(tcp_backend_t *t, uint8_t b) {
    int next = (t->rx_head + 1) % RX_BUFSZ;
    if (next == t->rx_tail) return;        /* full — drop, caller retries */
    t->rx_buf[t->rx_head] = b;
    t->rx_head = next;
}

static uint8_t ring_get(tcp_backend_t *t) {
    uint8_t b = t->rx_buf[t->rx_tail];
    t->rx_tail = (t->rx_tail + 1) % RX_BUFSZ;
    return b;
}

/* ----- Connection state machine -------------------------------------- */

static void warn_unreach(tcp_backend_t *t) {
    if (!t->warned_unreach) {
        bglog("%s: cannot reach %s:%u (will retry)\n",
                t->base.name, t->host, (unsigned)t->port_tcp);
        t->warned_unreach = 1;
    }
}

/* Close the active client socket. Listen-mode keeps listen_sock open
 * so the next accept() picks up immediately. */
static void close_sock(tcp_backend_t *t) {
    if (t->sock != INVALID_SOCKET) {
        closesocket(t->sock);
        t->sock = INVALID_SOCKET;
    }
    t->connected = 0;
}

/* One-time bind + listen for listen-mode backends. Leaves
 * listen_sock set and FIONBIO, ready for accept() polling from the
 * tick. On failure logs and gives up — the backend becomes a
 * functional no-op (TX drops, RX blocks forever). */
static void ensure_listening(tcp_backend_t *t) {
    if (t->listen_sock != INVALID_SOCKET) return;
    ensure_wsa();

    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) {
        fprintf(stderr, "%s: socket() failed\n", t->base.name);
        return;
    }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof yes);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  /* 127.0.0.1 only */
    addr.sin_port        = htons(t->port_tcp);
    if (bind(s, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "%s: bind(127.0.0.1:%u) failed (err %d)\n",
                t->base.name, (unsigned)t->port_tcp, WSAGetLastError());
        closesocket(s);
        return;
    }
    if (listen(s, 1) != 0) {
        fprintf(stderr, "%s: listen() failed (err %d)\n",
                t->base.name, WSAGetLastError());
        closesocket(s);
        return;
    }

    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    t->listen_sock = s;
    trace_printf("%s: listening on 127.0.0.1:%u",
                 t->base.name, (unsigned)t->port_tcp);
}

/* Non-blocking accept. If a client is pending, adopt it as the
 * active socket. Called each tick while listen-mode has no client. */
static void accept_client(tcp_backend_t *t) {
    if (t->listen_sock == INVALID_SOCKET) return;

    SOCKET c = accept(t->listen_sock, NULL, NULL);
    if (c == INVALID_SOCKET) return;   /* WSAEWOULDBLOCK — nothing pending */

    u_long nb = 1;
    ioctlsocket(c, FIONBIO, &nb);
    t->sock      = c;
    t->connected = 1;

    /* Reset the RX ring — a fresh client shouldn't inherit bytes
     * queued from a previous one. */
    t->rx_head = t->rx_tail = 0;

    trace_printf("%s: client connected", t->base.name);
}

static void start_connect(tcp_backend_t *t) {
    ensure_wsa();
    t->sock = socket(AF_INET, SOCK_STREAM, 0);
    if (t->sock == INVALID_SOCKET) return;

    u_long nb = 1;
    ioctlsocket(t->sock, FIONBIO, &nb);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(t->port_tcp);
    if (inet_pton(AF_INET, t->host, &addr.sin_addr) != 1) {
        if (!t->warned_unreach) {
            fprintf(stderr, "%s: invalid host '%s' (use dotted-quad IPv4)\n",
                    t->base.name, t->host);
            t->warned_unreach = 1;
        }
        close_sock(t);
        return;
    }

    int rc = connect(t->sock, (struct sockaddr *)&addr, sizeof addr);
    if (rc == 0) {
        t->connected      = 1;
        t->warned_unreach = 0;
        if (!t->has_ever_connected) {
            trace_printf("%s: connected to %s:%u (sync)",
                         t->base.name, t->host, (unsigned)t->port_tcp);
            t->has_ever_connected = 1;
        }
        return;
    }
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) return;     /* poll_connect finishes later */
    warn_unreach(t);
    close_sock(t);
}

static void poll_connect(tcp_backend_t *t) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(t->sock, &wr);
    FD_SET(t->sock, &ex);
    struct timeval tv = {0, 0};
    int n = select(PLAT_NFDS(t->sock), NULL, &wr, &ex, &tv);
    if (n <= 0) return;

    if (FD_ISSET(t->sock, &ex)) {
        warn_unreach(t);
        close_sock(t);
        return;
    }
    if (FD_ISSET(t->sock, &wr)) {
        int sockerr = 0;
        socklen_t len = (socklen_t)sizeof sockerr;
        if (getsockopt(t->sock, SOL_SOCKET, SO_ERROR,
                       (char *)&sockerr, &len) == 0 && sockerr == 0) {
            t->connected      = 1;
            t->warned_unreach = 0;
            if (!t->has_ever_connected) {
                trace_printf("%s: connected to %s:%u",
                             t->base.name, t->host, (unsigned)t->port_tcp);
                t->has_ever_connected = 1;
            }
            return;
        }
        warn_unreach(t);
        close_sock(t);
    }
}

/* ----- RX pump: drain the socket into the ring, once. ---------------- */

static void pump_recv(tcp_backend_t *t) {
    if (!t->connected) return;
    for (;;) {
        uint8_t buf[64];
        int got = recv(t->sock, (char *)buf, sizeof buf, 0);
        if (got > 0) {
            for (int i = 0; i < got; i++) ring_put(t, buf[i]);
            continue;
        }
        if (got == 0) {
            /* Orderly close by peer — drop and let reconnect fire.
             * Network printers do this on idle (Brother, HP, Canon
             * all close 9100 sessions after some quiet time); the
             * reconnect is automatic and the user shouldn't see
             * anything in the CP/M console. The first peer-closed is
             * worth flagging in case it indicates the remote end
             * isn't accepting our protocol; subsequent ones are part
             * of routine printer behavior. */
            if (!t->has_ever_connected) {
                trace_printf("%s: peer closed", t->base.name);
            }
            close_sock(t);
            return;
        }
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK) return;          /* nothing more ready */
        bglog("%s: recv failed (err %d), dropping\n",
                t->base.name, err);
        close_sock(t);
        return;
    }
}

/* ----- serial_backend_t vtable ---------------------------------------- */

/* A status poll with nothing buffered calls recv() at most once a
 * millisecond (as tty_rx_ready does for the console): a CP/M program
 * polling status in a tight loop would otherwise spend most of its time
 * in the system call. The per-tick pump still runs. */
static int tcp_rx_ready(serial_backend_t *b) {
    tcp_backend_t *t = (tcp_backend_t *)b;
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!ring_empty(t)) return 1;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (now.QuadPart < t->next_poll) return 0;
    t->next_poll = now.QuadPart + freq.QuadPart / 1000;
    pump_recv(t);
    return !ring_empty(t);
}

static uint8_t tcp_rx(serial_backend_t *b) {
    tcp_backend_t *t = (tcp_backend_t *)b;
    /* Block until a byte arrives, ticking the rest of the emulator
     * via the idle hook so dazzler etc. stay alive during the wait.
     * Also honor the monitor break key (Ctrl-\ in the cpmemu window):
     * pump host stdin and bail when it fires so the user can drop to
     * MON> without first typing something in the connected client. */
    while (ring_empty(t)) {
        if (tty_stop_requested()) return 0;
        if (tty_monitor_requested()) return 0;
        pump_recv(t);
        if (ring_empty(t)) {
            tty_pump_stdin();
            tty_invoke_idle_hook();
            Sleep(1);
        }
    }
    return ring_get(t);
}

static void tcp_tx(serial_backend_t *b, uint8_t val) {
    tcp_backend_t *t = (tcp_backend_t *)b;
    if (!t->connected) return;        /* quietly drop if no peer */
    int rc = send(t->sock, (const char *)&val, 1, 0);
    if (rc == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK) return;          /* peer lagging; drop */
        bglog("%s: send failed (err %d), dropping peer\n",
                t->base.name, err);
        close_sock(t);
    }
}

static void tcp_tick(serial_backend_t *b) {
    tcp_backend_t *t = (tcp_backend_t *)b;

    if (t->is_listen) {
        /* Listen mode: ensure the listener is up (one-time), then
         * either accept a new client or drain the current one. */
        ensure_listening(t);
        if (!t->connected) {
            accept_client(t);
        } else {
            pump_recv(t);
        }
        return;
    }

    /* Client mode: connect state machine + recv drain. */
    DWORD now = GetTickCount();
    if (!t->connected) {
        if (t->sock != INVALID_SOCKET) {
            poll_connect(t);
        }
        if (t->sock == INVALID_SOCKET &&
            now - t->last_reconnect_ms >= 1000) {
            t->last_reconnect_ms = now;
            start_connect(t);
        }
        return;
    }
    pump_recv(t);
}

static void tcp_shutdown(serial_backend_t *b) {
    tcp_backend_t *t = (tcp_backend_t *)b;
    close_sock(t);
    if (t->listen_sock != INVALID_SOCKET) {
        closesocket(t->listen_sock);
        t->listen_sock = INVALID_SOCKET;
    }
    free(t->host);
    t->host = NULL;
}

/* ----- Factory --------------------------------------------------------- */

/* Common vtable + socket-field initializer. Caller sets mode-specific
 * fields (host/port_tcp for client, nothing extra for listen). */
static tcp_backend_t *alloc_backend(void) {
    tcp_backend_t *t = (tcp_backend_t *)calloc(1, sizeof *t);
    if (!t) return NULL;
    t->sock        = INVALID_SOCKET;
    t->listen_sock = INVALID_SOCKET;
    t->base.rx_ready = tcp_rx_ready;
    t->base.rx       = tcp_rx;
    t->base.tx       = tcp_tx;
    t->base.tick     = tcp_tick;
    t->base.shutdown = tcp_shutdown;
    t->base.name     = t->name_buf;
    /* reset: no per-channel reset state on the wire; keep NULL. */
    return t;
}

serial_backend_t *serial_tcp_new(const char *host, uint16_t port) {
    if (!host || !*host) return NULL;
    tcp_backend_t *t = alloc_backend();
    if (!t) return NULL;

    size_t hl = strlen(host);
    t->host = (char *)malloc(hl + 1);
    if (!t->host) { free(t); return NULL; }
    memcpy(t->host, host, hl + 1);
    t->port_tcp  = port;
    t->is_listen = 0;

    snprintf(t->name_buf, sizeof t->name_buf, "tcp:%s:%u",
             host, (unsigned)port);
    return &t->base;
}

serial_backend_t *serial_tcp_listen(uint16_t port) {
    tcp_backend_t *t = alloc_backend();
    if (!t) return NULL;
    t->port_tcp  = port;
    t->is_listen = 1;

    snprintf(t->name_buf, sizeof t->name_buf, "tcp-listen:%u",
             (unsigned)port);
    /* Actual bind/listen happens lazily in tick, so a bad port
     * surfaces at the same time as other runtime errors rather than
     * blowing up io_init before the monitor banner prints. */
    return &t->base;
}
