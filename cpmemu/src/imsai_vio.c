/* imsai_vio.c - IMSAI VIO video board (VIO_CARD.md).
 *
 * The board is a 4K block of memory and nothing else: 2K of screen RAM
 * whose top byte doubles as the command port, then 2K of firmware ROM.
 * Screen reads are plain RAM reads (the CPU path is not slowed); the
 * card watches writes to the RAM half so it can latch the command byte
 * and know the screen changed.
 *
 * The picture is drawn by vio-display (VIO_CARD.md section 6). cpmemu
 * connects to it at VIO_HOST:VIO_PORT_TCP and retries every second, so
 * either may start first. Messages are a 4-byte header, u8 'V', u8 cmd,
 * u16 len (little-endian), then len bytes:
 *   01 RESET  card -> display  none
 *   02 MODE   card -> display  u8 latch (D0-D4 of the command port)
 *   03 FRAME  card -> display  u16 offset from the board's base, bytes
 *   81 KEY    display -> card  u8 byte typed in the window
 * At most 30 times a second the card compares screen RAM with what the
 * display last got and sends the changed run.
 *
 * Keyboard. The VIO has none of its own: on an IMSAI the keyboard is a
 * serial port, SIO-2 channel B (ports 04/05). The `vio:` serial backend
 * (any channel; imsai_vio_kbd_backend) is that keyboard: its input is the
 * keys typed in vio-display, and also the keys typed at the cpmemu
 * console. A channel only takes a byte when the program polls it, so a
 * console key goes to whichever channel the running program reads: the
 * MPU-A monitor on channel A, CP/M with CON: = CRT: on channel B. */

#include "imsai_vio.h"
#include "s100.h"
#include "memory.h"
#include "hex.h"
#include "config.h"
#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bglog.h"
#include "tty.h"
#include "serial.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"

#define VIO_SNAPSHOT_VERSION 1

#define VIO_RAM_SIZE  0x0800
#define VIO_ROM_OFF   0x0800
#define VIO_ROM_SIZE  0x0800
#define VIO_CMD_OFF   0x07FF
#define VIO_LATCH_MASK 0x1F    /* D0-D4 reach the 74LS374 (U41) */

#define VIO_WIRE_MAGIC 'V'
#define VIO_MSG_RESET  0x01
#define VIO_MSG_MODE   0x02
#define VIO_MSG_FRAME  0x03
#define VIO_MSG_KEY    0x81
#define VIO_KQ_SIZE    256     /* keys typed ahead in the window */
#define VIO_FRAME_MS   33      /* at most ~30 updates a second */
#define VIO_FULL_MS    1000    /* compare all of screen RAM at least this often */
#define VIO_SEND_STALL_MS 15000

static struct {
    int      installed;
    uint16_t base;
    uint8_t  latch;
    char    *rom_path;         /* NULL = empty socket */

    /* vio-display link. host NULL = no display configured. */
    char    *host;
    uint16_t port_tcp;
    SOCKET   sock;
    int      connected;
    int      warned_unreach;
    DWORD    last_reconnect_ms;
    DWORD    last_frame_ms;
    DWORD    last_full_ms;
    int      dirty;            /* a CPU write landed in screen RAM */
    int      latch_sent;       /* -1 = the display has no MODE yet */
    uint8_t  shadow[VIO_RAM_SIZE];   /* what the display holds */
    int      shadow_valid;
    uint8_t  rxbuf[64];        /* partial message from the display */
    int      rxlen;
} vio;

/* ----------------------------------------------------------- keyboard */

/* Keys from vio-display. Lives outside `vio` so the backend works (and
 * the queue is empty, not garbage) even before or without the card. */
static uint8_t kq[VIO_KQ_SIZE];
static int     kq_head, kq_tail;     /* empty when equal */

static void kq_push(uint8_t k) {
    int next = (kq_head + 1) % VIO_KQ_SIZE;
    if (next == kq_tail) return;     /* full: drop, as a real FIFO would */
    kq[kq_head] = k;
    kq_head = next;
}

static void kq_clear(void) { kq_head = kq_tail = 0; }

static int kbd_rx_ready(serial_backend_t *b) {
    (void)b;
    return kq_head != kq_tail || tty_rx_ready();
}

static uint8_t kbd_rx(serial_backend_t *b) {
    (void)b;
    if (kq_head != kq_tail) {
        uint8_t k = kq[kq_tail];
        kq_tail = (kq_tail + 1) % VIO_KQ_SIZE;
        return k;
    }
    return tty_rx();
}

/* A keyboard has nothing to show: output to it is dropped. */
static void kbd_tx(serial_backend_t *b, uint8_t v) { (void)b; (void)v; }

static serial_backend_t kbd_backend = {
    .name     = "vio:",
    .rx_ready = kbd_rx_ready,
    .rx       = kbd_rx,
    .tx       = kbd_tx,
};

serial_backend_t *imsai_vio_kbd_backend(void) { return &kbd_backend; }

uint8_t  imsai_vio_latch(void) { return vio.latch; }
uint16_t imsai_vio_base(void)  { return vio.base; }

/* <folder of cpmemu.exe>/rom/viofm1.hex: where the package keeps it. */
static char *default_rom_path(void) {
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, sizeof buf);
    if (n == 0 || n >= sizeof buf) return NULL;
    char *sep = NULL;
    for (char *p = buf; *p; p++) if (*p == '\\' || *p == '/') sep = p;
    if (!sep) return NULL;
    char s = *sep;
    sep[1] = 0;
    size_t need = strlen(buf) + 32;
    char *out = (char *)malloc(need);
    if (out) snprintf(out, need, "%srom%cviofm1.hex", buf, s);
    return out;
}

static const char *mode_name(uint8_t l) {
    switch ((l >> 2) & 3) {
    case 0:  return "blank";
    case 1:  return "upper 128";
    case 2:  return "lower 128";
    default: return "256 graphics";
    }
}

/* ---------------------------------------------------------- bus hooks */

static void vio_mem_write(uint16_t addr, uint8_t val) {
    /* The RAM byte is already stored; the command port also latches. */
    if ((uint16_t)(addr - vio.base) == VIO_CMD_OFF) {
        uint8_t l = (uint8_t)(val & VIO_LATCH_MASK);
        if (l != vio.latch)
            trace_printf("VIO: command %02X (%d cols, %d lines, %s%s)", l,
                         (l & 1) ? 40 : 80, (l & 2) ? 12 : 24, mode_name(l),
                         (l & 0x10) ? ", reverse" : "");
        vio.latch = l;
    }
    vio.dirty = 1;
}

/* ------------------------------------------------------------ display */

static void close_socket(void) {
    if (vio.sock != INVALID_SOCKET) {
        closesocket(vio.sock);
        vio.sock = INVALID_SOCKET;
    }
    vio.connected = 0;
    vio.rxlen = 0;
}

/* Read what the display sent (KEY messages). 0 = fine, -1 = link gone. */
static int read_display(void) {
    for (;;) {
        int room = (int)sizeof vio.rxbuf - vio.rxlen;
        int rc = recv(vio.sock, (char *)vio.rxbuf + vio.rxlen, room, 0);
        if (rc == 0) return -1;
        if (rc < 0) return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
        vio.rxlen += rc;
        int off = 0;
        while (vio.rxlen - off >= 4) {
            if (vio.rxbuf[off] != VIO_WIRE_MAGIC) { off++; continue; }   /* resync */
            int len = vio.rxbuf[off + 2] | (vio.rxbuf[off + 3] << 8);
            if (len > (int)sizeof vio.rxbuf - 4) { off++; continue; }
            if (vio.rxlen - off < 4 + len) break;
            if (vio.rxbuf[off + 1] == VIO_MSG_KEY && len >= 1)
                kq_push(vio.rxbuf[off + 4]);
            off += 4 + len;
        }
        memmove(vio.rxbuf, vio.rxbuf + off, (size_t)(vio.rxlen - off));
        vio.rxlen -= off;
    }
}

static void warn_unreach(void) {
    if (!vio.warned_unreach) {
        bglog("vio: cannot reach display at %s:%d (will retry)\n",
              vio.host, vio.port_tcp);
        vio.warned_unreach = 1;
    }
}

/* Non-blocking connect, finished by poll_connect on a later tick, so
 * the CPU never waits for the display (as the SDI and Dazzler do). */
static void start_connect(void) {
    static int wsa_inited = 0;
    if (!wsa_inited) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
        wsa_inited = 1;
    }
    vio.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (vio.sock == INVALID_SOCKET) return;
    u_long nb = 1;
    ioctlsocket(vio.sock, FIONBIO, &nb);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(vio.port_tcp);
    if (inet_pton(AF_INET, vio.host, &addr.sin_addr) != 1) {
        if (!vio.warned_unreach) {
            fprintf(stderr, "vio: invalid VIO_HOST '%s' (use dotted-quad IPv4)\n",
                    vio.host);
            vio.warned_unreach = 1;
        }
        close_socket();
        return;
    }
    if (connect(vio.sock, (struct sockaddr *)&addr, sizeof addr) == 0) {
        vio.connected = 1;
        return;
    }
    if (WSAGetLastError() == WSAEWOULDBLOCK) return;
    warn_unreach();
    close_socket();
}

static void poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(vio.sock, &wr); FD_SET(vio.sock, &ex);
    struct timeval tv = {0, 0};
    if (select(PLAT_NFDS(vio.sock), NULL, &wr, &ex, &tv) <= 0) return;
    if (FD_ISSET(vio.sock, &wr) && !FD_ISSET(vio.sock, &ex)) {
        int err = 0;
        socklen_t len = (socklen_t)sizeof err;
        if (getsockopt(vio.sock, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == 0 &&
            err == 0) {
            vio.connected = 1;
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
    FD_SET(vio.sock, &wr); FD_SET(vio.sock, &ex);
    struct timeval tv = { VIO_SEND_STALL_MS / 1000, (VIO_SEND_STALL_MS % 1000) * 1000 };
    int n = select(PLAT_NFDS(vio.sock), NULL, &wr, &ex, &tv);
    if (n <= 0 || FD_ISSET(vio.sock, &ex)) return 0;
    return FD_ISSET(vio.sock, &wr) ? 1 : 0;
}

/* One message: header + payload in a single write. 0 = sent. */
static int send_msg(uint8_t cmd, const uint8_t *payload, int len) {
    static uint8_t buf[4 + 2 + VIO_RAM_SIZE];
    if (len < 0 || len > (int)sizeof buf - 4) return -1;
    buf[0] = VIO_WIRE_MAGIC;
    buf[1] = cmd;
    buf[2] = (uint8_t)(len & 0xFF);
    buf[3] = (uint8_t)(len >> 8);
    if (len) memcpy(buf + 4, payload, (size_t)len);
    int total = 4 + len, off = 0;
    while (off < total) {
        int rc = send(vio.sock, (const char *)buf + off, total - off, 0);
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEWOULDBLOCK && wait_writable()) continue;
            trace_printf("VIO: send failed, dropping display");
            return -1;
        }
        off += rc;
    }
    return 0;
}

/* Send the run of screen bytes that differ from the shadow, all 2K when
 * the shadow is not valid (a new display). 0 = fine. */
static int send_changes(void) {
    const uint8_t *src = &g_mem[vio.base];
    int first, last;
    if (vio.shadow_valid) {
        first = 0;
        while (first < VIO_RAM_SIZE && src[first] == vio.shadow[first]) first++;
        if (first == VIO_RAM_SIZE) return 0;
        last = VIO_RAM_SIZE - 1;
        while (src[last] == vio.shadow[last]) last--;
    } else {
        first = 0;
        last = VIO_RAM_SIZE - 1;
    }
    int n = last - first + 1;
    uint8_t p[2 + VIO_RAM_SIZE];
    p[0] = (uint8_t)(first & 0xFF);
    p[1] = (uint8_t)(first >> 8);
    memcpy(p + 2, src + first, (size_t)n);
    if (send_msg(VIO_MSG_FRAME, p, 2 + n) != 0) return -1;
    memcpy(vio.shadow + first, src + first, (size_t)n);
    vio.shadow_valid = 1;
    return 0;
}

static void vio_tick(void) {
    if (!vio.host) return;
    DWORD now = GetTickCount();

    if (!vio.connected) {
        if (vio.sock != INVALID_SOCKET) poll_connect();
        if (vio.sock == INVALID_SOCKET && now - vio.last_reconnect_ms >= 1000) {
            vio.last_reconnect_ms = now;
            start_connect();
        }
        if (!vio.connected) return;
        /* New display: it holds nothing, so send everything. */
        vio.warned_unreach = 0;
        vio.shadow_valid = 0;
        vio.latch_sent = -1;
        vio.last_frame_ms = now - VIO_FRAME_MS;
        if (send_msg(VIO_MSG_RESET, NULL, 0) != 0) { close_socket(); return; }
        bglog_info("vio: display connected at %s:%d\n", vio.host, vio.port_tcp);
    }

    if (read_display() != 0) {
        bglog_info("vio: display closed\n");
        close_socket();
        return;
    }

    if (now - vio.last_frame_ms < VIO_FRAME_MS) return;
    vio.last_frame_ms = now;

    if (vio.latch_sent != vio.latch) {
        uint8_t l = vio.latch;
        if (send_msg(VIO_MSG_MODE, &l, 1) != 0) { close_socket(); return; }
        vio.latch_sent = l;
    }
    /* Writes the watch cannot see (a banked or DMA write) are caught by
     * the regular full compare; with nothing changed it sends nothing. */
    if (vio.dirty || !vio.shadow_valid || now - vio.last_full_ms >= VIO_FULL_MS) {
        vio.dirty = 0;
        vio.last_full_ms = now;
        if (send_changes() != 0) { close_socket(); return; }
    }
}

static void vio_shutdown(void) {
    close_socket();
}

/* RESET clears the latch (screen blank) [VERIFY: U41's reset wiring];
 * the static 2102s keep the screen. The firmware's INIT sets 08h. */
static void vio_reset(void) {
    vio.latch = 0;
    kq_clear();
}

static const char *vio_status_line(void) {
    static char buf[200];
    char disp[64];
    uint8_t l = vio.latch;
    if (!vio.host)
        snprintf(disp, sizeof disp, "none");
    else
        snprintf(disp, sizeof disp, "%s:%d %s", vio.host, vio.port_tcp,
                 vio.connected ? "connected" : "not connected");
    snprintf(buf, sizeof buf,
             "%04X-%04X screen, %04X-%04X %s  cmd=%02X (%dx%d, %s%s)  display: %s",
             vio.base, vio.base + VIO_RAM_SIZE - 1,
             vio.base + VIO_ROM_OFF, vio.base + VIO_ROM_OFF + VIO_ROM_SIZE - 1,
             vio.rom_path ? "firmware" : "empty socket",
             l, (l & 1) ? 40 : 80, (l & 2) ? 12 : 24, mode_name(l),
             (l & 0x10) ? ", reverse" : "", disp);
    return buf;
}

static void vio_serialize(FILE *f) {
    fputc(VIO_SNAPSHOT_VERSION & 0xFF, f);
    fputc((VIO_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(vio.latch, f);
}

static void vio_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != VIO_SNAPSHOT_VERSION) {
        fprintf(stderr, "vio: snapshot version %d unsupported; state unchanged\n",
                version);
        return;
    }
    int l = fgetc(f);
    if (l < 0) return;
    vio.latch = (uint8_t)(l & VIO_LATCH_MASK);
    vio.shadow_valid = 0;          /* restored RAM: resend the screen */
    vio.latch_sent = -1;
}

static s100_card_t vio_card = {
    .name        = "IMSAI VIO",
    .reset       = vio_reset,
    .shutdown    = vio_shutdown,
    .mem_write   = vio_mem_write,
    .tick        = vio_tick,
    .status      = vio_status_line,
    .serialize   = vio_serialize,
    .deserialize = vio_deserialize,
};

/* --------------------------------------------------------------- init */

static int load_rom(char *err, size_t errlen) {
    hex_result_t r;
    if (hex_load(vio.rom_path, HEX_MODE_ROM, NULL, &r) != 0 || !r.any_loaded) {
        snprintf(err, errlen,
                 "VIO firmware load FAILED - cannot load '%s'.\n"
                 "Check VIO_ROM in your .cnf (resolved relative to that .cnf's\n"
                 "folder; unset = rom\\viofm1.hex beside cpmemu), or set\n"
                 "VIO_ROM = none for an empty socket.\n", vio.rom_path);
        return -1;
    }
    uint16_t lo = (uint16_t)(vio.base + VIO_ROM_OFF);
    uint16_t hi = (uint16_t)(lo + VIO_ROM_SIZE - 1);
    if (r.first_addr < lo || r.last_addr > hi) {
        snprintf(err, errlen,
                 "VIO firmware '%s' loads at %04X-%04X,\n"
                 "outside the board's ROM window %04X-%04X (VIO_BASE = %04X).\n"
                 "The stock firmware is assembled for VIO_BASE = F000.\n",
                 vio.rom_path, r.first_addr, r.last_addr, lo, hi, vio.base);
        return -1;
    }
    return 0;
}

int imsai_vio_init(char *err, size_t errlen) {
    memset(&vio, 0, sizeof vio);
    vio.base = g_config.vio_base;
    vio.sock = INVALID_SOCKET;
    vio.latch_sent = -1;

    /* Two boards answering the same addresses is a dead machine with no
     * visible cause, so refuse (VIO_CARD.md section 5). Only ROM= has
     * marked ROM at this point. */
    for (uint32_t a = vio.base; a < (uint32_t)vio.base + 0x1000; a++) {
        if (mem_is_rom((uint16_t)a)) {
            snprintf(err, errlen,
                     "VIO clash - the boot ROM (ROM = %s)\n"
                     "occupies %04X, inside the VIO's block %04X-%04X.\n"
                     "The VIO firmware sits where MEMON/80 does (F800). A VIO\n"
                     "machine boots from the MPU-A ROM instead:\n"
                     "    ROM       = ../rom/mpu-a-rom.hex\n"
                     "    AUTOSTART = D800\n",
                     g_config.rom_path ? g_config.rom_path : "?",
                     (unsigned)a, vio.base, vio.base + 0x0FFF);
            return -1;
        }
    }

    const char *cfg = g_config.vio_rom_path;
    if (cfg && _stricmp(cfg, "none") == 0) {
        vio.rom_path = NULL;
    } else if (cfg) {
        vio.rom_path = _strdup(cfg);
    } else {
        vio.rom_path = default_rom_path();
        if (!vio.rom_path) {
            snprintf(err, errlen, "VIO: cannot find cpmemu's folder for "
                     "rom\\viofm1.hex; set VIO_ROM.\n");
            return -1;
        }
    }
    if (vio.rom_path && load_rom(err, errlen) != 0) return -1;

    if (g_config.vio_host && g_config.vio_host[0]) {
        vio.host = _strdup(g_config.vio_host);
        vio.port_tcp = g_config.vio_port_tcp ? g_config.vio_port_tcp : 13758;
    }

    s100_register(&vio_card, NULL, 0, vio.base, VIO_RAM_SIZE);
    vio.installed = 1;
    vio.latch = 0;
    log_status("vio: screen %04X-%04X, firmware %s\n",
               vio.base, vio.base + VIO_RAM_SIZE - 1,
               vio.rom_path ? vio.rom_path : "none (empty socket)");
    if (vio.host)
        log_status("vio: display target %s:%d\n", vio.host, vio.port_tcp);
    else
        log_status("vio: no display configured (VIO_HOST)\n");
    return 0;
}

void imsai_vio_power_on(void) {
    if (!vio.installed || !vio.rom_path) return;
    char err[256];
    if (load_rom(err, sizeof err) != 0)
        fprintf(stderr, "power-on: %s", err);
}
