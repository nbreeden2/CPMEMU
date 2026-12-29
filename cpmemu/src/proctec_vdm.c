/* proctec_vdm.c - Processor Technology VDM-1 video board
 * (VDM1_CARD.md phases 1-3).
 *
 * The board is 1K of screen RAM plus one partly decoded port. Screen
 * reads are plain RAM reads; the card watches writes so phase 2 can
 * stream changes to vdm-display. The port holds the scroll / window
 * shade byte and answers two status bits:
 *
 *   STATUS        a one-shot fired by every OUT, high for 0.25-0.5 s
 *                 (MAN III-8); modelled as 0.375 s.
 *   SCAN ADVANCE  high while the beam is past the right margin: 38 of
 *                 the 102 character periods of each 64 us line.
 *
 * Both run on emulated time: cpu.cycles at CPU_SPEED, or the host clock
 * when the CPU runs unthrottled (VDM1_CARD.md section 6).
 *
 * The picture is drawn by vdm-display (VDM1_CARD.md section 7). cpmemu
 * connects to it at VDM_HOST:VDM_PORT_TCP and retries every second, so
 * either may start first. Messages are a 4-byte header, u8 'D', u8 cmd,
 * u16 len (little-endian), then len bytes:
 *   01 RESET  card -> display  none
 *   02 MODE   card -> display  u8 port byte, u8 switches (proctec_vdm.h)
 *   03 FRAME  card -> display  u16 offset from the board's base, bytes
 *   81 KEY    display -> card  u8 key typed in the window
 * At most 30 times a second the card compares screen RAM with what the
 * display last got and sends the changed run.
 *
 * Keyboard (VDM_KBD, VDM1_CARD.md sections 2.6, 6, 8). The VDM-1 has none,
 * but the machines it went in had a parallel ASCII keyboard; z80pack puts
 * one on an 88-PIO at 04/05. Here it is part of the card, a separate bus
 * card ("ProcTech VDM-1 keyboard") at VDM_KBD_PORT and the port after:
 *   status (in)  bit 0 = 0 when a key is ready, 1 when not; the other
 *                bits read 0 (as z80pack)
 *   data (in)    takes the key; 00 when there is none
 *   writes to either port are ignored.
 * Keys come from the vdm-display window (a 256-byte queue, read first)
 * and from the cpmemu console: the console is not copied into the queue,
 * so a console key goes to whatever polls the console first. */

#include "proctec_vdm.h"
#include "s100.h"
#include "cpu.h"
#include "config.h"
#include "trace.h"
#include "memory.h"
#include "bglog.h"
#include "tty.h"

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

#define VDM_SNAPSHOT_VERSION 1

#define VDM_RAM_SIZE   0x0400
#define VDM_NPORTS     4            /* IC29 compares A2-A7 only */

#define STATUS_US      375000u      /* middle of MAN's 0.25-0.5 s */
#define LINE_CHARS     102          /* character periods per 64 us line */
#define SHOWN_CHARS    64           /* the rest is SCAN ADVANCE */
/* Character clock: 14.31818 MHz dot clock / 9 dots = 1.590909 MHz. */
#define CHAR_HZ        1590909.0

#define VDM_WIRE_MAGIC 'D'
#define VDM_MSG_RESET  0x01
#define VDM_MSG_MODE   0x02
#define VDM_MSG_FRAME  0x03
#define VDM_FRAME_MS   33           /* at most ~30 updates a second */
#define VDM_FULL_MS    1000         /* compare all of screen RAM at least this often */
#define VDM_SEND_STALL_MS 15000
#define VDM_DEFAULT_TCP 13759
#define VDM_MSG_KEY    0x81
#define VDM_KQ_SIZE    256          /* keys typed ahead in the window */

static struct {
    int      installed;
    uint16_t base;
    uint8_t  port;
    uint8_t  latch;                 /* last byte written to the port */
    uint8_t  switches;              /* MODE message layout, see .h */
    int      dirty;                 /* screen RAM written (phase 2 sends it) */
    /* STATUS one-shot: when it fired, and on which clock (the CPU_SPEED
     * in force then; a change of clock ends the pulse). */
    int      status_armed;
    int      status_mhz;
    uint64_t status_at_us;

    /* vdm-display link. host NULL = no display configured. */
    char    *host;
    uint16_t port_tcp;
    SOCKET   sock;
    int      connected;
    int      warned_unreach;
    DWORD    last_reconnect_ms;
    DWORD    last_frame_ms;
    DWORD    last_full_ms;
    int      mode_sent;             /* -1 = the display has no MODE yet */
    uint8_t  shadow[VDM_RAM_SIZE];  /* what the display holds */
    int      shadow_valid;
    uint8_t  rxbuf[64];             /* part of a message from the display */
    int      rxlen;

    /* The parallel keyboard. */
    int      kbd;                   /* fitted (VDM_KBD) */
    int      kbd_bs_del;            /* VDM_KBD_BACKSPACE = del */
    uint8_t  kbd_port;              /* status; data is the next port */
    uint8_t  kq[VDM_KQ_SIZE];       /* keys from the window */
    int      kq_head, kq_tail;      /* empty when equal */
} vdm;

int      proctec_vdm_installed(void) { return vdm.installed; }
uint16_t proctec_vdm_base(void)      { return vdm.base; }
uint8_t  proctec_vdm_port(void)      { return vdm.port; }
uint8_t  proctec_vdm_port_byte(void) { return vdm.latch; }
uint8_t  proctec_vdm_switches(void)  { return vdm.switches; }

/* ------------------------------------------------------------- time */

static double wall_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)f.QuadPart;
}

/* Emulated microseconds: CPU cycles at CPU_SPEED, else the host clock. */
static double now_us(int mhz) {
    return mhz > 0 ? (double)cpu.cycles / (double)mhz : wall_us();
}

static int status_bit(void) {
    if (!vdm.status_armed) return 0;
    int mhz = g_config.cpu_speed_mhz;
    if (mhz != vdm.status_mhz) { vdm.status_armed = 0; return 0; }
    double dt = now_us(mhz) - (double)vdm.status_at_us;
    if (dt >= 0 && dt < (double)STATUS_US) return 1;
    vdm.status_armed = 0;
    return 0;
}

static int scan_advance_bit(void) {
    double chars = now_us(g_config.cpu_speed_mhz) * (CHAR_HZ / 1e6);
    double pos = chars - (double)LINE_CHARS *
                 (double)(uint64_t)(chars / (double)LINE_CHARS);
    return pos >= (double)SHOWN_CHARS;
}

/* ------------------------------------------------------------ names */

static const char *video_name(uint8_t s) {
    switch (s & 3) { case 0: return "normal"; case 1: return "reverse"; default: return "off"; }
}
static const char *cursor_name(uint8_t s) {
    switch ((s >> 2) & 3) { case 0: return "steady"; case 1: return "blink"; default: return "off"; }
}
static const char *control_name(uint8_t s) {
    switch ((s >> 4) & 3) {
    case 0:  return "show";
    case 1:  return "show-crvt";
    case 2:  return "blank-crvt";
    default: return "cursor-only";
    }
}
static const char *charset_name(uint8_t s) {
    switch ((s >> 6) & 3) { case 0: return "6574"; case 1: return "6575"; default: return "6576"; }
}

/* -------------------------------------------------------- bus hooks */

static void vdm_mem_write(uint16_t addr, uint8_t val) {
    (void)addr; (void)val;
    vdm.dirty = 1;
}

static void vdm_port_out(uint8_t port, uint8_t val) {
    (void)port;                     /* C8-CB are one port */
    if (val != vdm.latch)
        trace_printf("VDM: port %02X (picture from row %d, line %d first)",
                     val, val >> 4, val & 0x0F);
    vdm.latch = val;
    int mhz = g_config.cpu_speed_mhz;
    vdm.status_armed = 1;
    vdm.status_mhz   = mhz;
    vdm.status_at_us = (uint64_t)now_us(mhz);
}

static uint8_t vdm_port_in(uint8_t port) {
    (void)port;
    /* Bits 2-7 are not driven [VERIFY in the schematic]: the bus pull-ups
     * read 1. */
    return (uint8_t)(0xFC | (scan_advance_bit() << 1) | status_bit());
}

/* ----------------------------------------------------------- display */

static void close_socket(void) {
    if (vdm.sock != INVALID_SOCKET) {
        closesocket(vdm.sock);
        vdm.sock = INVALID_SOCKET;
    }
    vdm.connected = 0;
}

/* ----------------------------------------------------------- keyboard */

static void kq_push(uint8_t k) {
    int next = (vdm.kq_head + 1) % VDM_KQ_SIZE;
    if (next == vdm.kq_tail) return;    /* full: drop, as a real FIFO would */
    vdm.kq[vdm.kq_head] = k;
    vdm.kq_head = next;
}

static void kq_clear(void) { vdm.kq_head = vdm.kq_tail = 0; }

static int kbd_ready(void) {
    return vdm.kq_head != vdm.kq_tail || tty_rx_ready();
}

static uint8_t kbd_key(void) {
    if (vdm.kq_head != vdm.kq_tail) {
        uint8_t k = vdm.kq[vdm.kq_tail];
        vdm.kq_tail = (vdm.kq_tail + 1) % VDM_KQ_SIZE;
        return k;
    }
    return tty_rx_ready() ? tty_rx() : 0x00;
}

static uint8_t kbd_port_in(uint8_t port) {
    if (port == vdm.kbd_port)
        return kbd_ready() ? 0x00 : 0x01;
    uint8_t k = kbd_key();
    /* VDM_KBD_BACKSPACE = del: a keyboard wired to send DEL for the
     * Backspace key, as CP/M 1.4's line editing wants (it has no ^H). */
    if (k == 0x08 && vdm.kbd_bs_del)
        k = 0x7F;
    return k;
}

static void kbd_port_out(uint8_t port, uint8_t val) {
    (void)port; (void)val;          /* an input-only keyboard port */
}

static const char *kbd_status_line(void) {
    static char buf[96];
    int n = (vdm.kq_head - vdm.kq_tail + VDM_KQ_SIZE) % VDM_KQ_SIZE;
    snprintf(buf, sizeof buf, "status %02X, data %02X; %d key%s from the "
             "window waiting", vdm.kbd_port, vdm.kbd_port + 1, n,
             n == 1 ? "" : "s");
    return buf;
}

/* The keyboard is a bus card of its own (its ports are not the VDM's), so
 * MON> CARDS and the port map list it apart; the VDM card's reset and
 * snapshot handle its queue. */
static s100_card_t kbd_card = {
    .name     = "ProcTech VDM-1 keyboard",
    .port_in  = kbd_port_in,
    .port_out = kbd_port_out,
    .status   = kbd_status_line,
};

/* ----------------------------------------------------------- display */

/* Read what the display sent (KEY messages). 0 = fine, -1 = link gone. */
static int read_display(void) {
    for (;;) {
        int room = (int)sizeof vdm.rxbuf - vdm.rxlen;
        int rc = recv(vdm.sock, (char *)vdm.rxbuf + vdm.rxlen, room, 0);
        if (rc == 0) return -1;
        if (rc < 0) return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
        vdm.rxlen += rc;
        int off = 0;
        while (vdm.rxlen - off >= 4) {
            if (vdm.rxbuf[off] != VDM_WIRE_MAGIC) { off++; continue; }   /* resync */
            int len = vdm.rxbuf[off + 2] | (vdm.rxbuf[off + 3] << 8);
            if (len > (int)sizeof vdm.rxbuf - 4) { off++; continue; }
            if (vdm.rxlen - off < 4 + len) break;
            /* With the keyboard off, keys typed in the window go nowhere. */
            if (vdm.rxbuf[off + 1] == VDM_MSG_KEY && len >= 1 && vdm.kbd)
                kq_push(vdm.rxbuf[off + 4]);
            off += 4 + len;
        }
        memmove(vdm.rxbuf, vdm.rxbuf + off, (size_t)(vdm.rxlen - off));
        vdm.rxlen -= off;
    }
}

static void warn_unreach(void) {
    if (!vdm.warned_unreach) {
        bglog("vdm: cannot reach display at %s:%d (will retry)\n",
              vdm.host, vdm.port_tcp);
        vdm.warned_unreach = 1;
    }
}

/* Non-blocking connect, finished by poll_connect on a later tick, so the
 * CPU never waits for the display (as the VIO, SDI and Dazzler do). */
static void start_connect(void) {
    static int wsa_inited = 0;
    if (!wsa_inited) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
        wsa_inited = 1;
    }
    vdm.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (vdm.sock == INVALID_SOCKET) return;
    u_long nb = 1;
    ioctlsocket(vdm.sock, FIONBIO, &nb);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(vdm.port_tcp);
    if (inet_pton(AF_INET, vdm.host, &addr.sin_addr) != 1) {
        if (!vdm.warned_unreach) {
            fprintf(stderr, "vdm: invalid VDM_HOST '%s' (use dotted-quad IPv4)\n",
                    vdm.host);
            vdm.warned_unreach = 1;
        }
        close_socket();
        return;
    }
    if (connect(vdm.sock, (struct sockaddr *)&addr, sizeof addr) == 0) {
        vdm.connected = 1;
        return;
    }
    if (WSAGetLastError() == WSAEWOULDBLOCK) return;
    warn_unreach();
    close_socket();
}

static void poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(vdm.sock, &wr); FD_SET(vdm.sock, &ex);
    struct timeval tv = {0, 0};
    if (select(PLAT_NFDS(vdm.sock), NULL, &wr, &ex, &tv) <= 0) return;
    if (FD_ISSET(vdm.sock, &wr) && !FD_ISSET(vdm.sock, &ex)) {
        int err = 0;
        socklen_t len = (socklen_t)sizeof err;
        if (getsockopt(vdm.sock, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 &&
            err == 0) {
            vdm.connected = 1;
            return;
        }
    }
    warn_unreach();
    close_socket();
}

/* A display busy in a window move or resize stops reading; wait for it
 * rather than dropping the link mid-message (see the SDI card). */
static int wait_writable(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(vdm.sock, &wr); FD_SET(vdm.sock, &ex);
    struct timeval tv = { VDM_SEND_STALL_MS / 1000, (VDM_SEND_STALL_MS % 1000) * 1000 };
    int n = select(PLAT_NFDS(vdm.sock), NULL, &wr, &ex, &tv);
    if (n <= 0 || FD_ISSET(vdm.sock, &ex)) return 0;
    return FD_ISSET(vdm.sock, &wr) ? 1 : 0;
}

/* One message: header + payload in a single write. 0 = sent. */
static int send_msg(uint8_t cmd, const uint8_t *payload, int len) {
    static uint8_t buf[4 + 2 + VDM_RAM_SIZE];
    if (len < 0 || len > (int)sizeof buf - 4) return -1;
    buf[0] = VDM_WIRE_MAGIC;
    buf[1] = cmd;
    buf[2] = (uint8_t)(len & 0xFF);
    buf[3] = (uint8_t)(len >> 8);
    if (len) memcpy(buf + 4, payload, (size_t)len);
    int total = 4 + len, off = 0;
    while (off < total) {
        int rc = send(vdm.sock, (const char *)buf + off, total - off, 0);
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEWOULDBLOCK && wait_writable()) continue;
            trace_printf("VDM: send failed, dropping display");
            return -1;
        }
        off += rc;
    }
    return 0;
}

/* Send the run of screen bytes that differ from the shadow, all 1K when
 * the shadow is not valid (a new display). 0 = fine. */
static int send_changes(void) {
    uint8_t now[VDM_RAM_SIZE];
    for (int i = 0; i < VDM_RAM_SIZE; i++)
        now[i] = g_mem[(uint16_t)(vdm.base + i)];   /* the card's own RAM, as the VIO */
    int first = 0, last = VDM_RAM_SIZE - 1;
    if (vdm.shadow_valid) {
        while (first < VDM_RAM_SIZE && now[first] == vdm.shadow[first]) first++;
        if (first == VDM_RAM_SIZE) return 0;
        while (now[last] == vdm.shadow[last]) last--;
    }
    int n = last - first + 1;
    uint8_t p[2 + VDM_RAM_SIZE];
    p[0] = (uint8_t)(first & 0xFF);
    p[1] = (uint8_t)(first >> 8);
    memcpy(p + 2, now + first, (size_t)n);
    if (send_msg(VDM_MSG_FRAME, p, 2 + n) != 0) return -1;
    memcpy(vdm.shadow + first, now + first, (size_t)n);
    vdm.shadow_valid = 1;
    return 0;
}

static void vdm_tick(void) {
    if (!vdm.host) return;
    DWORD now = GetTickCount();

    if (!vdm.connected) {
        if (vdm.sock != INVALID_SOCKET) poll_connect();
        if (vdm.sock == INVALID_SOCKET && now - vdm.last_reconnect_ms >= 1000) {
            vdm.last_reconnect_ms = now;
            start_connect();
        }
        if (!vdm.connected) return;
        /* New display: it holds nothing, so send everything. */
        vdm.warned_unreach = 0;
        vdm.shadow_valid = 0;
        vdm.mode_sent = -1;
        vdm.last_frame_ms = now - VDM_FRAME_MS;
        if (send_msg(VDM_MSG_RESET, NULL, 0) != 0) { close_socket(); return; }
        bglog_info("vdm: display connected at %s:%d\n", vdm.host, vdm.port_tcp);
    }

    if (read_display() != 0) {
        bglog_info("vdm: display closed\n");
        close_socket();
        return;
    }

    if (now - vdm.last_frame_ms < VDM_FRAME_MS) return;
    vdm.last_frame_ms = now;

    int mode = (vdm.latch << 8) | vdm.switches;
    if (vdm.mode_sent != mode) {
        uint8_t m[2] = { vdm.latch, vdm.switches };
        if (send_msg(VDM_MSG_MODE, m, 2) != 0) { close_socket(); return; }
        vdm.mode_sent = mode;
    }
    /* Writes the watch cannot see (DMA, a restore) are caught by the
     * regular full compare; with nothing changed it sends nothing. */
    if (vdm.dirty || !vdm.shadow_valid || now - vdm.last_full_ms >= VDM_FULL_MS) {
        vdm.dirty = 0;
        vdm.last_full_ms = now;
        if (send_changes() != 0) { close_socket(); return; }
    }
}

static void vdm_shutdown(void) {
    close_socket();
}

/* RESET clears the STATUS one-shot; the port latches IC31/IC32 have no
 * reset line [VERIFY], so the scroll byte stays. Screen RAM keeps its
 * contents. The keyboard queue is emptied. */
static void vdm_reset(void) {
    vdm.status_armed = 0;
    kq_clear();
}

static const char *vdm_status_line(void) {
    static char buf[260];
    char disp[64];
    uint8_t l = vdm.latch, s = vdm.switches;
    if (!vdm.host)
        snprintf(disp, sizeof disp, "none");
    else
        snprintf(disp, sizeof disp, "%s:%d %s", vdm.host, vdm.port_tcp,
                 vdm.connected ? "connected" : "not connected");
    snprintf(buf, sizeof buf,
             "%04X-%04X screen, port %02X-%02X = %02X (row %d, line %d)  "
             "video %s, cursor %s, control %s, ROM %s  display: %s",
             vdm.base, vdm.base + VDM_RAM_SIZE - 1,
             vdm.port, vdm.port + VDM_NPORTS - 1, l, l >> 4, l & 0x0F,
             video_name(s), cursor_name(s), control_name(s), charset_name(s),
             disp);
    return buf;
}

/* Snapshot (VDM1_CARD.md section 10): the port byte, plus the switches,
 * base and port it was saved with. The RAM is in the memory image; the
 * one-shot is dropped. */
static void vdm_serialize(FILE *f) {
    fputc(VDM_SNAPSHOT_VERSION & 0xFF, f);
    fputc((VDM_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(vdm.latch, f);
    fputc(vdm.switches, f);
    fputc(vdm.base & 0xFF, f);
    fputc(vdm.base >> 8, f);
    fputc(vdm.port, f);
}

static void vdm_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != VDM_SNAPSHOT_VERSION) {
        fprintf(stderr, "vdm: snapshot version %d unsupported; state unchanged\n",
                version);
        return;
    }
    int l = fgetc(f), s = fgetc(f), b0 = fgetc(f), b1 = fgetc(f), p = fgetc(f);
    if (l < 0 || s < 0 || b0 < 0 || b1 < 0 || p < 0) return;
    vdm.latch = (uint8_t)l;
    vdm.status_armed = 0;
    kq_clear();                    /* typed-ahead keys are not saved */
    vdm.dirty = 1;
    vdm.shadow_valid = 0;          /* restored RAM: resend the screen */
    vdm.mode_sent = -1;
    uint16_t base = (uint16_t)(b0 | (b1 << 8));
    if (base != vdm.base || (uint8_t)p != vdm.port || (uint8_t)s != vdm.switches)
        fprintf(stderr, "vdm: snapshot was saved with VDM_BASE %04X, VDM_PORT "
                "%02X, switches %02X; this profile has %04X, %02X, %02X "
                "(the profile's settings stay)\n",
                base, p, s, vdm.base, vdm.port, vdm.switches);
}

static s100_card_t vdm_card = {
    .name        = "ProcTech VDM-1",
    .reset       = vdm_reset,
    .shutdown    = vdm_shutdown,
    .tick        = vdm_tick,
    .port_in     = vdm_port_in,
    .port_out    = vdm_port_out,
    .mem_write   = vdm_mem_write,
    .status      = vdm_status_line,
    .serialize   = vdm_serialize,
    .deserialize = vdm_deserialize,
};

/* ------------------------------------------------------------- init */

void proctec_vdm_init(void) {
    memset(&vdm, 0, sizeof vdm);
    vdm.sock = INVALID_SOCKET;
    vdm.mode_sent = -1;
    vdm.base = g_config.vdm_base;
    vdm.port = g_config.vdm_port;
    vdm.switches = (uint8_t)((g_config.vdm_video & 3) |
                             ((g_config.vdm_cursor & 3) << 2) |
                             ((g_config.vdm_control & 3) << 4) |
                             ((g_config.vdm_charset & 3) << 6));
    vdm.latch = 0;                  /* power-on value (proposed: 00) */

    uint8_t ports[VDM_NPORTS];
    for (int i = 0; i < VDM_NPORTS; i++) ports[i] = (uint8_t)(vdm.port + i);
    s100_register(&vdm_card, ports, VDM_NPORTS, vdm.base, VDM_RAM_SIZE);
    vdm.installed = 1;
    if (g_config.vdm_kbd) {
        vdm.kbd = 1;
        vdm.kbd_port = g_config.vdm_kbd_port;
        vdm.kbd_bs_del = g_config.vdm_kbd_bs_del;
        uint8_t kp[2] = { vdm.kbd_port, (uint8_t)(vdm.kbd_port + 1) };
        s100_register(&kbd_card, kp, 2, 0, 0);
    }
    if (g_config.vdm_host && g_config.vdm_host[0]) {
        vdm.host = _strdup(g_config.vdm_host);
        vdm.port_tcp = g_config.vdm_port_tcp ? g_config.vdm_port_tcp : VDM_DEFAULT_TCP;
    }
    log_status("vdm: screen %04X-%04X, port %02X-%02X, video %s, cursor %s, "
               "control %s, ROM %s\n",
               vdm.base, vdm.base + VDM_RAM_SIZE - 1, vdm.port,
               vdm.port + VDM_NPORTS - 1, video_name(vdm.switches),
               cursor_name(vdm.switches), control_name(vdm.switches),
               charset_name(vdm.switches));
    if (vdm.kbd)
        log_status("vdm: keyboard at %02X-%02X\n", vdm.kbd_port, vdm.kbd_port + 1);
    if (vdm.host)
        log_status("vdm: display target %s:%d\n", vdm.host, vdm.port_tcp);
    else
        log_status("vdm: no display configured (VDM_HOST)\n");
}
