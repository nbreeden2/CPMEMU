#ifndef CPMEMU_TTY_H
#define CPMEMU_TTY_H

#include <stdint.h>

/* Initialize Windows console: enable raw-mode input, ANSI escape output,
 * UTF-8 output codepage. Returns 0 on success. Registers atexit cleanup. */
int tty_init(void);

/* Restore previous console mode. Safe to call multiple times. */
void tty_shutdown(void);

/* Pump any pending bytes from stdin into the rx queue. Non-blocking.
 * Internal callers (tty_rx, tty_rx_ready) already invoke this; main.c
 * also calls it once per CPU batch so the break key (Ctrl-\) and any
 * other stdin activity are noticed even when the SIO card is bound
 * to a non-tty backend (TCP, USB-COM) and tty_rx is otherwise idle. */
void tty_pump_stdin(void);

/* Returns 1 if a character is available to read without blocking, else 0.
 * Non-blocking; used by the BIOS/monitor's status port. */
int tty_rx_ready(void);

/* Read one byte from the input queue. Blocks until a byte is available
 * (or tty_request_stop() is called, in which case returns 0). */
uint8_t tty_rx(void);

/* Asks any blocking tty_rx to return 0 immediately. Safe to call from a
 * Windows console-control handler. */
void tty_request_stop(void);

/* True iff tty_request_stop() has been called since startup. Consumers
 * that distinguish a shutdown-triggered zero from an ordinary empty
 * input (e.g. the monitor telling CR from Ctrl-Break) check this. */
int  tty_stop_requested(void);

/* Optional callback invoked while tty_rx is idle-waiting for input.
 * Used by the main program to keep s100 cards (e.g. DAZZLER's display
 * connection and frame emission) ticking even while the user is sitting
 * at the monitor prompt or CP/M is blocked on a console read. Pass NULL
 * to clear. */
typedef void (*tty_idle_hook_t)(void);
void tty_set_idle_hook(tty_idle_hook_t hook);

/* Optional console-output tap: every byte CP/M writes to the console is also
 * passed to `cb` (for the headless turnkey driver's capture/log/prompt
 * detection). NULL (default) = no tap; the interactive build is unchanged. */
void tty_set_tx_tap(void (*cb)(uint8_t));

/* Invoke the registered idle hook once (no-op if none set). Used by
 * non-tty blocking rx paths (e.g. serial_tcp's rx()) so card ticks
 * and the control protocol stay alive while the CPU is parked on
 * an IN instruction waiting for a byte. */
void tty_invoke_idle_hook(void);

/* Break-to-monitor: set when the user presses Ctrl-\ (0x1C). The byte is
 * swallowed and never delivered to the emulated CP/M. The main loop polls
 * tty_monitor_requested() and hands control to the monitor when set. */
int  tty_monitor_requested(void);
void tty_clear_monitor_request(void);
/* Programmatic break: equivalent to the user pressing Ctrl-\. Used by the
 * control protocol's monitor.break RPC. Safe to call at any time. */
void tty_request_monitor(void);

/* Write one byte to stdout. Always "ready" — no flow control needed. */
void tty_tx(uint8_t ch);

/* Inject a byte into the RX queue as if the user had typed it. Used
 * by the control protocol's console.input to drive CP/M programs
 * without a physical keystroke. No-op if initialized but the queue
 * is full (drop; caller may retry). */
void tty_inject(uint8_t ch);

#endif
