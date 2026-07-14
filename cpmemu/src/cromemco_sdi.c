#include "cromemco_sdi.h"
#include "s100.h"
#include "trace.h"
#include "config.h"
#include "memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

/* ----------------------------------------------------- display wire protocol */

/* Little-endian framed messages, card -> display. Every message is a
 * 4-byte header (magic 'S', command, u16 payload length) followed by
 * that many payload bytes. S2 sends only the small control messages;
 * PALETTE + FRAME (the pixels) arrive with S3. STATUS is NOT a wire
 * message - the card owns scan timing locally (port 82h IN), so the
 * display never needs to reply. */
#define SDI_WIRE_MAGIC   'S'
#define SDI_MSG_RESET    0x01   /* len 0  - power-on / mode reset          */
#define SDI_MSG_MODE     0x02   /* len 2  - [ctrl(82h), ctrl2(83h)]        */
#define SDI_MSG_PALETTE  0x03   /* len 48 - 16 x [r,g,b] nybbles (S3)      */
#define SDI_MSG_FRAME    0x04   /* len 2+n- [u16 offset][n page-0 bytes]   */
#define SDI_MSG_FRAME1   0x05   /* len 2+n- [u16 offset][n page-1 bytes]   */

/* Port 83h (ctrl2) Two-Port / windowing bits. */
#define CTRL2_TP(c)  ((c) & 0x01)   /* Two-Port capture on */
#define CTRL2_PI(c)  ((c) & 0x02)   /* write-page select (0/1) */
#define CTRL2_IN(c)  ((c) & 0x04)   /* page windowing (composite) */

#pragma pack(push, 1)
typedef struct {
    uint8_t  magic;             /* 'S' */
    uint8_t  cmd;
    uint16_t len;               /* payload length, little-endian */
} sdi_hdr_t;
#pragma pack(pop)

/* ----------------------------------------------------------------- state */

typedef struct {
    /* Control register (port 82h OUT). Raw byte + decoded bits. */
    uint8_t  ctrl;              /* E S D R C F B A */
    /* Secondary control (port 83h OUT). */
    uint8_t  ctrl2;             /* .. .. .. .. AF IN PI TP */

    /* 16-entry Colour Map RAM. Each slot = three 4-bit intensities.
     * Loaded by the 80h/81h two-write sequence. */
    uint8_t  cmap_r[16];
    uint8_t  cmap_g[16];
    uint8_t  cmap_b[16];
    /* 80h/81h FIFO: the 80h write latches slot+red and arms the
     * pair; the 81h write commits blue+green into that slot. */
    uint8_t  pend_slot;
    uint8_t  pend_r;
    int      pend_armed;

    /* Display target (NULL host = no external display wanted). */
    char    *host;
    uint16_t port_tcp;

    /* TCP link to the external sdi-display process. */
    SOCKET   sock;
    int      connected;
    int      warned_unreach;    /* warn once per disconnection */
    DWORD    last_reconnect_ms;
    /* Control-register mirror last pushed to the display; a mismatch
     * with ctrl/ctrl2 means a MODE message is due. */
    int      mode_dirty;
    int      palette_dirty;     /* Colour Map changed since last push */
    DWORD    last_frame_ms;     /* throttle dirty-region flushes */
    DWORD    last_full_ms;      /* periodic full-resync safety net */

    /* Dirty-region tracking (S4). One flag per 256-byte page of the
     * 48K window; a CPU write to the watched range sets the page's
     * flag and the next flush streams only the dirty runs. any_dirty
     * is a cheap "anything pending?" gate. */
    uint8_t  dirty_page[0xC000 / 256];   /* 192 pages */
    int      any_dirty;

    /* Scratch for reading a span out of main memory before sending
     * (via mem_read, so bank mapping is honoured). */
    uint8_t  fb[0xC000];

    /* The two 48KTP video pages (page 0 = bank 5, page 1 = bank 6). Also
     * used by window mode. Owned by the card, so the video buffer lives
     * outside main memory - the low 16K stays the CPU's, matching the
     * real 48KTP (manual 2.9). n_boards (0/1/2) = how many exist; 0 = the
     * SDI scans main memory instead (pre-48KTP behaviour). */
    uint8_t  page[2][0xC000];
    int      n_boards;          /* SDI_48KTP: 0, 1, or 2 */
    int      last_disp_page;    /* 48KTP: PI page last streamed (-1 = none) */
    DWORD    last_win_ms;       /* window-mode both-pages push cadence */

    /* Wall-clock reference for the scan-timing status bits. */
    LARGE_INTEGER qpc_freq;
    LARGE_INTEGER qpc_start;
} sdi_t;

static sdi_t sdi;

/* Control-bit accessors (port 82h). */
#define CTRL_E(c)  (((c) & 0x80) != 0)   /* DMA / display enable */
#define CTRL_S(c)  (((c) & 0x40) != 0)   /* 0 = 12K, 1 = 48K     */
#define CTRL_F(c)  (((c) & 0x04) != 0)   /* 0 = nybble, 1 = bit  */

/* ---------------------------------------------------- scan-timing status */

/* NTSC-ish timing. Field rate 59.94 Hz, line rate 15.734 kHz. Driven
 * from QueryPerformanceCounter (not cpu.cycles) so a zero-cost `IN 82h`
 * poll loop still advances through the real vertical/horizontal phases
 * — see SDI_CARD.md sections 5 and 11. */
#define SDI_FIELD_HZ   59.94
#define SDI_LINE_HZ    15734.0
#define SDI_VG_DUTY    0.926     /* visible vertical fraction of a field */
#define SDI_HG_DUTY    0.81      /* visible horizontal fraction of a line */
#define SDI_VS_PULSE_S 0.0003    /* VS high window at start of vblank */

/* Status bit positions on port 82h IN. */
#define SDI_ST_VG   0x01
#define SDI_ST_VS   0x02
#define SDI_ST_HG   0x04
#define SDI_ST_ODD  0x08

static double sdi_elapsed_s(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (sdi.qpc_freq.QuadPart == 0) return 0.0;
    return (double)(now.QuadPart - sdi.qpc_start.QuadPart) /
           (double)sdi.qpc_freq.QuadPart;
}

static uint8_t sdi_status(void) {
    double t = sdi_elapsed_s();
    const double field_s = 1.0 / SDI_FIELD_HZ;
    const double line_s  = 1.0 / SDI_LINE_HZ;

    double fphase = fmod(t, field_s);
    double lphase = fmod(t, line_s);
    double vg_end = SDI_VG_DUTY * field_s;

    uint8_t st = 0;
    if (fphase < vg_end)                         st |= SDI_ST_VG;
    if (fphase >= vg_end &&
        fphase < vg_end + SDI_VS_PULSE_S)        st |= SDI_ST_VS;
    if (lphase < SDI_HG_DUTY * line_s)           st |= SDI_ST_HG;
    if (((uint64_t)(t / field_s)) & 1ull)        st |= SDI_ST_ODD;
    return st;   /* upper four bits "FUTURE USE" = 0 */
}

/* --------------------------------------------------------------- port I/O */

static uint8_t sdi_port_in(uint8_t port) {
    if (port == 0x82) return sdi_status();
    /* 80h/81h/83h have no documented read-side; the bus pull-up
     * would show 0xFF on a real card. */
    return 0xFF;
}

static void sdi_port_out(uint8_t port, uint8_t val) {
    switch (port) {
    case 0x80:
        /* RRRR CCCC — red intensity + target slot code. Arms the pair. */
        sdi.pend_slot  = val & 0x0F;
        sdi.pend_r     = (uint8_t)((val >> 4) & 0x0F);
        sdi.pend_armed = 1;
        break;
    case 0x81:
        /* BBBB GGGG — commit blue + green into the armed slot. The card
         * pairs writes by order, not by re-reading the slot code, so an
         * unpaired 81h is dropped. */
        if (sdi.pend_armed) {
            uint8_t s = sdi.pend_slot;
            sdi.cmap_r[s] = sdi.pend_r;
            sdi.cmap_g[s] = (uint8_t)(val & 0x0F);
            sdi.cmap_b[s] = (uint8_t)((val >> 4) & 0x0F);
            sdi.pend_armed = 0;
            sdi.palette_dirty = 1;
            trace_printf("SDI: cmap[%X] = R%X G%X B%X",
                         s, sdi.cmap_r[s], sdi.cmap_g[s], sdi.cmap_b[s]);
        }
        break;
    case 0x82:
        if (val != sdi.ctrl) {
            trace_printf("SDI: OUT 82h=%02X (E=%d S=%d F=%d)",
                         val, CTRL_E(val), CTRL_S(val), CTRL_F(val));
            sdi.ctrl = val;
            sdi.mode_dirty = 1;
        }
        break;
    case 0x83:
        if (val != sdi.ctrl2) {
            trace_printf("SDI: OUT 83h=%02X", val);
            sdi.ctrl2 = val;
            sdi.mode_dirty = 1;
        }
        break;
    case 0x40:
        /* 48KTP bank select (one-hot). 0x20 = bank 5 -> page 0,
         * 0x40 = bank 6 -> page 1, anything else (bank 0) -> main memory.
         * Selecting an absent board also falls back to main memory. The
         * memory core routes 0x4000-0xFFFF to g_48ktp_page while a page
         * is banked in; the low 16K stays main memory. */
        {
            int page = (val == 0x20) ? 0 : (val == 0x40) ? 1 : -1;
            g_48ktp_page = (page >= 0 && page < sdi.n_boards)
                         ? sdi.page[page] : NULL;
            trace_printf("SDI: OUT 40h=%02X -> 48KTP page %d", val, page);
        }
        break;
    default:
        break;
    }
}

/* --------------------------------------------------------------- network */

/* Mirrors the DAZZLER card's non-blocking TCP client: the CPU thread is
 * never blocked on the display. connect() is issued non-blocking and
 * finished on a later tick; sends drop rather than stall. */

static void close_socket(void) {
    if (sdi.sock != INVALID_SOCKET) {
        closesocket(sdi.sock);
        sdi.sock = INVALID_SOCKET;
    }
    sdi.connected = 0;
}

static void warn_unreach(void) {
    if (!sdi.warned_unreach) {
        fprintf(stderr, "sdi: cannot reach display at %s:%d (will retry)\n",
                sdi.host, sdi.port_tcp);
        sdi.warned_unreach = 1;
    }
}

static void start_connect(void) {
    if (!sdi.host) return;

    static int wsa_inited = 0;
    if (!wsa_inited) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            fprintf(stderr, "sdi: WSAStartup failed\n");
            return;
        }
        wsa_inited = 1;
    }

    sdi.sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sdi.sock == INVALID_SOCKET) return;

    u_long nb = 1;
    ioctlsocket(sdi.sock, FIONBIO, &nb);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(sdi.port_tcp);
    if (inet_pton(AF_INET, sdi.host, &addr.sin_addr) != 1) {
        if (!sdi.warned_unreach) {
            fprintf(stderr, "sdi: invalid host '%s' (use dotted-quad IPv4)\n",
                    sdi.host);
            sdi.warned_unreach = 1;
        }
        close_socket();
        return;
    }

    int rc = connect(sdi.sock, (struct sockaddr *)&addr, sizeof addr);
    if (rc == 0) {
        sdi.connected = 1;
        sdi.warned_unreach = 0;
        trace_printf("SDI: connected to %s:%d (sync)", sdi.host, sdi.port_tcp);
        return;
    }
    int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) {
        trace_printf("SDI: connect pending to %s:%d", sdi.host, sdi.port_tcp);
        return;
    }
    warn_unreach();
    close_socket();
}

static void poll_connect(void) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(sdi.sock, &wr);
    FD_SET(sdi.sock, &ex);
    struct timeval tv = {0, 0};
    int n = select(0, NULL, &wr, &ex, &tv);
    if (n <= 0) return;

    if (FD_ISSET(sdi.sock, &ex)) {
        warn_unreach();
        close_socket();
        return;
    }
    if (FD_ISSET(sdi.sock, &wr)) {
        int sockerr = 0;
        int len = (int)sizeof sockerr;
        if (getsockopt(sdi.sock, SOL_SOCKET, SO_ERROR,
                       (char *)&sockerr, &len) == 0 && sockerr == 0) {
            sdi.connected = 1;
            sdi.warned_unreach = 0;
            trace_printf("SDI: connected to %s:%d", sdi.host, sdi.port_tcp);
            return;
        }
        warn_unreach();
        close_socket();
    }
}

/* Ride out send backpressure. When the display stops reading - most
 * commonly because it's inside a Windows modal move/resize loop - its
 * receive buffer fills, TCP flow-control stalls our sends, and send()
 * returns WSAEWOULDBLOCK. Rather than dropping the link mid-frame (which
 * desyncs the multi-message frame stream and makes the display exit),
 * wait for it to drain and resume the SAME byte position. The wait ends
 * the instant the display resumes reading (e.g. the resize finishes). A
 * genuinely dead display resets the connection, which surfaces as a
 * send() error (not WOULDBLOCK), so this only ever waits on a live-but-
 * stalled peer; the timeout is a backstop for a wedged one. Returns 1 if
 * writable, 0 on timeout, -1 on socket error. */
#define SDI_SEND_STALL_MS 15000
static int wait_writable(SOCKET s) {
    fd_set wr, ex;
    FD_ZERO(&wr); FD_ZERO(&ex);
    FD_SET(s, &wr); FD_SET(s, &ex);
    struct timeval tv = { SDI_SEND_STALL_MS / 1000,
                          (SDI_SEND_STALL_MS % 1000) * 1000 };
    int n = select(0, NULL, &wr, &ex, &tv);
    if (n <= 0) return n;                 /* 0 = timeout, <0 = error */
    if (FD_ISSET(s, &ex)) return -1;
    return FD_ISSET(s, &wr) ? 1 : 0;
}

/* Send one framed message. Returns 0 on success, non-zero if the
 * connection should be dropped (hard error, or a stall that outlasts the
 * timeout). WOULDBLOCK waits for the display to catch up rather than
 * dropping - see wait_writable. */
static int sdi_send_msg(uint8_t cmd, const void *payload, uint16_t len) {
    uint8_t buf[4 + 256];
    if (len > sizeof buf - 4) return -1;    /* control msgs are tiny */
    sdi_hdr_t h = { SDI_WIRE_MAGIC, cmd, len };
    memcpy(buf, &h, 4);
    if (len && payload) memcpy(buf + 4, payload, len);

    int total = 4 + len, off = 0;
    while (off < total) {
        int rc = send(sdi.sock, (const char *)buf + off, total - off, 0);
        if (rc == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) {
                if (wait_writable(sdi.sock) <= 0) {
                    trace_printf("SDI: send stalled, dropping display");
                    return -1;
                }
                continue;               /* resume the same position */
            }
            trace_printf("SDI: send failed err=%d, dropping display", err);
            return -1;
        }
        off += rc;
    }
    return 0;
}

/* Push a MODE message reflecting the current control registers. */
static int sdi_send_mode(void) {
    uint8_t p[2] = { sdi.ctrl, sdi.ctrl2 };
    return sdi_send_msg(SDI_MSG_MODE, p, 2);
}

/* Push the 16-slot Colour Map as 48 bytes (r,g,b nybbles per slot). */
static int sdi_send_palette(void) {
    uint8_t p[48];
    for (int i = 0; i < 16; i++) {
        p[i * 3 + 0] = sdi.cmap_r[i];
        p[i * 3 + 1] = sdi.cmap_g[i];
        p[i * 3 + 2] = sdi.cmap_b[i];
    }
    return sdi_send_msg(SDI_MSG_PALETTE, p, 48);
}

/* Send an entire buffer, looping over partial writes. On WOULDBLOCK we
 * wait for the display to drain and resume the same position (see
 * wait_writable) - a frame spans several messages, so dropping mid-stream
 * would desync it and close the display; a modal resize must not do that.
 * Only a real socket error or a stall past the timeout drops the link. */
static int send_all(const uint8_t *buf, int len) {
    int off = 0;
    while (off < len) {
        int rc = send(sdi.sock, (const char *)buf + off, len - off, 0);
        if (rc == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) {
                if (wait_writable(sdi.sock) <= 0) return -1;
                continue;
            }
            return -1;
        }
        off += rc;
    }
    return 0;
}

/* Dirty-region frame streaming (S4). The card watches the 48K window
 * for CPU writes; a static screen sends nothing after the first frame,
 * a changing one sends only the pages that moved. Reads spans via
 * mem_read so bank mapping is honoured. Only 48K nybble mode streams;
 * 12K + bit-mapped modes render in S5.
 *
 * A periodic full resync (SDI_FULL_MS) backstops the fact that the
 * mem-write watcher only fires on the non-banked write path - under
 * Cromemco banking the flags would never set, so we refresh the whole
 * buffer every couple of seconds regardless. */
#define SDI_FRAME_CHUNK 8192
#define SDI_FRAME_MS      33    /* min gap between dirty flushes (~30 Hz) */
#define SDI_FULL_MS     2000    /* full-buffer resync interval */
#define SDI_WINDOW_MS    100    /* window-mode both-pages push (~10 Hz) */
#define SDI_PAGE         256
#define SDI_NPAGES       (0xC000 / SDI_PAGE)   /* 192 */

/* Stream pages [page0, page0+npages) as FRAME messages (<= 8K each). */
static int sdi_send_span(int page0, int npages) {
    int start = page0 * SDI_PAGE;
    int total = npages * SDI_PAGE;
    for (int i = 0; i < total; i++)
        sdi.fb[start + i] = mem_read((uint16_t)(0x4000 + start + i));

    for (int o = 0; o < total; o += SDI_FRAME_CHUNK) {
        int n = total - o;
        if (n > SDI_FRAME_CHUNK) n = SDI_FRAME_CHUNK;
        int off = start + o;
        sdi_hdr_t h = { SDI_WIRE_MAGIC, SDI_MSG_FRAME, (uint16_t)(2 + n) };
        uint8_t ob[2] = { (uint8_t)(off & 0xFF), (uint8_t)((off >> 8) & 0xFF) };
        if (send_all((const uint8_t *)&h, 4) != 0 ||
            send_all(ob, 2) != 0 ||
            send_all(sdi.fb + off, n) != 0)
            return -1;
    }
    return 0;
}

/* Flush every dirty page, coalescing contiguous runs into one span. */
static int sdi_flush_dirty(void) {
    int p = 0;
    while (p < SDI_NPAGES) {
        if (!sdi.dirty_page[p]) { p++; continue; }
        int start = p;
        while (p < SDI_NPAGES && sdi.dirty_page[p]) { sdi.dirty_page[p] = 0; p++; }
        if (sdi_send_span(start, p - start) != 0) return -1;
    }
    sdi.any_dirty = 0;
    return 0;
}

static void sdi_mark_all_dirty(void) {
    memset(sdi.dirty_page, 1, sizeof sdi.dirty_page);
    sdi.any_dirty = 1;
}

/* Stream one card-owned page buffer (sdi.page[src], 48K) as `msg`
 * frames. Used for 48KTP display (the PI page sent as FRAME so the
 * display decodes it as the single page) and for window mode (page 0 as
 * FRAME, page 1 as FRAME1). Card-owned pages aren't dirty-tracked per
 * region, so each is pushed whole. */
static int sdi_send_page(int src, uint8_t msg) {
    const int size = 0xC000;
    const uint8_t *buf = sdi.page[src ? 1 : 0];
    for (int off = 0; off < size; off += SDI_FRAME_CHUNK) {
        int n = size - off;
        if (n > SDI_FRAME_CHUNK) n = SDI_FRAME_CHUNK;
        sdi_hdr_t h = { SDI_WIRE_MAGIC, msg, (uint16_t)(2 + n) };
        uint8_t ob[2] = { (uint8_t)(off & 0xFF), (uint8_t)((off >> 8) & 0xFF) };
        if (send_all((const uint8_t *)&h, 4) != 0 ||
            send_all(ob, 2) != 0 ||
            send_all(buf + off, n) != 0)
            return -1;
    }
    return 0;
}

/* window mode: page 0 -> FRAME, page 1 -> FRAME1. */
static int sdi_send_win_page(int page) {
    return sdi_send_page(page ? 1 : 0, page ? SDI_MSG_FRAME1 : SDI_MSG_FRAME);
}

/* Memory-write watcher: a CPU write anywhere in the 48K window marks
 * its 256-byte page dirty (normal streaming) and, when Two-Port capture
 * is on, is copied into the selected window page. Cheap - out of the
 * CPU write path's way. */
static void sdi_mem_write(uint16_t addr, uint8_t val) {
    int off = addr - 0x4000;            /* addr in [0x4000,0xFFFF] */
    /* With a 48KTP, the pages are real dual-port RAM filled by direct
     * banked writes (via the memory hook) - this callback only fires for
     * un-banked main-memory writes, which must NOT be snooped into vram.
     * TP capture is the pre-48KTP emulation of double-buffering. */
    if (sdi.n_boards == 0 && CTRL2_TP(sdi.ctrl2)) {
        int pg = CTRL2_PI(sdi.ctrl2) ? 1 : 0;
        sdi.page[pg][off] = val;
    }
    int page = off >> 8;
    if (page >= 0 && page < SDI_NPAGES) {
        sdi.dirty_page[page] = 1;
        sdi.any_dirty = 1;
    }
}

/* --------------------------------------------------------- card callbacks */

static void sdi_tick(void) {
    if (!sdi.host) return;   /* no display configured */

    DWORD now = GetTickCount();

    if (!sdi.connected) {
        if (sdi.sock != INVALID_SOCKET) {
            poll_connect();
        }
        if (sdi.sock == INVALID_SOCKET &&
            now - sdi.last_reconnect_ms >= 1000) {
            sdi.last_reconnect_ms = now;
            start_connect();
        }
        if (sdi.connected) {
            /* Fresh link: resync the display from scratch - control
             * state, palette, then force an immediate full frame. */
            if (sdi_send_msg(SDI_MSG_RESET, NULL, 0) != 0 ||
                sdi_send_mode() != 0 ||
                sdi_send_palette() != 0) {
                close_socket();
                return;
            }
            sdi.mode_dirty = 0;
            sdi.palette_dirty = 0;
            sdi_mark_all_dirty();      /* first flush sends the whole buffer */
            g_48ktp_dirty = 1;         /* ... and the 48KTP display page too */
            sdi.last_disp_page = -1;
            sdi.last_frame_ms = 0;     /* ... on the next pass, immediately  */
            sdi.last_full_ms = now;
            fprintf(stderr, "sdi: display connected at %s:%d\n",
                    sdi.host, sdi.port_tcp);
        }
        return;
    }

    /* Connected: push control/palette changes as they happen, then
     * stream dirty regions while the display is enabled. */
    if (sdi.mode_dirty) {
        if (sdi_send_mode() != 0) { close_socket(); return; }
        sdi.mode_dirty = 0;
    }
    if (sdi.palette_dirty) {
        if (sdi_send_palette() != 0) { close_socket(); return; }
        sdi.palette_dirty = 0;
    }
    if (CTRL_E(sdi.ctrl)) {
        if (sdi.n_boards > 0 && CTRL2_TP(sdi.ctrl2)) {
            /* 48KTP scan: the SDI reads its dual-port video RAM over the
             * cable instead of DMAing main memory. This is selected by the
             * TP bit (port 83h D0) exactly as on real hardware - TP=0 means
             * DMA main memory (the else branch below), which is what a 12K
             * or any pre-48KTP program uses, so those still display even
             * with 48KTP boards fitted. The display page is the PI bit,
             * independent of whichever page the CPU has banked in for
             * writing (OUT 40h) - that separation is what lets a program
             * draw the back page while the front page is shown. A vram
             * write sets g_48ktp_dirty (the write bypasses the card's
             * region dirty-tracking); a PI page flip also forces a redraw. */
            int dpage = CTRL2_PI(sdi.ctrl2) ? 1 : 0;
            int flip  = (dpage != sdi.last_disp_page);
            if ((g_48ktp_dirty || flip) &&
                now - sdi.last_frame_ms >= SDI_FRAME_MS) {
                sdi.last_frame_ms  = now;
                sdi.last_disp_page = dpage;
                g_48ktp_dirty      = 0;
                if (CTRL2_IN(sdi.ctrl2)) {
                    /* Window mode: send both pages; the display composites
                     * them via page 0's control area. */
                    if (sdi_send_page(0, SDI_MSG_FRAME) != 0 ||
                        sdi_send_page(1, SDI_MSG_FRAME1) != 0) {
                        close_socket(); return;
                    }
                } else {
                    /* Single page: send the display (PI) page as FRAME so
                     * the display decodes it as its one visible page. */
                    if (sdi_send_page(dpage, SDI_MSG_FRAME) != 0) {
                        close_socket(); return;
                    }
                }
            }
        } else if (sdi.n_boards == 0 && CTRL2_IN(sdi.ctrl2)) {
            /* Window mode WITHOUT a 48KTP: the S8 emulation crutch - two
             * card-owned pages fed by TP-capture of main-memory writes,
             * composited via page 0's control area. With a 48KTP fitted the
             * TP=1 branch above handles windowing from real vram instead. */
            if (now - sdi.last_win_ms >= SDI_WINDOW_MS) {
                sdi.last_win_ms = now;
                if (sdi_send_win_page(0) != 0 || sdi_send_win_page(1) != 0) {
                    close_socket(); return;
                }
            }
        } else {
            /* The mem-write watcher only fires on the non-banked write
             * path, so under Cromemco banking it misses framebuffer
             * writes - back that up with a periodic full resync. With
             * banking off, dirty tracking is exact and a static screen
             * sends nothing. */
            if (g_cromemco_bank && now - sdi.last_full_ms >= SDI_FULL_MS) {
                sdi.last_full_ms = now;
                sdi_mark_all_dirty();
            }
            if (sdi.any_dirty && now - sdi.last_frame_ms >= SDI_FRAME_MS) {
                sdi.last_frame_ms = now;
                if (sdi_flush_dirty() != 0) { close_socket(); return; }
            }
        }
    }
}

static void sdi_reset(void) {
    /* Power-on: display off (E=0), palette cleared, no pending pair.
     * The TCP link stays up across a CPU reset; flag a mode resync so
     * the display learns the cleared control state on the next tick. */
    sdi.ctrl  = 0;
    sdi.ctrl2 = 0;
    sdi.pend_armed = 0;
    memset(sdi.cmap_r, 0, sizeof sdi.cmap_r);
    memset(sdi.cmap_g, 0, sizeof sdi.cmap_g);
    memset(sdi.cmap_b, 0, sizeof sdi.cmap_b);
    sdi.mode_dirty = 1;
    /* RESET returns the bank select to bank 0 (main memory). (mmu_reset
     * also does this when banking is installed; do it here too for the
     * 48KTP-only CP/M 2.2 case where no MMU/bank card is present.) */
    if (sdi.n_boards > 0) g_48ktp_page = NULL;
    sdi.last_disp_page = -1;
}

static void sdi_shutdown(void) {
    close_socket();
}

/* One-line MON> CARDS status. */
static const char *sdi_status_line(void) {
    static char buf[128];
    uint8_t c = sdi.ctrl;
    /* Show the 48KTP board count and whether the SDI is currently scanning
     * it (TP=1) vs DMAing main memory (TP=0), so the state is visible at a
     * glance - the bare "port 40" is too subtle. */
    char tp[28];
    if (sdi.n_boards > 0)
        snprintf(tp, sizeof tp, "  48KTP:%d(%s)", sdi.n_boards,
                 CTRL2_TP(sdi.ctrl2) ? "scanning" : "idle");
    else
        tp[0] = 0;
    snprintf(buf, sizeof buf,
             "82h=%02X (%s, %s, %s)  83h=%02X%s  display: %s",
             c,
             CTRL_E(c) ? "on" : "off",
             CTRL_S(c) ? "48K" : "12K",
             CTRL_F(c) ? "bit" : "nybble",
             sdi.ctrl2,
             tp,
             sdi.host ? sdi.host : "none");
    return buf;
}

/* Snapshot: control regs + the 16-slot palette, plus the two window
 * pages when they hold data (they're card-owned, not in the RAM
 * snapshot). The normal frame buffer lives in g_mem/g_banks and is
 * captured by ram.bin/mmu.bin; socket state is transient.
 *
 * v1: ctrl, ctrl2, palette.
 * v2: + u8 pages_present, and if set, page[0] then page[1] (0xC000 ea). */
#define SDI_SNAPSHOT_VERSION 2

static void sdi_serialize(FILE *f) {
    fputc(SDI_SNAPSHOT_VERSION & 0xFF, f);
    fputc((SDI_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(sdi.ctrl, f);
    fputc(sdi.ctrl2, f);
    fwrite(sdi.cmap_r, 1, 16, f);
    fwrite(sdi.cmap_g, 1, 16, f);
    fwrite(sdi.cmap_b, 1, 16, f);

    /* Only save the window pages if they've been used (window mode) -
     * an all-zero pair costs nothing but a flag byte. */
    int used = 0;
    for (int p = 0; p < 2 && !used; p++)
        for (int i = 0; i < 0xC000; i++)
            if (sdi.page[p][i]) { used = 1; break; }
    fputc(used ? 1 : 0, f);
    if (used) {
        fwrite(sdi.page[0], 1, 0xC000, f);
        fwrite(sdi.page[1], 1, 0xC000, f);
    }
}

static void sdi_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != 1 && version != SDI_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "sdi: snapshot version %d unsupported; state unchanged\n",
            version);
        return;
    }
    int c1 = fgetc(f), c2 = fgetc(f);
    if (c1 < 0 || c2 < 0) return;
    sdi.ctrl  = (uint8_t)c1;
    sdi.ctrl2 = (uint8_t)c2;
    if (fread(sdi.cmap_r, 1, 16, f) != 16) return;
    if (fread(sdi.cmap_g, 1, 16, f) != 16) return;
    if (fread(sdi.cmap_b, 1, 16, f) != 16) return;

    memset(sdi.page[0], 0, 0xC000);
    memset(sdi.page[1], 0, 0xC000);
    if (version >= 2) {
        int used = fgetc(f);
        if (used > 0) {
            if (fread(sdi.page[0], 1, 0xC000, f) != 0xC000) return;
            if (fread(sdi.page[1], 1, 0xC000, f) != 0xC000) return;
        }
    }
    sdi.pend_armed = 0;

    /* Push the restored state to the display on the next tick. */
    sdi.mode_dirty = 1;
    sdi.palette_dirty = 1;
    sdi_mark_all_dirty();
    g_48ktp_dirty = 1;
    sdi.last_disp_page = -1;
    sdi.last_frame_ms = 0;
    sdi.last_win_ms = 0;
}

static s100_card_t sdi_card = {
    .name        = "Cromemco SDI",
    .reset       = sdi_reset,
    .shutdown    = sdi_shutdown,
    .port_in     = sdi_port_in,
    .port_out    = sdi_port_out,
    .mem_write   = sdi_mem_write,
    .tick        = sdi_tick,
    .status      = sdi_status_line,
    .serialize   = sdi_serialize,
    .deserialize = sdi_deserialize,
};

/* ----------------------------------------------------------------- init */

void cromemco_sdi_card_init(const char *host, uint16_t port, int n_48ktp) {
    memset(&sdi, 0, sizeof sdi);
    sdi.sock = INVALID_SOCKET;
    sdi.last_disp_page = -1;
    QueryPerformanceFrequency(&sdi.qpc_freq);
    QueryPerformanceCounter(&sdi.qpc_start);

    if (host && host[0]) {
        size_t hl = strlen(host);
        sdi.host = (char *)malloc(hl + 1);
        if (sdi.host) memcpy(sdi.host, host, hl + 1);
        sdi.port_tcp = port ? port : 13752;
    }

    /* 48KTP dual-port video RAM. Its bank select is the one-hot OUT 40h,
     * the same port the CP/M-3 MMU and Cromemco banking use - so the
     * 48KTP only claims 40h when neither of those owns it (the CP/M 2.2 +
     * SDI case). Driving both from one profile is not supported yet. */
    sdi.n_boards = n_48ktp;
    if (sdi.n_boards > 0 &&
        (g_config.mmu_enabled || g_config.cromemco_bank_enabled)) {
        fprintf(stderr, "sdi: SDI_48KTP with MMU/CROMEMCO_BANK is not "
                        "supported yet - 48KTP disabled (both want port 40h)\n");
        sdi.n_boards = 0;
    }

    /* Watch the whole 48K DMA window (0x4000-0xFFFF) for CPU writes so
     * the tick can stream only the dirty regions (S4). When the 48KTP is
     * present, also claim OUT 40h for its bank select. */
    static const uint8_t ports_base[]  = { 0x80, 0x81, 0x82, 0x83 };
    static const uint8_t ports_48ktp[] = { 0x80, 0x81, 0x82, 0x83, 0x40 };
    if (sdi.n_boards > 0)
        s100_register(&sdi_card, ports_48ktp, (int)sizeof ports_48ktp,
                      0x4000, 0xC000);
    else
        s100_register(&sdi_card, ports_base, (int)sizeof ports_base,
                      0x4000, 0xC000);

    if (sdi.host)
        log_status("sdi: card registered, display target %s:%d, 48KTP=%d\n",
                   sdi.host, sdi.port_tcp, sdi.n_boards);
    else
        log_status("sdi: card registered, no display configured, 48KTP=%d\n",
                   sdi.n_boards);
    trace_printf("SDI: init host=%s port=%d 48ktp=%d",
                 sdi.host ? sdi.host : "(none)", (int)sdi.port_tcp,
                 sdi.n_boards);
}
