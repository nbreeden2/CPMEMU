/* panel.c - link to frontpanel-display (FRONT_PANEL.md, Phases 2-3:
 * lights, switches and power).
 *
 * cpmemu is the TCP client, frontpanel-display the listener, like the
 * Dazzler and SDI displays: a non-blocking connect that retries every
 * couple of seconds and warns once per disconnection, so the CPU is never
 * held up by the display.
 *
 * Wire: frames of [type u8][length u16 LE][payload].
 *   cpmemu -> display
 *     0x01 HELLO       version u8 (1), then the model name
 *     0x02 LIGHTS      45 bytes, 0-255 brightness: A0-A15, D0-D7, S0-S7,
 *                      DATOUT0-7, RUN, WAIT, INTE, HOLD, PROT
 *     0x03 SWITCH_SET  u16 LE toggle word (connect, MON> KEY, ...)
 *     0x04 POWER       u8 0/1
 *   display -> cpmemu
 *     0x81 HELLO       version u8 (ignored)
 *     0x82 TOGGLES     u16 LE toggle word
 *     0x83 SWITCH      switch id u8 (PSW_*), position u8 (PSW_DOWN/UP/CENTRE)
 *
 * Brightness: while the CPU runs, the hooked CPU core (cpu_core.inc) adds
 * every bus cycle to four byte-value histograms; each frame turns them
 * into per-bit "fraction of cycles this line was high". While the CPU is
 * stopped (STOP, control pause, or MON>) the lights show the next opcode
 * fetch: address = PC, data = its byte, status M1 / MEMR / WO, WAIT lit.
 * SINGLE STEP moves one machine cycle per press (the "step walk" below).
 *
 * Switches act on the machine as the real front panel does (section 8):
 * EXAMINE / DEPOSIT need a stopped CPU, RESET holds the CPU until the
 * switch returns to centre, POWER off darkens the panel and holds the
 * CPU, POWER on is a full power-on (machine.c). RUN and SINGLE STEP share
 * MON>'s path: at the MON> prompt they type GO / ST into the monitor. */

#include "bglog.h"
#include "panel.h"
#include "s100.h"
#include "memory.h"
#include "cpu.h"
#include "config.h"
#include "control.h"
#include "monitor.h"
#include "machine.h"
#include "io.h"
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

#define PANEL_DEFAULT_PORT 13785
#define PANEL_RETRY_MS     2000
#define PANEL_PROTO        1

enum { T_HELLO = 0x01, T_LIGHTS = 0x02, T_SWITCH_SET = 0x03, T_POWER = 0x04,
       R_HELLO = 0x81, R_TOGGLES = 0x82, R_SWITCH = 0x83 };
enum { L_ADDR = 0, L_DATA = 16, L_STAT = 24, L_DOUT = 32,
       L_RUN = 40, L_WAIT, L_INTE, L_HOLD, L_PROT, L_COUNT };

static const char *const g_model_names[] = { "imsai", "altair", "cromemco" };
#define MODEL_ALTAIR 1
#define MODEL_Z1     2

int g_panel_active = 0;
panel_hist_t g_panel_hist;   /* bus cycles since the last frame */

/* Machine-side panel state. Kept outside P so it has sane values (power
 * on, nothing held) even when no panel is configured. */
static int      g_enabled    = 0;
static int      g_power      = 1;
static int      g_reset_held = 0;
static int      g_step_req   = 0;
static uint16_t g_toggles    = 0;

static struct {
    char      host[64];
    uint16_t  port;
    int       model;
    DWORD     frame_ms;

    SOCKET    sock;
    int       connected;
    int       warned;
    ULONGLONG last_try;
    ULONGLONG next_frame;

    uint8_t   datout;             /* CP-A OUT FFh latch (active low) */
    uint8_t   last[L_COUNT];      /* last frame sent, reused when idle */

    uint8_t   tx[512];            /* unsent bytes */
    int       tx_len, tx_off;
    uint8_t   rx[256];            /* partial frame from the display */
    int       rx_len;
} P;

/* ------------------------------------------------------------ bus */

void panel_bus(uint16_t addr, uint8_t data, uint8_t status) {
    PANEL_BUS(addr, data, status);
}

/* ------------------------------------------------------------ step walk
 * SINGLE STEP on the real CP-A releases the CPU until the next pSYNC,
 * which the 8080 raises at the start of every machine cycle: one press,
 * one machine cycle. Our CPU core runs whole instructions, so a step that
 * starts an instruction runs all of it with its bus cycles recorded, and
 * the lights then walk through those cycles one press at a time. Its
 * effects (an OUT, a memory write) land on the first press rather than on
 * the press that shows the cycle. FRONT_PANEL.md section 8.3. */

#define WALK_MAX 32                   /* plenty for any one instruction */

int g_panel_rec = 0;                  /* the hooked core records bus cycles */

static struct { uint16_t a; uint8_t d, s; } W_cyc[WALK_MAX];
static int      W_n, W_pos;           /* lights show W_cyc[W_pos] while W_pos < W_n */
static uint16_t W_pc;                 /* PC after the recorded instruction */
static int      W_wait;               /* MON> ST typed; its cycles not in yet */
static ULONGLONG W_wait_t;            /* when it was typed */

void panel_rec_cycle(uint16_t addr, uint8_t data, uint8_t status) {
    if (W_n < WALK_MAX) {
        W_cyc[W_n].a = addr;
        W_cyc[W_n].d = data;
        W_cyc[W_n].s = status;
        W_n++;
    }
}

static int cpu_is_stopped(void);

static void walk_clear(void) {
    g_panel_rec = 0;
    W_wait = 0;
    W_n = W_pos = 0;
}

static void walk_arm(void) {
    W_n = W_pos = 0;
    g_panel_rec = 1;
}

/* The recorded instruction has run. Its first cycle is the opcode fetch
 * the lights were already showing, so the walk starts at the second. */
static void walk_start(void) {
    g_panel_rec = 0;
    W_wait = 0;
    W_pc = cpu.pc;
    W_pos = 1;
    if (W_pos >= W_n) W_n = W_pos = 0;
}

/* Cycles still to show, and nothing has moved the CPU since. */
static int walk_pending(void) {
    return W_pos < W_n && cpu.pc == W_pc && cpu_is_stopped();
}

/* One press: show the next cycle; past the last, the lights go back to
 * showing the next instruction's fetch. */
static void walk_next(void) {
    if (++W_pos >= W_n) W_n = W_pos = 0;
}

/* MON> ST runs the instruction in the monitor, after the press. */
static void walk_settle(void) {
    if (!W_wait) return;
    if (W_n > 0) walk_start();
    else if (GetTickCount64() - W_wait_t > 1000) walk_clear();  /* ST never ran */
}

void panel_set_datout(uint8_t val) { P.datout = val; }
int  panel_connected(void)         { return P.connected; }

static void clear_hist(void) {
    memset(&g_panel_hist, 0, sizeof g_panel_hist);
}

/* Fraction of cycles with each of the 8 bits set, as 0..255. */
static void hist_bits(const uint32_t *h, uint32_t n, uint8_t *out) {
    uint64_t on[8] = {0};
    for (int v = 1; v < 256; v++) {
        uint32_t c = h[v];
        if (!c) continue;
        for (int b = 0; b < 8; b++) if (v & (1 << b)) on[b] += c;
    }
    for (int b = 0; b < 8; b++)
        out[b] = (uint8_t)((on[b] * 255u + n / 2) / n);
}

static void steady_bits(uint32_t v, int nbits, uint8_t *out) {
    for (int b = 0; b < nbits; b++) out[b] = (v >> b) & 1 ? 255 : 0;
}

/* ------------------------------------------------------------ socket */

static void close_link(void) {
    if (P.sock != INVALID_SOCKET) closesocket(P.sock);
    P.sock = INVALID_SOCKET;
    if (P.connected) {
        bglog("frontpanel: display disconnected\n");
        trace_printf("FRONTPANEL: display disconnected");
    }
    P.connected = 0;
    g_panel_active = 0;
    P.tx_len = P.tx_off = 0;
    P.rx_len = 0;
    clear_hist();
    walk_clear();
}

static void warn_once(void) {
    if (!P.warned) {
        bglog("frontpanel: display not reachable at %s:%u "
                        "(start frontpanel-display; will retry)\n", P.host, P.port);
        P.warned = 1;
    }
}

static void queue_frame(uint8_t type, const uint8_t *payload, int len) {
    if (!P.connected) return;
    if (P.tx_len + 3 + len > (int)sizeof P.tx) return;   /* still flushing: drop */
    uint8_t *p = P.tx + P.tx_len;
    p[0] = type;
    p[1] = (uint8_t)(len & 0xFF);
    p[2] = (uint8_t)(len >> 8);
    memcpy(p + 3, payload, (size_t)len);
    P.tx_len += 3 + len;
}

static void flush_tx(void) {
    while (P.connected && P.tx_off < P.tx_len) {
        int rc = send(P.sock, (const char *)P.tx + P.tx_off, P.tx_len - P.tx_off, 0);
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) close_link();
            return;                                       /* rest goes next tick */
        }
        P.tx_off += rc;
    }
    if (P.tx_off >= P.tx_len) P.tx_len = P.tx_off = 0;
}

static void send_toggles(void) {
    uint8_t b[2] = { (uint8_t)(g_toggles & 0xFF), (uint8_t)(g_toggles >> 8) };
    queue_frame(T_SWITCH_SET, b, 2);
}

static void send_power(void) {
    uint8_t b = (uint8_t)(g_power ? 1 : 0);
    queue_frame(T_POWER, &b, 1);
}

static void on_connected(void) {
    P.connected = 1;
    P.warned = 0;
    g_panel_active = 1;
    P.rx_len = 0;
    clear_hist();
    bglog_info("frontpanel: connected to %s:%u (%s panel)\n",
            P.host, P.port, g_model_names[P.model]);
    trace_printf("FRONTPANEL: connected to %s:%u", P.host, P.port);

    uint8_t hello[32];
    size_t n = strlen(g_model_names[P.model]);
    hello[0] = PANEL_PROTO;
    memcpy(hello + 1, g_model_names[P.model], n);
    queue_frame(T_HELLO, hello, (int)(1 + n));
    /* The machine's sense switches (SWITCHES, MON> KEY) win over the
     * display's toggles, so a boot option survives starting the panel. */
    g_toggles = (uint16_t)((io_get_switches() << 8) | (g_toggles & 0xFF));
    send_toggles();
    send_power();
    P.next_frame = 0;                                     /* first frame now */
}

static void start_connect(void) {
    P.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (P.sock == INVALID_SOCKET) return;
    u_long nb = 1;
    ioctlsocket(P.sock, FIONBIO, &nb);
    BOOL nodelay = TRUE;
    setsockopt(P.sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port   = htons(P.port);
    if (inet_pton(AF_INET, P.host, &a.sin_addr) != 1) {
        if (!P.warned) {
            fprintf(stderr, "frontpanel: bad host '%s' (use a dotted-quad IPv4 address)\n", P.host);
            P.warned = 1;
        }
        closesocket(P.sock);
        P.sock = INVALID_SOCKET;
        return;
    }
    if (connect(P.sock, (struct sockaddr *)&a, sizeof a) == 0) { on_connected(); return; }
    if (WSAGetLastError() == WSAEWOULDBLOCK) return;      /* finish in poll_connect */
    warn_once();
    closesocket(P.sock);
    P.sock = INVALID_SOCKET;
}

static void poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(P.sock, &wr); FD_SET(P.sock, &ex);
    struct timeval tv = {0, 0};
    if (select(PLAT_NFDS(P.sock), NULL, &wr, &ex, &tv) <= 0) return;
    int err = 0;
    socklen_t len = (socklen_t)sizeof err;
    if (FD_ISSET(P.sock, &wr) &&
        getsockopt(P.sock, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 && err == 0) {
        on_connected();
        return;
    }
    warn_once();
    closesocket(P.sock);
    P.sock = INVALID_SOCKET;
}

/* ------------------------------------------------------------ switches */

static void inject(const char *s) {
    while (*s) tty_inject((uint8_t)*s++);
}

static int cpu_is_stopped(void) {
    return control_cpu_stopped() || monitor_is_active();
}

static void power_off(void) {
    if (!g_power) return;
    g_power = 0;
    g_step_req = 0;
    clear_hist();
    send_power();
    bglog("frontpanel: POWER off (CPU held; MON> GO or the POWER switch turns it on)\n");
    trace_printf("FRONTPANEL: power off");
}

static void power_on(void) {
    if (g_power) return;
    uint32_t seed = machine_power_on();
    P.datout = 0x00;                  /* the 8212 latch comes up clear */
    g_power = 1;
    g_reset_held = 0;
    g_step_req = 0;
    clear_hist();
    send_power();
    bglog("frontpanel: POWER on (RAM seed %u, PC=%04X)\n", (unsigned)seed, cpu.pc);
    /* With a power-on jump the machine runs; without one it waits. */
    if (g_config.has_autostart) {
        if (monitor_is_active()) inject("GO\r");
        else control_set_stopped(0);
    } else if (!monitor_is_active()) {
        control_set_stopped(1);
    }
}

static void on_switch(int id, int pos) {
    /* The Altair's switches are printed the other way up from the IMSAI's
     * (and z80pack's Altair panel agrees): STOP up / RUN down, and its
     * POWER is on when down. Map them onto the IMSAI sense used below.
     * SINGLE STEP is labelled one way only: up. */
    if (P.model == MODEL_ALTAIR) {
        if ((id == PSW_RUN || id == PSW_POWER) && pos != PSW_CENTRE)
            pos = (pos == PSW_UP) ? PSW_DOWN : PSW_UP;
        if (id == PSW_STEP && pos == PSW_DOWN) return;
    }
    /* Anything but SINGLE STEP ends a step walk part way through. */
    if (id != PSW_STEP && pos != PSW_CENTRE) walk_clear();
    if (id == PSW_POWER) {
        if (pos == PSW_UP)   power_on();
        if (pos == PSW_DOWN) power_off();
        return;
    }
    if (!g_power) return;                            /* a dead panel */
    int stopped = cpu_is_stopped();

    switch (id) {
    case PSW_RUN:
        if (pos == PSW_UP) {
            if (monitor_is_active())       inject("GO\r");
            else if (control_cpu_stopped()) { cpu.halted = 0; control_set_stopped(0); }
        } else if (pos == PSW_DOWN) {
            if (!stopped) control_request_pause();
        }
        break;
    case PSW_STEP:
        if (pos == PSW_CENTRE) break;
        if (monitor_is_active()) {
            walk_settle();
            if (walk_pending())     walk_next();
            else if (!W_wait) {
                walk_arm();
                W_wait = 1;
                W_wait_t = GetTickCount64();
                inject("ST\r");
            }
            /* else: the last ST hasn't run yet; this press is lost */
        } else if (control_cpu_stopped()) {
            g_step_req++;                                /* panel_run_step */
        }
        break;
    case PSW_RESET:
        /* RESET (up) holds the CPU in reset; EXT CLR (down) also resets
         * every card. Released at centre: the CPU starts at the power-on
         * jump, running or stopped as it was. */
        if (pos == PSW_UP || pos == PSW_DOWN) {
            g_reset_held = 1;
            machine_reset(pos == PSW_DOWN);
            P.datout = 0x00;
        } else if (g_reset_held) {
            g_reset_held = 0;
            cpu_reset(machine_poweron_pc());
        }
        break;
    case PSW_EXAMINE:
        if (!stopped || cpu.halted) break;
        if (pos == PSW_UP)   cpu.pc = g_toggles;
        if (pos == PSW_DOWN) cpu.pc++;
        break;
    case PSW_DEPOSIT:
        if (!stopped || cpu.halted || pos == PSW_CENTRE) break;
        if (pos == PSW_DOWN) cpu.pc++;
        mem_write(cpu.pc, (uint8_t)(g_toggles & 0xFF));  /* ROM / protect apply */
        break;
    case PSW_PROTECT:                                    /* Altair */
        if (!stopped) break;
        if (pos == PSW_UP)   mem_prot_set_1k(cpu.pc);
        if (pos == PSW_DOWN) mem_prot_clear_1k(cpu.pc);
        break;
    default:
        break;
    }
}

static void set_toggles(uint16_t v) {
    g_toggles = v;
    io_set_switches((uint8_t)(v >> 8));                  /* sense switches */
}

static void on_frame(uint8_t type, const uint8_t *p, int len) {
    if (type == R_TOGGLES && len >= 2) set_toggles((uint16_t)(p[0] | (p[1] << 8)));
    else if (type == R_SWITCH && len >= 2) on_switch(p[0], p[1]);
    /* R_HELLO: nothing to do yet */
}

/* Read the display's frames; notice a closed link. */
static void poll_rx(void) {
    for (;;) {
        if (P.rx_len == (int)sizeof P.rx) { close_link(); return; }   /* garbage */
        int rc = recv(P.sock, (char *)P.rx + P.rx_len, (int)sizeof P.rx - P.rx_len, 0);
        if (rc == 0) { close_link(); return; }
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) close_link();
            break;
        }
        P.rx_len += rc;
    }
    int off = 0;
    while (P.rx_len - off >= 3) {
        int n = P.rx[off + 1] | (P.rx[off + 2] << 8);
        if (P.rx_len - off < 3 + n) break;
        on_frame(P.rx[off], P.rx + off + 3, n);
        off += 3 + n;
    }
    if (off) { memmove(P.rx, P.rx + off, (size_t)(P.rx_len - off)); P.rx_len -= off; }
}

/* ------------------------------------------------------------ frames */

static void build_frame(uint8_t *L) {
    memset(L, 0, L_COUNT);
    if (!g_power) return;                                /* dark */

    const panel_hist_t *h = &g_panel_hist;
    int stopped = cpu_is_stopped();

    walk_settle();
    if (!stopped)              walk_clear();          /* running: no walk */
    else if (!walk_pending())  W_n = W_pos = 0;       /* moved: drop it */

    if (g_reset_held) {
        /* RESET held: the bus floats high */
        steady_bits(0xFFFF, 16, L + L_ADDR);
        steady_bits(0xFF, 8, L + L_DATA);
        steady_bits(0xFF, 8, L + L_STAT);
    } else if (!stopped && h->cycles) {
        hist_bits(h->alo,  h->cycles, L + L_ADDR);
        hist_bits(h->ahi,  h->cycles, L + L_ADDR + 8);
        hist_bits(h->data, h->cycles, L + L_DATA);
        hist_bits(h->stat, h->cycles, L + L_STAT);
    } else if (!stopped) {
        /* running but no bus cycles this frame (CPU blocked in a console
         * read, say): hold the last picture rather than flash dark */
        memcpy(L + L_ADDR, P.last + L_ADDR, L_DOUT - L_ADDR);
    } else if (W_pos < W_n) {
        /* part way through a stepped instruction: that machine cycle */
        steady_bits(W_cyc[W_pos].a, 16, L + L_ADDR);
        steady_bits(W_cyc[W_pos].d, 8, L + L_DATA);
        steady_bits(W_cyc[W_pos].s, 8, L + L_STAT);
    } else {
        uint16_t pc = cpu.pc;
        uint8_t st = cpu.halted ? (PST_HLTA | PST_MEMR | PST_WO)
                                : (PST_M1 | PST_MEMR | PST_WO);
        steady_bits(pc, 16, L + L_ADDR);
        steady_bits(mem_read(pc), 8, L + L_DATA);
        steady_bits(st, 8, L + L_STAT);
    }
    if (stopped) L[L_WAIT] = 255;
    else         L[L_RUN]  = 255;

    /* Cromemco Z-1: status bit 2 is the 4 MHZ light, not STACK
     * (FRONT_PANEL §7.2). CPU_SPEED 0 = unlimited counts as fast. */
    if (P.model == MODEL_Z1)
        L[L_STAT + 2] = (g_config.cpu_speed_mhz == 0 || g_config.cpu_speed_mhz >= 4) ? 255 : 0;

    if (P.model != MODEL_ALTAIR)                          /* the Altair has none */
        for (int b = 0; b < 8; b++)                       /* active low */
            L[L_DOUT + b] = (P.datout >> b) & 1 ? 0 : 255;
    L[L_INTE] = cpu.iff1 ? 255 : 0;
    L[L_HOLD] = 0;                                        /* no DMA in cpmemu */
    L[L_PROT] = mem_prot_1k_is_set(cpu.pc) ? 255 : 0;
}

static void panel_tick(void) {
    ULONGLONG now = GetTickCount64();

    if (P.sock == INVALID_SOCKET) {
        if (now - P.last_try >= PANEL_RETRY_MS) { P.last_try = now; start_connect(); }
        return;
    }
    if (!P.connected) { poll_connect(); return; }

    poll_rx();
    if (!P.connected) return;

    /* MON> KEY / a snapshot changed the sense switches: move the toggles */
    uint8_t sw = io_get_switches();
    if (sw != (uint8_t)(g_toggles >> 8)) {
        g_toggles = (uint16_t)((sw << 8) | (g_toggles & 0xFF));
        send_toggles();
    }

    if (now >= P.next_frame && P.tx_len == 0) {
        P.next_frame = now + P.frame_ms;
        uint8_t L[L_COUNT];
        build_frame(L);
        memcpy(P.last, L, L_COUNT);
        queue_frame(T_LIGHTS, L, L_COUNT);
        clear_hist();
    }
    flush_tx();
}

static void panel_shutdown(void) {
    if (P.sock != INVALID_SOCKET) closesocket(P.sock);
    P.sock = INVALID_SOCKET;
    P.connected = 0;
    g_panel_active = 0;
}

static const char *panel_status(void) {
    static char s[128];
    snprintf(s, sizeof s, "%s panel, display %s:%u %s, power %s", g_model_names[P.model],
             P.host, P.port, P.connected ? "connected" : "not connected",
             g_power ? "on" : "OFF");
    return s;
}

static s100_card_t panel_card = {
    .name     = "Front panel display",
    .tick     = panel_tick,
    .shutdown = panel_shutdown,
    .status   = panel_status,
};

/* ------------------------------------------------------------ machine API */

int panel_cpu_held(void) { return !g_power || g_reset_held; }

/* Main loop, CPU STOPPED: one waiting SINGLE STEP press. Mid-walk it only
 * moves the lights on a cycle; otherwise it runs the next instruction,
 * recording its bus cycles for the walk. */
void panel_run_step(void) {
    if (g_step_req <= 0) return;
    g_step_req--;
    if (walk_pending()) { walk_next(); return; }
    walk_arm();
    cpu_step();
    walk_start();
}

int panel_halt_runs(void) {
    return P.connected && cpu_trap_reason[0] == 0;
}

void panel_wake(void) {
    if (g_power) return;
    g_power = 1;
    send_power();
    fprintf(stderr, "frontpanel: POWER on from the monitor (no reset)\n");
    trace_printf("FRONTPANEL: power on (wake, no reset)");
}

int panel_enabled(void) { return g_enabled; }

int panel_press(int id, int pos) {
    if (!g_enabled) return -1;
    if (id < PSW_EXAMINE || id > PSW_PROTECT) return -1;
    if (pos != PSW_DOWN && pos != PSW_UP && pos != PSW_CENTRE) return -1;
    on_switch(id, pos);
    return 0;
}

int panel_set_toggles(uint16_t v) {
    if (!g_enabled) return -1;
    set_toggles(v);
    send_toggles();
    return 0;
}

int panel_state_json(char *out, size_t n) {
    return snprintf(out, n,
        "{\"enabled\":%s,\"connected\":%s,\"model\":\"%s\",\"power\":%s,"
        "\"reset_held\":%s,\"toggles\":%u,\"stopped\":%s,"
        "\"step_cycle\":%d,\"step_cycles\":%d}",
        g_enabled ? "true" : "false", P.connected ? "true" : "false",
        g_model_names[P.model], g_power ? "true" : "false",
        g_reset_held ? "true" : "false", (unsigned)g_toggles,
        cpu_is_stopped() ? "true" : "false",
        walk_pending() ? W_pos : 0, walk_pending() ? W_n : 0);
}

void panel_init(void) {
    memset(&P, 0, sizeof P);
    P.sock  = INVALID_SOCKET;
    P.model = (g_config.frontpanel_model >= 0 && g_config.frontpanel_model <= 2)
              ? g_config.frontpanel_model : 0;
    snprintf(P.host, sizeof P.host, "%s",
             g_config.frontpanel_host ? g_config.frontpanel_host : "127.0.0.1");
    P.port = g_config.frontpanel_port ? g_config.frontpanel_port : PANEL_DEFAULT_PORT;
    int fps = g_config.frontpanel_fps ? g_config.frontpanel_fps : 30;
    P.frame_ms = (DWORD)(1000 / fps);
    P.datout = 0x00;            /* the 8212 latch powers up clear: all lit */
    g_enabled = 1;
    g_toggles = (uint16_t)(io_get_switches() << 8);

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);   /* reference-counted; harmless if done */

    s100_register(&panel_card, NULL, 0, 0, 0);
    log_status("frontpanel: %s panel, display %s:%u\n",
               g_model_names[P.model], P.host, P.port);
}
