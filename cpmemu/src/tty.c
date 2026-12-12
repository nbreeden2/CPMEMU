#include "tty.h"
#include <stdio.h>
#include <stdlib.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* The emulator runs in two environments:
 *   1. Interactive — launched in a real CMD window. stdin is a console; we
 *      put it in raw mode and use ReadConsoleInput for char-at-a-time reads.
 *   2. Subprocess — stdin/stdout are pipes (Claude driving us). Console APIs
 *      fail; we read bytes with ReadFile and poll with PeekNamedPipe.
 *
 * Init detects which we're in and takes the right path.
 */

static HANDLE h_in  = INVALID_HANDLE_VALUE;
static HANDLE h_out = INVALID_HANDLE_VALUE;
static DWORD  saved_in_mode  = 0;
static DWORD  saved_out_mode = 0;
static UINT   saved_in_cp    = 0;
static UINT   saved_out_cp   = 0;
static int    in_is_console  = 0;
static int    out_is_console = 0;
static int    initialized    = 0;
static volatile int stop_requested = 0;
static volatile int monitor_requested = 0;
static tty_idle_hook_t idle_hook = NULL;

/* Optional console-output tap. When set (e.g. by the headless turnkey driver
 * main_tk), every byte CP/M writes to the console is also handed here, for
 * capture/logging/prompt-detection. NULL by default — the interactive build
 * never sets it, so behaviour is unchanged. */
static void (*tx_tap)(uint8_t) = NULL;
void tty_set_tx_tap(void (*cb)(uint8_t)) { tx_tap = cb; }

/* The front-panel "break" key. When seen in the raw input stream it is not
 * forwarded to CP/M — it flips monitor_requested so the main loop can drop
 * into the monitor at the next batch boundary. Ctrl-\ (0x1C) is the Unix
 * convention for "quit to debugger" and is not used by CP/M apps. */
#define TTY_BREAK_KEY 0x1C

/* Simple ring buffer for pushed-back input. Big enough for a pasted MON>
 * line (256) or a control-port console.input many times over; the pump
 * below leaves input with Windows when the ring is full rather than
 * dropping it. A control-port injection beyond the free space is still
 * dropped (it can't be pushed back). */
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

/* Push an ANSI/VT100 escape sequence for a non-ASCII key. */
static void rx_put_str(const char *s) {
    while (*s) rx_put((uint8_t)*s++);
}

/* Translate a Windows virtual-key code (no ASCII equivalent) into the
 * escape sequence that xterm/VT100 would send. Returns 1 if handled. */
static int push_vk_sequence(WORD vk) {
    switch (vk) {
    case VK_UP:     rx_put_str("\x1b[A");    return 1;
    case VK_DOWN:   rx_put_str("\x1b[B");    return 1;
    case VK_RIGHT:  rx_put_str("\x1b[C");    return 1;
    case VK_LEFT:   rx_put_str("\x1b[D");    return 1;
    case VK_HOME:   rx_put_str("\x1b[H");    return 1;
    case VK_END:    rx_put_str("\x1b[F");    return 1;
    case VK_PRIOR:  rx_put_str("\x1b[5~");   return 1;   /* Page Up */
    case VK_NEXT:   rx_put_str("\x1b[6~");   return 1;   /* Page Down */
    case VK_INSERT: rx_put_str("\x1b[2~");   return 1;
    case VK_DELETE: rx_put_str("\x1b[3~");   return 1;
    case VK_F1:     rx_put_str("\x1bOP");    return 1;
    case VK_F2:     rx_put_str("\x1bOQ");    return 1;
    case VK_F3:     rx_put_str("\x1bOR");    return 1;
    case VK_F4:     rx_put_str("\x1bOS");    return 1;
    case VK_F5:     rx_put_str("\x1b[15~");  return 1;
    case VK_F6:     rx_put_str("\x1b[17~");  return 1;
    case VK_F7:     rx_put_str("\x1b[18~");  return 1;
    case VK_F8:     rx_put_str("\x1b[19~");  return 1;
    case VK_F9:     rx_put_str("\x1b[20~");  return 1;
    case VK_F10:    rx_put_str("\x1b[21~");  return 1;
    case VK_F11:    rx_put_str("\x1b[23~");  return 1;
    case VK_F12:    rx_put_str("\x1b[24~");  return 1;
    }
    return 0;
}

/* Pull any available bytes from the input source into rx_buf. Non-blocking. */
static void pump_input_impl(void) {
    if (in_is_console) {
        DWORD n = 0;
        /* 8 = room for the longest escape a key maps to; with less, the
         * events wait in the console queue until the ring drains. */
        while (rx_free() >= 8 && GetNumberOfConsoleInputEvents(h_in, &n) && n > 0) {
            INPUT_RECORD ir;
            DWORD r = 0;
            if (!ReadConsoleInputA(h_in, &ir, 1, &r) || r == 0) break;
            if (ir.EventType != KEY_EVENT) continue;
            if (!ir.Event.KeyEvent.bKeyDown) continue;
            char c = ir.Event.KeyEvent.uChar.AsciiChar;
            if (c != 0) {
                if ((uint8_t)c == TTY_BREAK_KEY) { monitor_requested = 1; continue; }
                rx_put((uint8_t)c);
                continue;
            }
            /* No ASCII equivalent — try to map to a VT100 escape. */
            push_vk_sequence(ir.Event.KeyEvent.wVirtualKeyCode);
        }
    } else {
        /* Pipe — PeekNamedPipe tells us how many bytes are ready. */
        DWORD avail = 0;
        if (!PeekNamedPipe(h_in, NULL, 0, NULL, &avail, NULL)) return;
        while (avail > 0 && rx_free() > 0) {
            uint8_t buf[64];
            DWORD room = (DWORD)rx_free();
            DWORD want = avail > sizeof buf ? sizeof buf : avail;
            if (want > room) want = room;   /* the rest stays in the pipe */
            DWORD got = 0;
            if (!ReadFile(h_in, buf, want, &got, NULL) || got == 0) break;
            for (DWORD i = 0; i < got; i++) {
                if (buf[i] == TTY_BREAK_KEY) { monitor_requested = 1; continue; }
                rx_put(buf[i]);
            }
            avail -= got;
        }
    }
}

void tty_shutdown(void) {
    if (!initialized) return;
    if (in_is_console  && h_in  != INVALID_HANDLE_VALUE) SetConsoleMode(h_in,  saved_in_mode);
    if (out_is_console && h_out != INVALID_HANDLE_VALUE) SetConsoleMode(h_out, saved_out_mode);
    if (saved_in_cp)  SetConsoleCP(saved_in_cp);
    if (saved_out_cp) SetConsoleOutputCP(saved_out_cp);
    initialized = 0;
}

int tty_init(void) {
    h_in  = GetStdHandle(STD_INPUT_HANDLE);
    h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h_in == INVALID_HANDLE_VALUE || h_out == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "tty_init: no std handles\n");
        return 1;
    }

    in_is_console  = GetConsoleMode(h_in,  &saved_in_mode)  ? 1 : 0;
    out_is_console = GetConsoleMode(h_out, &saved_out_mode) ? 1 : 0;

    if (in_is_console) {
        DWORD m = saved_in_mode;
        m &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
        SetConsoleMode(h_in, m);
    }
    if (out_is_console) {
        DWORD m = saved_out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
        SetConsoleMode(h_out, m);       /* ANSI passthrough */
        saved_in_cp  = GetConsoleCP();
        saved_out_cp = GetConsoleOutputCP();
        SetConsoleCP(437);
        SetConsoleOutputCP(437);
    }
    /* Also enable ANSI VT on stderr so emulator-generated messages
     * (e.g. the [LEDs ...] display from OUT (FF),A) can use color. */
    {
        HANDLE h_err = GetStdHandle(STD_ERROR_HANDLE);
        DWORD  em    = 0;
        if (h_err != INVALID_HANDLE_VALUE && GetConsoleMode(h_err, &em)) {
            SetConsoleMode(h_err, em | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
    }

    setvbuf(stdout, NULL, _IONBF, 0);
    /* Unbuffered stderr too — when redirected to a file (background
     * runs, CI), diagnostic output was being lost to the buffer on
     * crash/force-kill and misleading "nothing was logged" reads. */
    setvbuf(stderr, NULL, _IONBF, 0);
    atexit(tty_shutdown);
    initialized = 1;
    return 0;
}

/* Asking Windows for console input costs microseconds, which is
 * a lot set against a CP/M program that polls console status in a tight
 * loop: on some consoles it held the emulated CPU to about 2 MHz at
 * CLOCK 0. So a status poll with nothing queued asks Windows at most
 * once a millisecond, and in between answers "nothing yet". A keypress is
 * seen at most 1 ms late, and nothing is lost: input waits in the console
 * (or pipe) until the next ask. tty_rx and tty_pump_stdin still ask every
 * time. */
int tty_rx_ready(void) {
    static LARGE_INTEGER freq, next;
    if (!initialized) return 0;
    if (!rx_empty()) return 1;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (now.QuadPart < next.QuadPart) return 0;
    next.QuadPart = now.QuadPart + freq.QuadPart / 1000;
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

void tty_tx(uint8_t ch) {
    if (tx_tap) tx_tap(ch);
    DWORD written = 0;
    WriteFile(h_out, &ch, 1, &written, NULL);
}

void tty_inject(uint8_t ch) {
    /* Ctrl-\ is the front-panel break key. When typed at the local
     * keyboard, pump_input_impl intercepts it and sets monitor_requested
     * rather than queueing it. Apply the same intercept here so the
     * control protocol's console.input can drive MON> entry over the
     * socket the same way the keyboard does. */
    if (ch == TTY_BREAK_KEY) { monitor_requested = 1; return; }
    rx_put(ch);
}
