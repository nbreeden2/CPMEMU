#include "bglog.h"
#include "serial_modem.h"
#include "tty.h"
#include "trace.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"

/* serial_modem.c — Hayes Smartmodem-compatible serial backend.
 *
 * Steps 1+2+3+4+5 scope:
 *   Step 1 — AT command parser, echo (E0/E1), result codes (V0/V1,
 *     Q0/Q1, X0..X4), S-register read/write, ATZ / AT&F resets,
 *     AT&V settings dump, ATI identification.
 *   Step 2 — Outbound dial: AF_UNSPEC getaddrinfo + non-blocking TCP
 *     connect on ATD <host[:port]>. +++ escape with guard timer
 *     (S2/S12). ATH hangs up. ATO returns to data mode. Far-end EOF
 *     emits NO CARRIER and drops to command mode. The optional `;`
 *     dial-string suffix dials and stays in command mode.
 *   Step 3 — Telnet protocol filter: incoming IAC sequences (0xFF +
 *     verb + option triples, IAC-IAC literal-FF, IAC SB ... IAC SE
 *     subnegotiation blocks) are stripped from the byte stream before
 *     it reaches the DTE. Whitelisted negotiations get accepted (BINARY
 *     bidirectional, ECHO and SGA from server); everything else is
 *     declined. Outbound 0xFF gets doubled per RFC 854.
 *   Step 4 — Inbound listener (listen=PORT URL option). Binds
 *     127.0.0.1:PORT, accepts incoming TCP as "someone calling",
 *     enters MM_RINGING and emits RING\r\n at ~4 s cadence. ATA
 *     answers manually; S0 ≥ 1 auto-answers after S0 rings. Caller-
 *     hangup before answer reverts silently to MM_COMMAND. Unanswered
 *     calls time out after 30 s. Second caller while busy is
 *     accepted-and-immediately-closed (real modems hold one call).
 *   Step 5 — Phonebook (3-column whitespace-separated file: digits,
 *     host[:port], name). Default path "modem-phonebook.txt"; override
 *     with phonebook=PATH URL option. ATD <digits> looks up the digits
 *     column (whitespace and dashes stripped from the input);
 *     ATD <name> looks up the name column case-insensitively. Reloaded
 *     fresh on S-100 RESET (mm_reset).
 *
 * See MODEM_CARD.md for the full design. */

#define CMD_LINE_MAX        256
#define TO_DTE_RING         16384  /* must be a power of 2 if you switch
                                    * the index math; current code uses
                                    * % so any size works. 16K absorbs a
                                    * typical full-screen ANSI BBS menu
                                    * (~2-4KB) plus several seconds of
                                    * follow-on data without filling. */
#define DEFAULT_RATE        2400
#define CONNECT_TIMEOUT_MS  30000
#define DIAL_HOST_MAX       128
#define RING_CADENCE_MS     4000     /* ~4 s between RING\r\n bursts */
#define ANSWER_TIMEOUT_MS   30000    /* drop unanswered inbound after 30 s */

/* Telnet protocol byte values (RFC 854/855/856/857/858). */
#define TC_IAC   0xFF
#define TC_SE    0xF0
#define TC_SB    0xFA
#define TC_WILL  0xFB
#define TC_WONT  0xFC
#define TC_DO    0xFD
#define TC_DONT  0xFE

#define TO_BINARY 0
#define TO_ECHO   1
#define TO_SGA    3

/* IAC parser states (incoming-byte filter that runs in tick()). */
typedef enum {
    IAC_IDLE,
    IAC_AFTER_IAC,        /* saw 0xFF, awaiting verb / IAC / single-byte cmd */
    IAC_AFTER_VERB,       /* saw IAC + DO/DONT/WILL/WONT, awaiting option */
    IAC_IN_SB,            /* inside IAC SB ... IAC SE subnegotiation block */
    IAC_IN_SB_AFTER_IAC   /* saw IAC inside SB, awaiting SE (or IAC for IAC IAC literal) */
} iac_state_t;

/* Phonebook entry. Three columns from the .txt file plus the parsed
 * port number. host_only is the host string with any :port stripped. */
typedef struct {
    char    *digits;     /* form-3 lookup key (digits, no whitespace) */
    char    *host_only;  /* destination host (no :port) */
    int      port;       /* parsed port, default 23 */
    char    *name;       /* form-4 lookup key (case-insensitive) */
} phonebook_entry_t;

/* Result codes per Hayes. Numeric values are the V0 numbers for the
 * codes that don't depend on connect speed. CONNECT-with-speed picks
 * its number at emit time from the configured connect_rate. */
typedef enum {
    MR_NONE        = -1,
    MR_OK          = 0,
    MR_CONNECT     = 1,
    MR_RING        = 2,
    MR_NO_CARRIER  = 3,
    MR_ERROR       = 4,
    MR_NO_DIALTONE = 6,
    MR_BUSY        = 7,
    MR_NO_ANSWER   = 8
} modem_result_t;

typedef enum {
    MM_COMMAND,         /* AT parser eats every byte */
    MM_DATA,            /* bytes go to/from the TCP socket */
    MM_RINGING          /* Step 4+: inbound caller, awaiting ATA */
} modem_mode_t;

typedef struct mm_s {
    serial_backend_t base;          /* vtable — must be first */
    char             name_buf[64];

    /* Configuration parsed from the URL options. */
    char            *phonebook_path;
    int              listen_port;
    int              connect_rate;

    /* Modem state. */
    modem_mode_t     mode;

    /* AT-set runtime parameters. */
    int              echo;
    int              quiet;
    int              verbose;
    int              x_level;
    uint8_t          s_regs[256];

    /* Command-line accumulator (command mode only). */
    char             cmd_line[CMD_LINE_MAX];
    int              cmd_len;
    int              cmd_overflow;

    /* Output ring — bytes the modem hands back to the DTE: echoed
     * input under E1, result-code strings, AT&V dumps, far-end data. */
    uint8_t          to_dte[TO_DTE_RING];
    int              to_dte_head;
    int              to_dte_tail;

    /* TCP connection. INVALID_SOCKET when idle. */
    SOCKET           sock;
    int              connected;
    char             dialed_host[DIAL_HOST_MAX];
    uint16_t         dialed_port;

    /* Escape-sequence state machine (only meaningful in MM_DATA).
     *  plus_count   — '+'es held back, not yet sent to socket
     *                 (cleared / flushed when a non-'+' byte arrives or
     *                 when escape gets cancelled).
     *  escape_armed — third '+' received; awaiting trailing guard time
     *                 of silence before completing the escape.
     *  plus_third_ms — timestamp of the third '+' (start of trailing
     *                  guard window).
     *  last_byte_ms  — timestamp of the most recent byte forwarded as
     *                  data (controls the leading guard window). */
    int              plus_count;
    int              escape_armed;
    DWORD            plus_third_ms;
    DWORD            last_byte_ms;

    /* Telnet IAC parser state (Step 3). Only meaningful while in
     * MM_DATA on a live connection; reset on hangup. */
    iac_state_t      iac_state;
    uint8_t          iac_verb;     /* DO/DONT/WILL/WONT, set in AFTER_IAC */

    /* Phonebook (Step 5). Loaded on init and reloaded on S-100 RESET. */
    phonebook_entry_t *phonebook;
    int                phonebook_count;
    int                phonebook_capacity;

    /* Inbound listen (Step 4). listen_sock stays open across calls —
     * it's the modem's "phone line", not the active session. Active
     * inbound caller borrows the same m->sock the outbound path uses;
     * MM_RINGING distinguishes "pending answer" from MM_DATA. */
    SOCKET           listen_sock;
    DWORD            ring_started_ms;
    DWORD            last_ring_ms;
    int              rings_emitted;

    /* Singly-linked list of all live modem instances. Used by
     * MON> MODEM to iterate every modem regardless of which SIO-2 /
     * 88-2SIO channel it's wired to. */
    struct mm_s     *next;
} mm_t;

static mm_t *modem_list_head = NULL;

/* ---- WSA singleton init -------------------------------------------- */

static int wsa_inited = 0;
static void ensure_wsa(void) {
    if (wsa_inited) return;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) wsa_inited = 1;
}

/* ---- Output ring ---------------------------------------------------- */

static int  ring_empty(mm_t *m) { return m->to_dte_head == m->to_dte_tail; }
static int  ring_full (mm_t *m) { return ((m->to_dte_tail + 1) % TO_DTE_RING) == m->to_dte_head; }

static void ring_put(mm_t *m, uint8_t v) {
    if (ring_full(m)) return;       /* drop on overflow — DTE is asleep */
    m->to_dte[m->to_dte_tail] = v;
    m->to_dte_tail = (m->to_dte_tail + 1) % TO_DTE_RING;
}

static uint8_t ring_get(mm_t *m) {
    if (ring_empty(m)) return 0;
    uint8_t v = m->to_dte[m->to_dte_head];
    m->to_dte_head = (m->to_dte_head + 1) % TO_DTE_RING;
    return v;
}

static void emit_string(mm_t *m, const char *s) {
    while (*s) ring_put(m, (uint8_t)*s++);
}

/* ---- Result-code emission ------------------------------------------ */

static int connect_speed_to_v0(int rate) {
    /* Hayes V0 numeric codes for CONNECT-at-speed. Anything we don't
     * recognize falls back to plain CONNECT (1). */
    switch (rate) {
        case 300:  return 1;
        case 1200: return 5;
        case 2400: return 10;
        case 9600: return 13;
        default:   return 1;
    }
}

static void emit_result(mm_t *m, modem_result_t rc) {
    if (m->quiet) return;
    if (rc == MR_NONE) return;

    static const char *verbose_names[] = {
        "OK", "CONNECT", "RING", "NO CARRIER", "ERROR",
        NULL, "NO DIALTONE", "BUSY", "NO ANSWER"
    };

    char buf[32];
    if (rc == MR_CONNECT && m->x_level >= 1) {
        if (m->verbose)
            snprintf(buf, sizeof buf, "\r\nCONNECT %d\r\n", m->connect_rate);
        else
            snprintf(buf, sizeof buf, "\r\n%d\r\n",
                     connect_speed_to_v0(m->connect_rate));
    } else if (m->verbose) {
        const char *name = (rc >= 0 && rc <= 8 && verbose_names[rc])
                             ? verbose_names[rc] : "ERROR";
        snprintf(buf, sizeof buf, "\r\n%s\r\n", name);
    } else {
        snprintf(buf, sizeof buf, "\r\n%d\r\n", (int)rc);
    }
    emit_string(m, buf);
}

/* ---- TCP socket helpers -------------------------------------------- */

static void modem_hangup(mm_t *m) {
    /* Drop the active TCP connection (if any) and reset escape state.
     * Caller is responsible for any mode change and for emitting
     * NO CARRIER if the user should see one — modem_hangup is silent
     * because not every call site (e.g. ATH) wants a result code. */
    if (m->sock != INVALID_SOCKET) {
        closesocket(m->sock);
        m->sock = INVALID_SOCKET;
    }
    m->connected     = 0;
    m->plus_count    = 0;
    m->escape_armed  = 0;
    m->iac_state     = IAC_IDLE;
    m->iac_verb      = 0;
    m->rings_emitted = 0;
    m->last_ring_ms  = 0;
    /* Note: listen_sock stays open — it's the "phone line", not the
     * active call. Closed only at mm_shutdown. */
}

/* Raw socket write — used internally for IAC negotiation responses,
 * which are themselves IAC sequences and must NOT be IAC-escaped. */
static void send_raw(mm_t *m, const uint8_t *buf, int len) {
    if (!m->connected) return;
    int rc = send(m->sock, (const char *)buf, len, 0);
    if (rc == SOCKET_ERROR) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK) return;   /* peer slow; drop */
        modem_hangup(m);
        m->mode = MM_COMMAND;
        emit_string(m, "\r\nNO CARRIER\r\n");
    }
}

static void send_iac3(mm_t *m, uint8_t verb, uint8_t opt) {
    uint8_t buf[3] = { TC_IAC, verb, opt };
    send_raw(m, buf, sizeof buf);
}

/* Forward a single DTE byte to the socket, applying telnet IAC
 * escape: a literal 0xFF gets doubled per RFC 854. Other bytes pass
 * through unchanged. All data-mode TX paths must use this so the
 * server's IAC parser stays in sync. */
static void socket_send_byte(mm_t *m, uint8_t b) {
    if (!m->connected) return;
    if (b == TC_IAC) {
        uint8_t pair[2] = { TC_IAC, TC_IAC };
        send_raw(m, pair, sizeof pair);
    } else {
        send_raw(m, &b, 1);
    }
}

/* React to a server-initiated negotiation. Whitelist what we accept;
 * decline everything else. Per RFC 854 loop-avoidance, DONT/WONT
 * receive no reply — they're informational. */
static void handle_negotiation(mm_t *m, uint8_t verb, uint8_t opt) {
    if (verb == TC_WILL) {
        if (opt == TO_ECHO || opt == TO_SGA || opt == TO_BINARY) {
            send_iac3(m, TC_DO, opt);
        } else {
            send_iac3(m, TC_DONT, opt);
        }
    } else if (verb == TC_DO) {
        if (opt == TO_BINARY) {
            send_iac3(m, TC_WILL, opt);
        } else {
            /* Includes DO ECHO — the CP/M comm program echoes
             * locally, we don't loop bytes back. */
            send_iac3(m, TC_WONT, opt);
        }
    }
    /* DONT / WONT: no reply. */
}

/* Run one received byte through the IAC state machine. Filtered
 * bytes (option triples, subnegotiation blocks) never reach the DTE
 * ring; literal 0xFF (escaped as IAC IAC by the server) does. */
static void process_recv_byte(mm_t *m, uint8_t b) {
    switch (m->iac_state) {
        case IAC_IDLE:
            if (b == TC_IAC) m->iac_state = IAC_AFTER_IAC;
            else             ring_put(m, b);
            break;

        case IAC_AFTER_IAC:
            if (b == TC_IAC) {
                /* IAC IAC = escaped literal 0xFF; passes through. */
                ring_put(m, TC_IAC);
                m->iac_state = IAC_IDLE;
            } else if (b == TC_DO || b == TC_DONT ||
                       b == TC_WILL || b == TC_WONT) {
                m->iac_verb  = b;
                m->iac_state = IAC_AFTER_VERB;
            } else if (b == TC_SB) {
                m->iac_state = IAC_IN_SB;
            } else {
                /* IAC + single-byte command (NOP/DM/BRK/IP/AO/AYT/
                 * EC/EL/GA): consume, ignore. */
                m->iac_state = IAC_IDLE;
            }
            break;

        case IAC_AFTER_VERB:
            handle_negotiation(m, m->iac_verb, b);
            m->iac_state = IAC_IDLE;
            break;

        case IAC_IN_SB:
            /* Subnegotiation payload — consume until IAC SE. */
            if (b == TC_IAC) m->iac_state = IAC_IN_SB_AFTER_IAC;
            break;

        case IAC_IN_SB_AFTER_IAC:
            if (b == TC_SE) {
                m->iac_state = IAC_IDLE;
            } else {
                /* Anything other than SE returns to consuming SB
                 * payload. (Strict RFC: only IAC SE ends a block.) */
                m->iac_state = IAC_IN_SB;
            }
            break;
    }
}

/* Resolve host (synchronous getaddrinfo) and start a non-blocking
 * connect. Returns:
 *    0  socket created. Either m->connected==1 (immediate sync
 *       success — rare on non-blocking) or connect is still pending
 *       and the caller must run wait_for_connect().
 *   -1  DNS resolution or socket creation failed. → NO ANSWER.
 *   -2  connect rejected immediately (e.g. ECONNREFUSED on a local
 *       port). → BUSY. */
static int begin_connect(mm_t *m, const char *host, uint16_t port) {
    ensure_wsa();

    /* AF_UNSPEC lets DNS return whatever's available (A or AAAA) and
     * we pick up family/protocol from the result. Forcing AF_INET as
     * a hint has been observed to fail on some Windows DNS resolver
     * paths even for hosts that have only an A record. */
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[8];
    snprintf(port_str, sizeof port_str, "%u", (unsigned)port);
    int gai = getaddrinfo(host, port_str, &hints, &res);
    if (gai != 0 || !res) {
        fprintf(stderr, "serial_modem: getaddrinfo('%s', '%s') failed: %d\n",
                host, port_str, gai);
        return -1;
    }

    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        fprintf(stderr, "serial_modem: socket() failed: %d\n",
                WSAGetLastError());
        freeaddrinfo(res);
        return -1;
    }

    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    int rc = connect(s, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);

    if (rc == 0) {
        m->sock      = s;
        m->connected = 1;
        return 0;
    }
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) {
        m->sock = s;
        return 0;
    }
    fprintf(stderr, "serial_modem: connect('%s', %u) immediate fail: %d\n",
            host, (unsigned)port, err);
    closesocket(s);
    return -2;
}

/* Spin until the connect attempt finishes, peer rejects, or we hit
 * the connect timeout. While spinning, calls the emulator idle hook
 * so dazzler / control protocol / etc. keep ticking. Honors the
 * monitor break key so the user can drop to MON> mid-dial. */
static modem_result_t wait_for_connect(mm_t *m) {
    if (m->connected) return MR_CONNECT;     /* synchronous-success path */

    DWORD start = GetTickCount();
    for (;;) {
        if (tty_stop_requested() || tty_monitor_requested()) {
            modem_hangup(m);
            return MR_NO_CARRIER;
        }

        fd_set wr, ex;
        FD_ZERO(&wr); FD_ZERO(&ex);
        FD_SET(m->sock, &wr);
        FD_SET(m->sock, &ex);
        struct timeval tv = {0, 0};
        int n = select(PLAT_NFDS(m->sock), NULL, &wr, &ex, &tv);

        if (n > 0) {
            if (FD_ISSET(m->sock, &ex)) {
                modem_hangup(m);
                return MR_BUSY;
            }
            if (FD_ISSET(m->sock, &wr)) {
                int sockerr = 0;
                socklen_t len = (socklen_t)sizeof sockerr;
                if (getsockopt(m->sock, SOL_SOCKET, SO_ERROR,
                               (char *)&sockerr, &len) == 0 && sockerr == 0) {
                    m->connected = 1;
                    return MR_CONNECT;
                }
                modem_hangup(m);
                return (sockerr == WSAECONNREFUSED) ? MR_BUSY : MR_NO_ANSWER;
            }
        }

        if (GetTickCount() - start >= CONNECT_TIMEOUT_MS) {
            modem_hangup(m);
            return MR_NO_ANSWER;
        }

        tty_pump_stdin();
        tty_invoke_idle_hook();
        Sleep(10);
    }
}

/* ---- Inbound listener (Step 4) ------------------------------------- */

/* Lazy bind+listen of the modem's "phone line" socket. Bound to
 * 127.0.0.1 only — externally-reachable inbound is out of scope
 * (matches other tcp-listen backends in this project). On bind/listen
 * failure, listen_sock stays INVALID_SOCKET — the modem becomes
 * outbound-only and the user sees a stderr complaint. */
static void ensure_listening(mm_t *m) {
    if (m->listen_port == 0) return;
    if (m->listen_sock != INVALID_SOCKET) return;

    ensure_wsa();

    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) {
        fprintf(stderr, "serial_modem: listen socket() failed: %d\n",
                WSAGetLastError());
        return;
    }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
               (const char *)&yes, sizeof yes);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port        = htons((uint16_t)m->listen_port);

    if (bind(s, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "serial_modem: bind(127.0.0.1:%d) failed: %d\n",
                m->listen_port, WSAGetLastError());
        closesocket(s);
        return;
    }
    if (listen(s, 1) != 0) {
        fprintf(stderr, "serial_modem: listen() failed: %d\n",
                WSAGetLastError());
        closesocket(s);
        return;
    }

    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    m->listen_sock = s;
    trace_printf("serial_modem: listening on 127.0.0.1:%d for inbound calls",
                 m->listen_port);
}

/* Non-blocking accept. If a caller is pending and we're idle, adopt
 * them as the active socket and enter MM_RINGING. If we're already
 * busy (in a session, dialing, or already ringing), accept and close
 * immediately — caller sees connection-then-EOF, equivalent to "busy
 * line". Real modems can only hold one call. */
static void try_accept_inbound(mm_t *m) {
    if (m->listen_sock == INVALID_SOCKET) return;

    SOCKET c = accept(m->listen_sock, NULL, NULL);
    if (c == INVALID_SOCKET) return;       /* WSAEWOULDBLOCK — idle */

    int idle = (m->mode == MM_COMMAND && !m->connected
                                      && m->sock == INVALID_SOCKET);
    if (!idle) {
        closesocket(c);
        bglog(
                "serial_modem: rejected inbound (modem busy)\n");
        return;
    }

    u_long nb = 1;
    ioctlsocket(c, FIONBIO, &nb);

    m->sock            = c;
    m->mode            = MM_RINGING;
    m->ring_started_ms = GetTickCount();
    m->last_ring_ms    = 0;       /* fire first RING immediately */
    m->rings_emitted   = 0;

    bglog_info("serial_modem: inbound caller - ringing\n");
}

/* Drive ringing state: emit RING\r\n at cadence, watch for caller
 * hangup, honor S0 auto-answer, and fail unanswered calls after the
 * answer timeout. Called from tick() while in MM_RINGING. */
static void pump_ringing(mm_t *m) {
    DWORD now = GetTickCount();

    /* Caller hung up before we answered? Peek for EOF. WSAEWOULDBLOCK
     * is normal "no data yet"; recv==0 is EOF; recv>0 is data the
     * caller queued before the line is answered (we'll consume it
     * naturally once we transition to MM_DATA — TCP buffers it). */
    char tmp;
    int  n = recv(m->sock, &tmp, 1, MSG_PEEK);
    if (n == 0 ||
        (n == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK)) {
        /* Caller dropped — silent return to command mode. No NO CARRIER
         * (there was no carrier to lose). */
        if (m->sock != INVALID_SOCKET) {
            closesocket(m->sock);
            m->sock = INVALID_SOCKET;
        }
        m->mode          = MM_COMMAND;
        m->rings_emitted = 0;
        m->last_ring_ms  = 0;
        bglog("serial_modem: caller hung up before answer\n");
        return;
    }

    /* Answer timeout */
    if (now - m->ring_started_ms >= ANSWER_TIMEOUT_MS) {
        if (m->sock != INVALID_SOCKET) {
            closesocket(m->sock);
            m->sock = INVALID_SOCKET;
        }
        m->mode          = MM_COMMAND;
        m->rings_emitted = 0;
        m->last_ring_ms  = 0;
        bglog("serial_modem: caller answer timeout\n");
        return;
    }

    /* RING cadence — first one fires immediately (last_ring_ms==0). */
    if (m->last_ring_ms == 0 ||
        (now - m->last_ring_ms) >= RING_CADENCE_MS) {
        emit_result(m, MR_RING);
        m->rings_emitted++;
        m->last_ring_ms = now;
    }

    /* S0 auto-answer */
    if (m->s_regs[0] > 0 && m->rings_emitted >= m->s_regs[0]) {
        m->connected     = 1;
        m->mode          = MM_DATA;
        m->plus_count    = 0;
        m->escape_armed  = 0;
        m->iac_state     = IAC_IDLE;
        m->iac_verb      = 0;
        m->last_byte_ms  = now;
        m->rings_emitted = 0;
        m->last_ring_ms  = 0;
        emit_result(m, MR_CONNECT);
        bglog_info("serial_modem: auto-answered after %u rings\n",
                (unsigned)m->s_regs[0]);
    }
}

/* ---- Settings reset ------------------------------------------------ */

static void modem_reset_settings(mm_t *m) {
    /* ATZ — restore profile defaults and drop any active connection. */
    modem_hangup(m);
    m->echo         = 1;
    m->quiet        = 0;
    m->verbose      = 1;
    m->x_level      = 1;
    m->mode         = MM_COMMAND;
    m->cmd_len      = 0;
    m->cmd_overflow = 0;
    m->dialed_host[0] = 0;
    m->dialed_port    = 0;
    /* Honored S-registers seeded with Hayes defaults. */
    m->s_regs[0]  = 0;          /* auto-answer disabled */
    m->s_regs[2]  = 43;         /* '+' = escape character */
    m->s_regs[12] = 50;         /* 1.0 s guard time, 20 ms units */
}

static void modem_factory_reset(mm_t *m) {
    /* AT&F — same as ATZ plus clear all S-registers (then re-seed
     * the honored ones to Hayes defaults via reset_settings). */
    memset(m->s_regs, 0, sizeof m->s_regs);
    modem_reset_settings(m);
}

/* ---- AT&V settings dump -------------------------------------------- */

static void emit_settings(mm_t *m) {
    char buf[160];
    snprintf(buf, sizeof buf,
             "\r\nE%d Q%d V%d X%d   "
             "S0:%03u S2:%03u S12:%03u   "
             "rate=%d listen=%d\r\n",
             m->echo, m->quiet, m->verbose, m->x_level,
             m->s_regs[0], m->s_regs[2], m->s_regs[12],
             m->connect_rate, m->listen_port);
    emit_string(m, buf);
}

/* ---- Phonebook ----------------------------------------------------- */

static void phonebook_clear(mm_t *m) {
    for (int i = 0; i < m->phonebook_count; i++) {
        free(m->phonebook[i].digits);
        free(m->phonebook[i].host_only);
        free(m->phonebook[i].name);
    }
    free(m->phonebook);
    m->phonebook          = NULL;
    m->phonebook_count    = 0;
    m->phonebook_capacity = 0;
}

/* Load the phonebook from disk. Default path is "modem-phonebook.txt"
 * (resolved against cpmemu's CWD); override via the phonebook=PATH URL
 * option. Missing default file is silent; missing user-specified file
 * is logged. Malformed lines are logged and skipped. Called on init and
 * again on S-100 RESET so phonebook edits don't need a cpmemu restart. */
static void phonebook_load(mm_t *m) {
    phonebook_clear(m);

    int explicit_path = (m->phonebook_path != NULL);
    const char *path  = explicit_path ? m->phonebook_path
                                      : "modem-phonebook.txt";

    FILE *f = fopen(path, "r");
    if (!f) {
        if (explicit_path) {
            fprintf(stderr, "serial_modem: phonebook '%s' not found\n", path);
        }
        return;
    }

    char line[512];
    int  lineno = 0;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        /* Strip everything from the first '#' to end of line — comment. */
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;

        /* Tokenize three whitespace-separated columns. */
        char *save  = NULL;
        char *digits = strtok_s(line,   " \t\r\n", &save);
        if (!digits) continue;                   /* blank or comment-only */
        char *target = strtok_s(NULL,   " \t\r\n", &save);
        char *name   = strtok_s(NULL,   " \t\r\n", &save);
        if (!target || !name) {
            fprintf(stderr,
                    "serial_modem: phonebook %s line %d: need 3 columns\n",
                    path, lineno);
            continue;
        }

        /* Split target on the rightmost ':' — port. */
        int   port  = 23;
        char *colon = strrchr(target, ':');
        if (colon) {
            *colon = 0;
            port = atoi(colon + 1);
            if (port < 1 || port > 65535) {
                fprintf(stderr,
                        "serial_modem: phonebook %s line %d: bad port\n",
                        path, lineno);
                continue;
            }
        }
        if (!*target) {
            fprintf(stderr,
                    "serial_modem: phonebook %s line %d: empty host\n",
                    path, lineno);
            continue;
        }

        /* Grow the array if needed. */
        if (m->phonebook_count >= m->phonebook_capacity) {
            int new_cap = m->phonebook_capacity ? m->phonebook_capacity * 2 : 16;
            phonebook_entry_t *new_arr =
                (phonebook_entry_t *)realloc(m->phonebook,
                                             (size_t)new_cap * sizeof *new_arr);
            if (!new_arr) break;
            m->phonebook          = new_arr;
            m->phonebook_capacity = new_cap;
        }

        phonebook_entry_t *e = &m->phonebook[m->phonebook_count++];
        e->digits    = _strdup(digits);
        e->host_only = _strdup(target);
        e->port      = port;
        e->name      = _strdup(name);
    }
    fclose(f);

    log_status("serial_modem: phonebook '%s' loaded (%d entries)\n",
            path, m->phonebook_count);
}

/* Look up a phonebook entry. by_digits=1 matches the digits column
 * exactly; by_digits=0 matches the name column case-insensitively. */
static int phonebook_lookup(mm_t *m, const char *key, int by_digits,
                            char *host_out, size_t host_cap,
                            uint16_t *port_out) {
    for (int i = 0; i < m->phonebook_count; i++) {
        phonebook_entry_t *e = &m->phonebook[i];
        int match = by_digits ? (strcmp(e->digits, key)    == 0)
                              : (_stricmp(e->name, key)   == 0);
        if (!match) continue;
        if (strlen(e->host_only) >= host_cap) return -1;
        strcpy(host_out, e->host_only);
        *port_out = (uint16_t)e->port;
        return 0;
    }
    return -1;
}

/* ---- AT command parser --------------------------------------------- */

/* Optional single digit. Returns 0 if the next char isn't a digit
 * (Hayes default for `ATE`, `ATQ`, `ATV`, etc.). */
static int parse_opt_digit(const char *line, int len, int *i) {
    if (*i >= len) return 0;
    char c = line[*i];
    if (c < '0' || c > '9') return 0;
    (*i)++;
    return c - '0';
}

/* Required decimal integer. Returns 1 if at least one digit was
 * consumed, 0 otherwise. Caps at five digits to stop runaway input. */
static int parse_decimal(const char *line, int len, int *i, int *out) {
    int n = 0, count = 0;
    while (*i < len) {
        char c = line[*i];
        if (c < '0' || c > '9') break;
        n = n * 10 + (c - '0');
        if (n > 99999) return 0;
        (*i)++;
        count++;
    }
    if (!count) return 0;
    *out = n;
    return 1;
}

/* Parse a Hayes dial-string (everything after the D verb) into
 * host[:port], handling whitespace/punctuation/modifier characters,
 * the `telnet://` prefix, and phonebook lookups (forms 3 + 4).
 * *out_quiet is set if a trailing ';' was present (per Hayes: dial
 * then stay in command mode).
 *
 * Returns 0 on success, -1 on bad input or phonebook miss. The four
 * recognized forms:
 *   1. hostname/IPv4               — contains '.' or ':'
 *   2. telnet://hostname[:port]    — same after prefix strip
 *   3. all-digits string           — phonebook digits-column lookup
 *      (whitespace and dashes stripped before matching)
 *   4. alphanumeric token          — phonebook name-column lookup
 *      (case-insensitive) */
static int parse_dial_string(mm_t *m, const char *raw, int len,
                             char *host_out, size_t host_cap,
                             uint16_t *port_out, int *out_quiet) {
    *out_quiet = 0;

    /* Skip leading whitespace and an optional T/P mode letter. */
    int i = 0;
    while (i < len && (raw[i] == ' ' || raw[i] == '\t')) i++;
    if (i < len) {
        char c = raw[i];
        if (c == 'T' || c == 't' || c == 'P' || c == 'p') i++;
    }

    /* Pass 1: strip only what's never valid in any of the four forms
     * — whitespace and parens — plus detect a trailing ';' for the
     * quiet flag. Hayes phone-dial modifiers (',' pause, 'W' wait,
     * '@' wait-for-silence) are NOT stripped here, because they are
     * legitimate letters/punctuation inside a hostname (e.g. heat**w**ave)
     * or phonebook name. Those modifiers are stripped only when we go
     * down the digit-form phonebook-lookup path below. */
    char buf[256];
    int o = 0;
    for (; i < len && o < (int)sizeof buf - 1; i++) {
        char c = raw[i];
        switch (c) {
            case ' ': case '\t': case '(': case ')':
                continue;
            case ';':
                *out_quiet = 1;
                continue;
        }
        buf[o++] = c;
    }
    buf[o] = 0;
    if (o == 0) return -1;

    /* Strip a `telnet://` URL prefix if present. */
    char *addr = buf;
    if (_strnicmp(addr, "telnet://", 9) == 0) addr += 9;
    if (!*addr) return -1;

    /* Forms 1/2: contains '.' or ':' → direct hostname/IP. Split off
     * an optional :port on the rightmost colon. */
    if (strchr(addr, '.') || strchr(addr, ':')) {
        char *colon = strrchr(addr, ':');
        int   port  = 23;
        if (colon) {
            *colon = 0;
            port = atoi(colon + 1);
            if (port < 1 || port > 65535) return -1;
        }
        if (!*addr) return -1;
        if (strlen(addr) >= host_cap) return -1;
        strcpy(host_out, addr);
        *port_out = (uint16_t)port;
        return 0;
    }

    /* Forms 3/4: no '.' and no ':' → phonebook lookup. Build a
     * cleaned copy with Hayes phone-number formatting and modifiers
     * stripped (dash, comma, W, @). If what remains is all digits,
     * do a digits-column lookup with the cleaned key. Otherwise do
     * a name-column lookup with the raw key — preserving any dashes
     * so phonebook names like "heat-wave" still match. */
    char digits_only[64];
    int  do_len = 0;
    for (char *p = addr; *p && do_len < (int)sizeof digits_only - 1; p++) {
        char c = *p;
        if (c == '-' || c == ',' || c == 'W' || c == 'w' || c == '@') continue;
        digits_only[do_len++] = c;
    }
    digits_only[do_len] = 0;

    int all_digits = (do_len > 0);
    for (int k = 0; k < do_len; k++) {
        if (digits_only[k] < '0' || digits_only[k] > '9') {
            all_digits = 0;
            break;
        }
    }

    const char *key = all_digits ? digits_only : addr;
    return phonebook_lookup(m, key, all_digits,
                            host_out, host_cap, port_out);
}

static modem_result_t process_at_line(mm_t *m, const char *line, int len) {
    /* Caller has already validated and stripped the AT prefix.
     * Walks the rest left-to-right, dispatching one verb at a time.
     * Whitespace between verbs is tolerated. */
    int i = 0;

    while (i < len) {
        char c = (char)toupper((unsigned char)line[i++]);
        if (c == ' ' || c == '\t') continue;

        switch (c) {
            case 'E': m->echo    = parse_opt_digit(line, len, &i) ? 1 : 0; break;
            case 'Q': m->quiet   = parse_opt_digit(line, len, &i) ? 1 : 0; break;
            case 'V': m->verbose = parse_opt_digit(line, len, &i) ? 1 : 0; break;
            case 'X': {
                int n = parse_opt_digit(line, len, &i);
                if (n < 0 || n > 4) return MR_ERROR;
                m->x_level = n;
                break;
            }
            case 'M':   /* speaker control — accept and ignore */
            case 'L':   /* speaker volume  — accept and ignore */
                parse_opt_digit(line, len, &i);
                break;

            case 'Z':
                parse_opt_digit(line, len, &i);
                modem_reset_settings(m);
                break;

            case 'H':
                /* H0 = on-hook (hang up); H1 = off-hook. Both treated
                 * as hangup for telnet — there's no off-hook state on
                 * a TCP socket. */
                parse_opt_digit(line, len, &i);
                modem_hangup(m);
                m->mode = MM_COMMAND;
                break;

            case 'O':
                /* Online — return to data mode if a connection is
                 * open, else NO CARRIER. */
                parse_opt_digit(line, len, &i);
                if (!m->connected) return MR_NO_CARRIER;
                m->mode         = MM_DATA;
                m->plus_count   = 0;
                m->escape_armed = 0;
                m->last_byte_ms = GetTickCount();
                return MR_CONNECT;

            case 'A':
                /* Answer an inbound caller. Only meaningful in
                 * MM_RINGING; otherwise no carrier to answer to. */
                if (m->mode != MM_RINGING) return MR_NO_CARRIER;
                m->connected     = 1;
                m->mode          = MM_DATA;
                m->plus_count    = 0;
                m->escape_armed  = 0;
                m->iac_state     = IAC_IDLE;
                m->iac_verb      = 0;
                m->last_byte_ms  = GetTickCount();
                m->rings_emitted = 0;
                m->last_ring_ms  = 0;
                return MR_CONNECT;

            case 'I':
                parse_opt_digit(line, len, &i);
                emit_string(m, "\r\nCPMEMU 1.0\r\n");
                break;

            case 'S': {
                int reg = -1;
                if (!parse_decimal(line, len, &i, &reg)) return MR_ERROR;
                if (reg < 0 || reg > 255) return MR_ERROR;
                if (i >= len) return MR_ERROR;
                if (line[i] == '?') {
                    i++;
                    char tmp[16];
                    snprintf(tmp, sizeof tmp, "\r\n%03u\r\n", m->s_regs[reg]);
                    emit_string(m, tmp);
                } else if (line[i] == '=') {
                    i++;
                    int val = -1;
                    if (!parse_decimal(line, len, &i, &val)) return MR_ERROR;
                    if (val < 0 || val > 255) return MR_ERROR;
                    m->s_regs[reg] = (uint8_t)val;
                } else {
                    return MR_ERROR;
                }
                break;
            }

            case '&': {
                if (i >= len) return MR_ERROR;
                char c2 = (char)toupper((unsigned char)line[i++]);
                if (c2 == 'F') {
                    parse_opt_digit(line, len, &i);
                    modem_factory_reset(m);
                } else if (c2 == 'V') {
                    parse_opt_digit(line, len, &i);
                    emit_settings(m);
                } else {
                    return MR_ERROR;
                }
                break;
            }

            case 'D': {
                /* Hayes consumes the rest of the line as the dial
                 * string. parse_dial_string handles whitespace,
                 * dashes, the T/P mode letter, the `;` quiet flag,
                 * and the `telnet://` URL prefix. */
                const char *dial = line + i;
                int dial_len = len - i;
                i = len;

                char    host[DIAL_HOST_MAX];
                uint16_t port = 23;
                int     dial_quiet = 0;
                if (parse_dial_string(m, dial, dial_len,
                                      host, sizeof host,
                                      &port, &dial_quiet) < 0) {
                    return MR_NO_ANSWER;
                }

                /* Smartmodem behavior: if already connected, hang up
                 * the existing connection silently before redialing. */
                if (m->connected) modem_hangup(m);

                int br = begin_connect(m, host, port);
                if (br < 0) {
                    return (br == -1) ? MR_NO_ANSWER : MR_BUSY;
                }
                modem_result_t rc = wait_for_connect(m);
                if (rc != MR_CONNECT) return rc;

                strncpy(m->dialed_host, host, sizeof m->dialed_host - 1);
                m->dialed_host[sizeof m->dialed_host - 1] = 0;
                m->dialed_port = port;

                if (!dial_quiet) {
                    m->mode         = MM_DATA;
                    m->plus_count   = 0;
                    m->escape_armed = 0;
                    m->last_byte_ms = GetTickCount();
                }
                return MR_CONNECT;
            }

            default:
                return MR_ERROR;
        }
    }
    return MR_OK;
}

/* ---- Line buffer ingestion ----------------------------------------- */

static void process_cmd_line(mm_t *m) {
    /* Buffer overflow during accumulation gets a single ERROR after
     * the closing CR. */
    if (m->cmd_overflow) {
        emit_result(m, MR_ERROR);
        m->cmd_len = 0;
        m->cmd_overflow = 0;
        return;
    }
    /* Bare CR ⇒ silent (the line had no AT prefix, treat as line
     * noise). Lines starting with anything other than AT (case
     * insensitive) are also silent — matches Hayes autobaud
     * behavior, where AT is the marker that says "I'm a real DTE." */
    if (m->cmd_len == 0) return;
    if (m->cmd_len < 2 ||
        toupper((unsigned char)m->cmd_line[0]) != 'A' ||
        toupper((unsigned char)m->cmd_line[1]) != 'T') {
        m->cmd_len = 0;
        return;
    }

    modem_result_t rc = process_at_line(m, m->cmd_line + 2, m->cmd_len - 2);
    emit_result(m, rc);
    m->cmd_len = 0;
}

/* ---- serial_backend_t vtable --------------------------------------- */

static int mm_rx_ready(serial_backend_t *b) {
    mm_t *m = (mm_t *)b;
    return !ring_empty(m);
}

static uint8_t mm_rx(serial_backend_t *b) {
    mm_t *m = (mm_t *)b;
    return ring_get(m);
}

static void mm_tx(serial_backend_t *b, uint8_t v) {
    mm_t *m = (mm_t *)b;

    if (m->mode == MM_DATA) {
        DWORD   now      = GetTickCount();
        DWORD   guard_ms = (DWORD)m->s_regs[12] * 20;
        uint8_t esc      = m->s_regs[2];

        /* Escape-armed: 3 '+'es held back, awaiting trailing guard
         * time. Any new byte cancels the escape — flush the held
         * '+'es and the new byte to the socket. */
        if (m->escape_armed) {
            for (int k = 0; k < 3; k++) socket_send_byte(m, esc);
            socket_send_byte(m, v);
            m->escape_armed = 0;
            m->plus_count   = 0;
            m->last_byte_ms = now;
            return;
        }

        if (v == esc) {
            if (m->plus_count == 0) {
                /* The first '+' must follow guard-time silence.
                 * If recent traffic disqualifies it, treat as data. */
                if (now - m->last_byte_ms >= guard_ms) {
                    m->plus_count = 1;
                } else {
                    socket_send_byte(m, v);
                    m->last_byte_ms = now;
                }
            } else if (m->plus_count < 3) {
                m->plus_count++;
                if (m->plus_count == 3) {
                    m->escape_armed  = 1;
                    m->plus_third_ms = now;
                }
            }
            return;
        }

        /* Non-escape byte. Any held '+'es weren't a real escape —
         * flush them as data, then send this byte. */
        if (m->plus_count > 0) {
            for (int k = 0; k < m->plus_count; k++) socket_send_byte(m, esc);
            m->plus_count = 0;
        }
        socket_send_byte(m, v);
        m->last_byte_ms = now;
        return;
    }

    /* Command mode. */
    if (m->echo) ring_put(m, v);

    if (v == '\r') {
        process_cmd_line(m);
        return;
    }
    if (v == '\n') return;              /* LF tolerated, not stored */
    if (v == 0x08 || v == 0x7F) {       /* BS / DEL — erase last */
        if (m->cmd_len > 0) m->cmd_len--;
        return;
    }
    if (v < 0x20) return;               /* other controls ignored */

    if (m->cmd_len >= CMD_LINE_MAX - 1) {
        m->cmd_overflow = 1;
        return;
    }
    m->cmd_line[m->cmd_len++] = (char)v;
}

static void mm_tick(serial_backend_t *b) {
    mm_t *m = (mm_t *)b;

    /* Lazy-init the inbound listener (Step 4) on first tick if a
     * listen= port was configured. Does nothing if listen_port==0. */
    if (m->listen_port > 0 && m->listen_sock == INVALID_SOCKET) {
        ensure_listening(m);
    }

    /* Always poll for inbound — even when busy, so a second caller
     * gets accepted-and-closed promptly rather than queued. */
    if (m->listen_sock != INVALID_SOCKET) {
        try_accept_inbound(m);
    }

    /* Drive RING cadence / S0 auto-answer / answer timeout while a
     * caller is on the line waiting to be answered. */
    if (m->mode == MM_RINGING) {
        pump_ringing(m);
    }

    /* Fire the trailing-guard half of the +++ escape: the third '+'
     * has been received and we're waiting for guard-time of silence
     * before completing the transition to command mode. The socket
     * stays open. */
    if (m->escape_armed) {
        DWORD now      = GetTickCount();
        DWORD guard_ms = (DWORD)m->s_regs[12] * 20;
        if (now - m->plus_third_ms >= guard_ms) {
            m->mode         = MM_COMMAND;
            m->plus_count   = 0;
            m->escape_armed = 0;
            emit_result(m, MR_OK);
        }
    }

    /* Drain inbound bytes only in data mode. While in command-mode-
     * with-connection (after +++), incoming bytes pile up in the OS
     * TCP buffer and flow on the next ATO — that's standard Hayes
     * behavior. Each byte goes through the telnet IAC filter so
     * negotiation triples and subnegotiation blocks never reach the
     * DTE ring; option responses get sent back to the server here.
     *
     * Backpressure: the to_dte ring is finite, and a fast BBS can
     * spray a full-screen menu in one TCP packet before CP/M's CPU
     * has time to drain it through QTERM's VT100 parser. Stop
     * pulling from the socket once the ring has less than one
     * recv buffer's worth of slack — TCP's receive window will
     * close naturally and the far end will throttle. The IAC parser
     * produces at most one DTE byte per recv byte, so a 64-byte
     * recv needs 64 bytes of headroom in the ring. */
    if (m->mode == MM_DATA && m->connected) {
        for (;;) {
            int used = (m->to_dte_tail - m->to_dte_head + TO_DTE_RING)
                       % TO_DTE_RING;
            int free_space = TO_DTE_RING - 1 - used;
            if (free_space < 64) return;   /* let CP/M catch up */

            uint8_t buf[64];
            int got = recv(m->sock, (char *)buf, sizeof buf, 0);
            if (got > 0) {
                for (int i = 0; i < got; i++) process_recv_byte(m, buf[i]);
                continue;
            }
            if (got == 0) {
                /* Far end closed the connection — emit NO CARRIER
                 * and revert to command mode. */
                modem_hangup(m);
                m->mode = MM_COMMAND;
                emit_string(m, "\r\nNO CARRIER\r\n");
                return;
            }
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) return;       /* nothing more */
            modem_hangup(m);
            m->mode = MM_COMMAND;
            emit_string(m, "\r\nNO CARRIER\r\n");
            return;
        }
    }
}

static void mm_reset(serial_backend_t *b) {
    mm_t *m = (mm_t *)b;
    /* S-100 RESET — full reset. modem_factory_reset hangs up via
     * modem_reset_settings → modem_hangup, then clears S-registers.
     * Drain the DTE output ring too — the post-RESET DTE should not
     * receive anything queued by the prior incarnation. Also reload
     * the phonebook so a user editing the file doesn't have to
     * restart cpmemu to pick up changes. */
    modem_factory_reset(m);
    m->to_dte_head = m->to_dte_tail = 0;
    phonebook_load(m);
}

static void mm_shutdown(serial_backend_t *b) {
    mm_t *m = (mm_t *)b;
    modem_hangup(m);
    if (m->listen_sock != INVALID_SOCKET) {
        closesocket(m->listen_sock);
        m->listen_sock = INVALID_SOCKET;
    }

    /* Drop from the global list before free. */
    mm_t **pp = &modem_list_head;
    while (*pp && *pp != m) pp = &(*pp)->next;
    if (*pp == m) *pp = m->next;

    phonebook_clear(m);
    free(m->phonebook_path);
    free(m);
}

static int mm_get_carrier(serial_backend_t *b) {
    mm_t *m = (mm_t *)b;
    return m->connected ? 1 : 0;
}

/* ---- Option parser -------------------------------------------------- */

static int parse_options(const char *opts, mm_t *m) {
    if (!opts || !*opts) return 0;

    char buf[512];
    if (strlen(opts) >= sizeof buf) {
        fprintf(stderr, "serial_modem: options too long\n");
        return -1;
    }
    strcpy(buf, opts);

    char *save = NULL;
    char *tok = strtok_s(buf, ",;", &save);
    while (tok) {
        while (*tok == ' ' || *tok == '\t') tok++;
        char *eq = strchr(tok, '=');
        if (!eq) {
            fprintf(stderr, "serial_modem: option '%s' missing '='\n", tok);
            return -1;
        }
        *eq = 0;
        const char *key = tok;
        const char *val = eq + 1;

        if (strcmp(key, "phonebook") == 0) {
            free(m->phonebook_path);
            m->phonebook_path = _strdup(val);
        } else if (strcmp(key, "listen") == 0) {
            int p = atoi(val);
            if (p < 0 || p > 65535) {
                fprintf(stderr, "serial_modem: bad listen port '%s'\n", val);
                return -1;
            }
            m->listen_port = p;
        } else if (strcmp(key, "connect-rate") == 0) {
            int r = atoi(val);
            if (r != 300 && r != 1200 && r != 2400 && r != 9600) {
                fprintf(stderr, "serial_modem: bad connect-rate '%s' "
                                "(use 300, 1200, 2400, or 9600)\n", val);
                return -1;
            }
            m->connect_rate = r;
        } else {
            fprintf(stderr, "serial_modem: unknown option '%s'\n", key);
            return -1;
        }

        tok = strtok_s(NULL, ",;", &save);
    }
    return 0;
}

/* ---- Public factory ------------------------------------------------- */

serial_backend_t *serial_modem_new(const char *opts) {
    mm_t *m = (mm_t *)calloc(1, sizeof *m);
    if (!m) return NULL;

    m->sock         = INVALID_SOCKET;
    m->listen_sock  = INVALID_SOCKET;
    m->connect_rate = DEFAULT_RATE;
    m->listen_port  = 0;
    modem_reset_settings(m);

    if (parse_options(opts, m) < 0) {
        free(m->phonebook_path);
        free(m);
        return NULL;
    }

    if (m->listen_port) {
        snprintf(m->name_buf, sizeof m->name_buf,
                 "modem:listen=%d,rate=%d", m->listen_port, m->connect_rate);
    } else {
        snprintf(m->name_buf, sizeof m->name_buf,
                 "modem:rate=%d", m->connect_rate);
    }

    m->base.name        = m->name_buf;
    m->base.rx_ready    = mm_rx_ready;
    m->base.rx          = mm_rx;
    m->base.tx          = mm_tx;
    m->base.reset       = mm_reset;
    m->base.shutdown    = mm_shutdown;
    m->base.tick        = mm_tick;
    m->base.get_carrier = mm_get_carrier;

    log_status("serial_modem: %s%s%s\n",
            m->name_buf,
            m->phonebook_path ? ", phonebook=" : "",
            m->phonebook_path ? m->phonebook_path : "");
    phonebook_load(m);

    /* Add to the global list so MON> MODEM can find this instance. */
    m->next = modem_list_head;
    modem_list_head = m;
    return &m->base;
}

/* ---- Public status API (for the MON> MODEM monitor command) -------- */

int serial_modem_count(void) {
    int n = 0;
    for (mm_t *m = modem_list_head; m; m = m->next) n++;
    return n;
}

int serial_modem_status(int idx, serial_modem_status_t *out) {
    if (!out) return -1;
    int n = 0;
    for (mm_t *m = modem_list_head; m; m = m->next, n++) {
        if (n != idx) continue;
        out->backend_name    = m->name_buf;
        out->mode            = (serial_modem_mode_t)m->mode;
        out->connected       = m->connected;
        out->listen_port     = m->listen_port;
        out->connect_rate    = m->connect_rate;
        out->listening       = (m->listen_sock != INVALID_SOCKET);
        out->dialed_host     = m->dialed_host;
        out->dialed_port     = (int)m->dialed_port;
        out->s0              = m->s_regs[0];
        out->phonebook_count = m->phonebook_count;
        int used = (m->to_dte_tail - m->to_dte_head + TO_DTE_RING) % TO_DTE_RING;
        out->to_dte_queued   = used;
        return 0;
    }
    return -1;
}
