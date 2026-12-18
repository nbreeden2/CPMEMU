/* tty_posix.c - the console on Linux (LINUX_PORT.md section 6.2).
 * Same interface and behaviour as tty_win.c; see tty.h.
 *
 * Two environments, as on Windows:
 *   1. Interactive - stdin is a terminal. It goes into raw mode: no line
 *      editing, no echo, and no signal keys, so Ctrl-C (0x03), Ctrl-Z
 *      (0x1A), Ctrl-S/Ctrl-Q and Ctrl-\ (0x1C) all arrive as bytes.
 *   2. Subprocess - stdin is a pipe (cpmemutk, test harnesses). Bytes are
 *      read as they come.
 * Both are read the same way: poll() then read().
 *
 * Differences from the Windows console, smoothed over here:
 *   - Backspace: a Linux terminal sends 0x7F (DEL); the Windows console
 *     sends 0x08, which is what CP/M programs expect. Terminal input maps
 *     0x7F to 0x08. Piped input is passed through unchanged.
 *   - High bytes: Windows switches the console to code page 437, so CP/M's
 *     0x80-0xFF show as the IBM PC graphics. A Linux terminal is UTF-8, so
 *     when stdout is a terminal those bytes are sent as the UTF-8 of their
 *     CP437 glyph (decision D5). To a pipe or file they go out unchanged,
 *     so captures match Windows byte for byte.
 *   - Output keeps the terminal's newline processing (LF -> CR LF), as the
 *     Windows console does, so cpmemu's own messages don't staircase.
 */

#include "tty.h"
#include "plat.h"

#include <stdio.h>
#include <stdlib.h>
#include <poll.h>
#include <termios.h>

static struct termios saved_in;
static int    in_is_tty      = 0;
static int    out_is_tty     = 0;
static int    in_eof         = 0;
static int    initialized    = 0;
static volatile int stop_requested = 0;
static volatile int monitor_requested = 0;
static tty_idle_hook_t idle_hook = NULL;

static void (*tx_tap)(uint8_t) = NULL;
void tty_set_tx_tap(void (*cb)(uint8_t)) { tx_tap = cb; }

/* Ctrl-\ : the front-panel break key (drops to MON>), as on Windows. */
#define TTY_BREAK_KEY 0x1C

#define RX_BUFSZ 4096
static uint8_t rx_buf[RX_BUFSZ];
static int rx_head = 0, rx_tail = 0;

static int rx_empty(void)    { return rx_head == rx_tail; }
static int rx_free(void)     { return (rx_tail - rx_head - 1 + RX_BUFSZ) % RX_BUFSZ; }
static void rx_put(uint8_t b) {
    int next = (rx_head + 1) % RX_BUFSZ;
    if (next == rx_tail) return;
    rx_buf[rx_head] = b;
    rx_head = next;
}
static uint8_t rx_get(void) {
    uint8_t b = rx_buf[rx_tail];
    rx_tail = (rx_tail + 1) % RX_BUFSZ;
    return b;
}

/* Pull any available bytes from stdin into rx_buf. Non-blocking. Bytes
 * that don't fit stay in the terminal or pipe until the ring drains. */
static void pump_input_impl(void) {
    if (in_eof) return;
    while (rx_free() > 0) {
        struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
        if (poll(&p, 1, 0) <= 0 || !(p.revents & (POLLIN | POLLHUP))) return;
        uint8_t buf[64];
        size_t want = sizeof buf;
        if (want > (size_t)rx_free()) want = (size_t)rx_free();
        ssize_t got = read(STDIN_FILENO, buf, want);
        if (got == 0) { in_eof = 1; return; }          /* pipe closed */
        if (got < 0) return;
        for (ssize_t i = 0; i < got; i++) {
            uint8_t b = buf[i];
            if (b == TTY_BREAK_KEY) { monitor_requested = 1; continue; }
            if (in_is_tty && b == 0x7F) b = 0x08;
            rx_put(b);
        }
    }
}

void tty_shutdown(void) {
    if (!initialized) return;
    if (in_is_tty) tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved_in);
    initialized = 0;
}

int tty_init(void) {
    in_is_tty  = isatty(STDIN_FILENO);
    out_is_tty = isatty(STDOUT_FILENO);

    if (in_is_tty && tcgetattr(STDIN_FILENO, &saved_in) == 0) {
        struct termios t = saved_in;
        t.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP |
                                  INLCR | IGNCR | ICRNL | IXON | IXOFF);
        t.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
        t.c_cflag |= CS8;
        t.c_cc[VMIN]  = 0;
        t.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &t);
    } else {
        in_is_tty = 0;
    }

    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    atexit(tty_shutdown);
    initialized = 1;
    return 0;
}

/* Status polls with nothing queued look at stdin at most once a
 * millisecond, as on Windows (see tty_win.c), so CLOCK 0 speed matches. */
int tty_rx_ready(void) {
    static uint64_t next_ns;
    if (!initialized) return 0;
    if (!rx_empty()) return 1;
    uint64_t now = plat_mono_ns_();
    if (now < next_ns) return 0;
    next_ns = now + 1000000u;
    pump_input_impl();
    return !rx_empty();
}

uint8_t tty_rx(void) {
    while (rx_empty()) {
        if (stop_requested) return 0;
        pump_input_impl();
        if (rx_empty()) {
            if (idle_hook) idle_hook();
            Sleep(1);
        }
    }
    return rx_get();
}

void tty_request_stop(void) { stop_requested = 1; }
int  tty_stop_requested(void) { return stop_requested; }

int  tty_monitor_requested(void)    { return monitor_requested; }
void tty_clear_monitor_request(void) { monitor_requested = 0; }
void tty_request_monitor(void)      { monitor_requested = 1; }

void tty_pump_stdin(void) {
    if (!initialized) return;
    pump_input_impl();
}

void tty_set_idle_hook(tty_idle_hook_t hook) { idle_hook = hook; }

void tty_invoke_idle_hook(void) {
    if (idle_hook) idle_hook();
}

/* CP437 0x80-0xFF as Unicode code points. */
static const uint16_t cp437_hi[128] = {
    0x00C7,0x00FC,0x00E9,0x00E2,0x00E4,0x00E0,0x00E5,0x00E7,
    0x00EA,0x00EB,0x00E8,0x00EF,0x00EE,0x00EC,0x00C4,0x00C5,
    0x00C9,0x00E6,0x00C6,0x00F4,0x00F6,0x00F2,0x00FB,0x00F9,
    0x00FF,0x00D6,0x00DC,0x00A2,0x00A3,0x00A5,0x20A7,0x0192,
    0x00E1,0x00ED,0x00F3,0x00FA,0x00F1,0x00D1,0x00AA,0x00BA,
    0x00BF,0x2310,0x00AC,0x00BD,0x00BC,0x00A1,0x00AB,0x00BB,
    0x2591,0x2592,0x2593,0x2502,0x2524,0x2561,0x2562,0x2556,
    0x2555,0x2563,0x2551,0x2557,0x255D,0x255C,0x255B,0x2510,
    0x2514,0x2534,0x252C,0x251C,0x2500,0x253C,0x255E,0x255F,
    0x255A,0x2554,0x2569,0x2566,0x2560,0x2550,0x256C,0x2567,
    0x2568,0x2564,0x2565,0x2559,0x2558,0x2552,0x2553,0x256B,
    0x256A,0x2518,0x250C,0x2588,0x2584,0x258C,0x2590,0x2580,
    0x03B1,0x00DF,0x0393,0x03C0,0x03A3,0x03C3,0x00B5,0x03C4,
    0x03A6,0x0398,0x03A9,0x03B4,0x221E,0x03C6,0x03B5,0x2229,
    0x2261,0x00B1,0x2265,0x2264,0x2320,0x2321,0x00F7,0x2248,
    0x00B0,0x2219,0x00B7,0x221A,0x207F,0x00B2,0x25A0,0x00A0,
};

static void write_all(const uint8_t *p, size_t n) {
    while (n > 0) {
        ssize_t w = write(STDOUT_FILENO, p, n);
        if (w < 0) { if (errno == EINTR) continue; return; }
        p += w;
        n -= (size_t)w;
    }
}

void tty_tx(uint8_t ch) {
    if (tx_tap) tx_tap(ch);
    if (ch < 0x80 || !out_is_tty) { write_all(&ch, 1); return; }
    uint16_t u = cp437_hi[ch - 0x80];
    uint8_t  b[3];
    if (u < 0x800) {
        b[0] = (uint8_t)(0xC0 | (u >> 6));
        b[1] = (uint8_t)(0x80 | (u & 0x3F));
        write_all(b, 2);
    } else {
        b[0] = (uint8_t)(0xE0 | (u >> 12));
        b[1] = (uint8_t)(0x80 | ((u >> 6) & 0x3F));
        b[2] = (uint8_t)(0x80 | (u & 0x3F));
        write_all(b, 3);
    }
}

void tty_inject(uint8_t ch) {
    if (ch == TTY_BREAK_KEY) { monitor_requested = 1; return; }
    rx_put(ch);
}
