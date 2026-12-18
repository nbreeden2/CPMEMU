#include "fif.h"
#include "memory.h"
#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* winsock2.h must come before windows.h to avoid winsock.h collision */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"

/* ---- FIF=local (Path A) -------------------------------------------------
 * Optional in-process disk backend: instead of base64/CRC-framing each DD
 * over TCP to fdcServer, run it through the C disk core (the local-use-only
 * `fifc` module). Entirely gated by FIF_LOCAL so the default distributable
 * build is unchanged and never links fifc. A local build adds `/I ..\fifc`,
 * the fifc *.c sources, and -DFIF_LOCAL. */
#ifdef FIF_LOCAL
#include "fif_local_glue.h"
#include "fif_directory.h"       /* fif_warn_hook */
#include "bglog.h"
/* Host-memory hooks the glue calls; forward to memory.h's inlines. */
uint8_t fif_host_mem_read(uint16_t a)             { return mem_read(a); }
void    fif_host_mem_write(uint16_t a, uint8_t v) { mem_write(a, v); }
#include "disk_activity.h"

/* Drive list for the disk activity view (DISK_DISPLAY.md section 5). */
static int fif_da_list(da_drive_t *out, int max) {
    int n = 0;
    for (int i = 0; i < 5 && n < max; i++) {
        char letter, path[260];
        int unit, type, tracks, sectors, wp;
        if (fif_local_drive_geom(i, &letter, &unit, &type, &tracks, &sectors,
                                 &wp, path, sizeof path) != 0) continue;
        da_drive_t *d = &out[n++];
        memset(d, 0, sizeof *d);
        snprintf(d->label, sizeof d->label, "%c:", letter);
        d->unit    = unit;
        d->kind    = (tracks > 77) ? DA_KIND_HARD : DA_KIND_8IN;
        d->cyls    = tracks;
        d->heads   = 1;
        d->spt     = sectors;
        d->secsize = 128;                /* FIF sectors are always 128 bytes */
        d->mounted = (type != 0);
        d->ro      = wp;
        const char *base = path;     /* show the image / folder name only */
        for (const char *q = path; *q; q++)
            if (*q == '/' || *q == '\\') base = q + 1;
        snprintf(d->name, sizeof d->name, "%s", base);
    }
    return n;
}

/* ---- disk timing (DISK_DISPLAY.md 9.1) ----------------------------------
 * With FIF_TIMING on, OUT FDh captures the DD and asks the timing model how
 * long the drive takes; nothing is written until then, so the BIOS spins on
 * the result byte it zeroed, as it did on the real board. The card's tick
 * runs the DD when the time is up. A second OUT FDh while one is pending is
 * a new command: the pending one is dropped, no data moved. */
#include "disk_timing.h"

static struct {
    int      pending;
    uint16_t addr;
    uint8_t  dd[7];
    uint64_t done_at;              /* dt_now() microseconds */
} g_tm;

/* Run a DD through fifc and record it for the disk activity view. */
static void local_run(uint16_t addr, const uint8_t dd[7]) {
    fif_local_execute_ddbytes(addr, dd);
    int op = ((dd[0] >> 4) == 0x2) ? DA_READ
           : ((dd[0] >> 4) == 0x1) ? DA_WRITE : 0;
    if (op)
        da_access(DA_FIF, dd[0] & 0x0F, op, dd[3], 0, dd[4],
                  dd[5] | (dd[6] << 8), mem_read((uint16_t)(addr + 1)));
}

/* Sectors per track of a mounted unit, 0 if none. */
static int unit_spt(int unit) {
    for (int i = 0; i < 5; i++) {
        char letter, path[260];
        int u, type, tracks, sectors, wp;
        if (fif_local_drive_geom(i, &letter, &u, &type, &tracks, &sectors,
                                 &wp, path, sizeof path) != 0) continue;
        if (u == unit) return type ? sectors : 0;
    }
    return 0;
}

/* Finish the pending DD now (its time is up, timing was switched off, or a
 * snapshot is being saved). */
static void timing_done(void) {
    if (!g_tm.pending) return;
    g_tm.pending = 0;
    local_run(g_tm.addr, g_tm.dd);
}

void fif_tick(void) {
    if (g_tm.pending && dt_now() >= g_tm.done_at) timing_done();
}

void fif_timing_cancel(void) { g_tm.pending = 0; }

/* A DD from OUT FDh. Returns 1 when it was handled here. */
static int local_dd(uint16_t addr) {
    if (!fif_local_active()) return 0;
    uint8_t dd[7];
    for (int i = 0; i < 7; i++) dd[i] = mem_read((uint16_t)(addr + i));
    g_tm.pending = 0;                              /* a new command */
    int cmd = dd[0] >> 4, unit = dd[0] & 0x0F;
    int spt = (cmd == 0x1 || cmd == 0x2) && dt_enabled(DA_FIF) ? unit_spt(unit) : 0;
    if (spt > 0) {
        int sec = dd[4] > 0 ? dd[4] - 1 : 0;       /* the FIF counts from 1 */
        g_tm.done_at = dt_now() + dt_access(DA_FIF, unit, dd[3], sec, spt);
        g_tm.addr = addr;
        memcpy(g_tm.dd, dd, sizeof dd);
        g_tm.pending = 1;
        return 1;
    }
    local_run(addr, dd);                           /* untimed: at once */
    return 1;
}

/* Mount the diskmap and activate FIF=local. Call once at startup when the
 * CNF selects FIF=local. Returns drives mounted (>=0) or -1 (no map). */
static void fif_warn_to_log(const char *msg) { bglog("FIF: %s", msg); }

int fif_local_enable(const char *diskmap_path) {
    fif_warn_hook = fif_warn_to_log;
    int r = fif_local_init(diskmap_path);
    if (fif_local_active()) {
        da_register(DA_FIF, "IMSAI FIF (internal)", fif_da_list);
        dt_register_flush(DA_FIF, timing_done);
    }
    return r;
}
#else
void fif_tick(void) {}
void fif_timing_cancel(void) {}
#endif

/* ====================================================================== */
/* Wire protocol constants (from fdcServer's fdc/transport/protocol.py)    */
/* ====================================================================== */

#define FRAME_CMD   '&'
#define FRAME_ERR   '#'
#define FRAME_BAD   '*'
#define FRAME_IGN   '@'
#define FRAME_INIT  '^'
#define FRAME_MGT   '?'
#define FRAME_END   '\n'

#define FIF_SECTOR_SIZE 128

/* Result codes */
#define FIF_OK          0x01
#define FIF_IGNORED     0x00
#define FIF_NOT_READY   0xA1   /* returned when we can't reach fdcServer */

/* FIF DD layout in CP/M's RAM (bytes at DD address) */
#define DD_CMD   0   /* unit nibble + command nibble (high) */
#define DD_RES   1   /* result byte (we write here on response) */
#define DD_HTRK  2   /* track high (not used on wire) */
#define DD_LTRK  3   /* track low */
#define DD_SEC   4   /* sector */
#define DD_DMAL  5   /* DMA low */
#define DD_DMAH  6   /* DMA high */
#define DD_LEN   7

#define CMD_WRITE 0x1
#define CMD_READ  0x2

/* ====================================================================== */
/* State                                                                   */
/* ====================================================================== */

static SOCKET     sock = INVALID_SOCKET;
static int        wsa_started = 0;
static char       host_name[128];
static int        host_port = 13740;

/* Port FDh setup state machine: a 3-byte sequence (10, lo, hi) registers
 * the DD address, then a 0-byte executes. */
enum { ST_IDLE = 0, ST_WANT_LO, ST_WANT_HI };
static int      setup_state = ST_IDLE;
static uint16_t dd_addr = 0;

/* Receive buffer for readline()-style framing. */
static char     rx_buf[512];
static size_t   rx_len = 0;

/* ====================================================================== */
/* CRC16 / IBM 3740 (poly 0x1021, init 0xFFFF, no refin/refout, xorout 0)  */
/* ====================================================================== */
static uint16_t crc16(const uint8_t *data, size_t len) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        c ^= ((uint16_t)data[i]) << 8;
        for (int b = 0; b < 8; b++) {
            c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
        }
    }
    return c;
}

/* ====================================================================== */
/* Base64                                                                  */
/* ====================================================================== */
static const char B64E[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_encode(const uint8_t *in, size_t in_len, char *out) {
    size_t o = 0;
    for (size_t i = 0; i < in_len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        int have = (in_len - i >= 3) ? 3 : (int)(in_len - i);
        if (have >= 2) v |= (uint32_t)in[i + 1] << 8;
        if (have >= 3) v |= (uint32_t)in[i + 2];
        out[o++] = B64E[(v >> 18) & 63];
        out[o++] = B64E[(v >> 12) & 63];
        out[o++] = have >= 2 ? B64E[(v >> 6) & 63] : '=';
        out[o++] = have >= 3 ? B64E[v & 63]        : '=';
    }
    out[o] = 0;
    return o;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Returns decoded length, or -1 on error. */
static int b64_decode(const char *in, size_t in_len, uint8_t *out) {
    size_t o = 0;
    int chunk[4];
    int n = 0;
    for (size_t i = 0; i < in_len; i++) {
        char c = in[i];
        if (c == '=' || c == 0) break;
        int v = b64_val(c);
        if (v < 0) {
            /* ignore stray CR/LF/spaces */
            if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
            return -1;
        }
        chunk[n++] = v;
        if (n == 4) {
            out[o++] = (uint8_t)((chunk[0] << 2) | (chunk[1] >> 4));
            out[o++] = (uint8_t)((chunk[1] << 4) | (chunk[2] >> 2));
            out[o++] = (uint8_t)((chunk[2] << 6) | chunk[3]);
            n = 0;
        }
    }
    if (n >= 2) out[o++] = (uint8_t)((chunk[0] << 2) | (chunk[1] >> 4));
    if (n >= 3) out[o++] = (uint8_t)((chunk[1] << 4) | (chunk[2] >> 2));
    return (int)o;
}

/* ====================================================================== */
/* Socket helpers                                                          */
/* ====================================================================== */

static void sock_close(void) {
    if (sock != INVALID_SOCKET) {
        closesocket(sock);
        sock = INVALID_SOCKET;
    }
    rx_len = 0;
}

/* Send all bytes, retrying on partial send. Returns 0 on success. */
static int sock_send_all(const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t remaining = len;
    while (remaining > 0) {
        int n = send(sock, p, (int)remaining, 0);
        if (n <= 0) return -1;
        p += n;
        remaining -= (size_t)n;
    }
    return 0;
}

/* Read one line (up to and including '\n'); strip trailing '\n' and '\r'.
 * Returns line length on success, -1 on error/timeout/disconnect. */
static int sock_read_line(char *out, size_t maxlen) {
    size_t olen = 0;
    for (;;) {
        /* scan existing buffer for newline */
        for (size_t i = 0; i < rx_len; i++) {
            if (rx_buf[i] == '\n') {
                size_t line_len = i;
                if (line_len > 0 && rx_buf[line_len - 1] == '\r') line_len--;
                if (line_len > maxlen - 1) line_len = maxlen - 1;
                memcpy(out, rx_buf, line_len);
                out[line_len] = 0;
                /* shift remainder down */
                memmove(rx_buf, rx_buf + i + 1, rx_len - (i + 1));
                rx_len -= (i + 1);
                return (int)line_len;
            }
        }
        /* Not yet; read more. */
        if (rx_len >= sizeof rx_buf) return -1;   /* line too long */
        int n = recv(sock, rx_buf + rx_len, (int)(sizeof rx_buf - rx_len), 0);
        if (n <= 0) return -1;
        rx_len += (size_t)n;
        (void)olen;
    }
}

/* ====================================================================== */
/* Connection                                                              */
/* ====================================================================== */

static int do_connect(void) {
    sock_close();

    sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) return -1;

    /* 5-second recv timeout so a dead server doesn't freeze the emulator */
    DWORD tmo = 5000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof tmo);
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tmo, sizeof tmo);

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port   = htons((unsigned short)host_port);

    struct addrinfo hints = {0};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *ai = NULL;
    char portstr[16];
    snprintf(portstr, sizeof portstr, "%d", host_port);
    if (getaddrinfo(host_name, portstr, &hints, &ai) != 0 || ai == NULL) {
        sock_close();
        return -1;
    }
    int rc = connect(sock, ai->ai_addr, (int)ai->ai_addrlen);
    freeaddrinfo(ai);
    if (rc != 0) { sock_close(); return -1; }

    /* Disable Nagle for lower per-frame latency */
    BOOL nodelay = TRUE;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);

    /* Handshake: send ^\n, expect ^\n back */
    char init[2] = { FRAME_INIT, FRAME_END };
    if (sock_send_all(init, 2) != 0) { sock_close(); return -1; }

    char line[64];
    int n = sock_read_line(line, sizeof line);
    if (n < 1 || line[0] != FRAME_INIT) { sock_close(); return -1; }

    return 0;
}

static int ensure_connected(void) {
    if (sock != INVALID_SOCKET) return 0;
    return do_connect();
}

/* ====================================================================== */
/* Execute a registered DD: wrap it as a frame, send, decode response.     */
/* Writes DDRES and (for READ) the sector bytes back to emulated RAM.      */
/* ====================================================================== */
static void execute_dd(void) {
#ifdef FIF_LOCAL
    /* FIF=local: serve the DD in-process; never touch the socket. */
    if (local_dd(dd_addr)) return;
#endif
    if (ensure_connected() != 0) {
        mem_write((uint16_t)(dd_addr + DD_RES), FIF_NOT_READY);
        return;
    }

    uint8_t dd[DD_LEN];
    for (int i = 0; i < DD_LEN; i++) dd[i] = mem_read((uint16_t)(dd_addr + i));

    uint8_t cmd = (uint8_t)(dd[DD_CMD] >> 4);
    uint8_t unit = (uint8_t)(dd[DD_CMD] & 0x0F);
    uint16_t dma = (uint16_t)(dd[DD_DMAL] | ((uint16_t)dd[DD_DMAH] << 8));

    if (TRACE_ON()) {
        const char *cmdname = (cmd == CMD_READ) ? "READ" :
                              (cmd == CMD_WRITE) ? "WRITE" : "?";
        trace_printf("FIF> %s unit=%u track=%u sector=%u dma=%04X",
                     cmdname, unit, dd[DD_LTRK], dd[DD_SEC], dma);
    }

    /* Build payload: 7 DD bytes, plus 128 data bytes for WRITE */
    uint8_t payload[DD_LEN + FIF_SECTOR_SIZE + 2];
    size_t plen = DD_LEN;
    memcpy(payload, dd, DD_LEN);
    if (cmd == CMD_WRITE) {
        for (int i = 0; i < FIF_SECTOR_SIZE; i++) payload[DD_LEN + i] = mem_read((uint16_t)(dma + i));
        plen += FIF_SECTOR_SIZE;
    }

    /* Append CRC16 big-endian to the payload */
    uint16_t c = crc16(payload, plen);
    payload[plen++] = (uint8_t)(c >> 8);
    payload[plen++] = (uint8_t)c;

    /* Base64-encode and send framed */
    char out[1 + 256 + 2];
    out[0] = FRAME_CMD;
    size_t enc_len = b64_encode(payload, plen, out + 1);
    out[1 + enc_len]     = FRAME_END;
    size_t total = 1 + enc_len + 1;

    if (sock_send_all(out, total) != 0) {
        sock_close();
        mem_write((uint16_t)(dd_addr + DD_RES), FIF_NOT_READY);
        trace_printf("FIF< DISCONNECT (send failed)");
        return;
    }

    /* Read response line */
    char line[512];
    int n = sock_read_line(line, sizeof line);
    if (n < 1) {
        sock_close();
        mem_write((uint16_t)(dd_addr + DD_RES), FIF_NOT_READY);
        trace_printf("FIF< DISCONNECT (recv failed/timeout)");
        return;
    }

    char type = line[0];

    if (type == FRAME_CMD) {
        /* OK. Payload is empty for WRITE, 128 bytes + CRC for READ. */
        if (n == 1) {
            mem_write((uint16_t)(dd_addr + DD_RES), FIF_OK);
            trace_printf("FIF< OK");
            return;
        }
        uint8_t dec[256];
        int dlen = b64_decode(line + 1, (size_t)(n - 1), dec);
        if (dlen < 2) {
            mem_write((uint16_t)(dd_addr + DD_RES), FIF_NOT_READY);
            trace_printf("FIF< BAD (b64 decode failed)");
            return;
        }
        /* CRC check: CRC over full dec buffer (including trailing CRC) must be 0. */
        if (crc16(dec, (size_t)dlen) != 0) {
            mem_write((uint16_t)(dd_addr + DD_RES), FIF_NOT_READY);
            trace_printf("FIF< BAD (CRC mismatch)");
            return;
        }
        int data_len = dlen - 2;   /* strip trailing CRC */
        if (cmd == CMD_READ && data_len == FIF_SECTOR_SIZE) {
            for (int i = 0; i < FIF_SECTOR_SIZE; i++) {
                mem_write((uint16_t)(dma + i), dec[i]);
            }
        }
        mem_write((uint16_t)(dd_addr + DD_RES), FIF_OK);
        trace_printf("FIF< OK (%d data bytes)", data_len);
    } else if (type == FRAME_ERR) {
        /* Error frame: byte after '#' is the result code. */
        uint8_t r = (n >= 2) ? (uint8_t)line[1] : FIF_NOT_READY;
        mem_write((uint16_t)(dd_addr + DD_RES), r);
        trace_printf("FIF< ERR %02X", r);
    } else if (type == FRAME_IGN) {
        mem_write((uint16_t)(dd_addr + DD_RES), FIF_IGNORED);
        trace_printf("FIF< IGNORED");
    } else {
        /* FRAME_BAD or unexpected — treat as not-ready */
        mem_write((uint16_t)(dd_addr + DD_RES), FIF_NOT_READY);
        trace_printf("FIF< BAD frame type=0x%02X", (unsigned)type);
    }
}

/* ====================================================================== */
/* Public API                                                              */
/* ====================================================================== */

int fif_init(const char *host, int port) {
    if (!wsa_started) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            fprintf(stderr, "fif_init: WSAStartup failed\n");
            return 1;
        }
        wsa_started = 1;
        atexit(fif_shutdown);
    }
    strncpy(host_name, host, sizeof host_name - 1);
    host_name[sizeof host_name - 1] = 0;
    host_port = port;

    /* Best-effort initial connect; ok if it fails, we retry lazily. */
    if (do_connect() != 0) {
        fprintf(stderr, "fif: cannot reach fdcServer at %s:%d (will retry on first disk access)\n",
                host, port);
        return 2;
    }
    return 0;
}

void fif_shutdown(void) {
    sock_close();
    if (wsa_started) {
        WSACleanup();
        wsa_started = 0;
    }
}

void fif_port_out(uint8_t value) {
    switch (setup_state) {
    case ST_IDLE:
        if (value == 0x10) setup_state = ST_WANT_LO;
        else if (value == 0x00) execute_dd();
        /* any other value: ignore (matches FIF behavior for unrecognized setup) */
        break;
    case ST_WANT_LO:
        dd_addr = (uint16_t)((dd_addr & 0xFF00) | value);
        setup_state = ST_WANT_HI;
        break;
    case ST_WANT_HI:
        dd_addr = (uint16_t)((dd_addr & 0x00FF) | ((uint16_t)value << 8));
        setup_state = ST_IDLE;
        break;
    }
}

uint8_t fif_port_in(void) {
    /* The BIOS doesn't read port FDh in normal operation; return idle 0xFF. */
    return 0xFF;
}
