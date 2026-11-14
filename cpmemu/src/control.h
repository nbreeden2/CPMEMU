#ifndef CPMEMU_CONTROL_H
#define CPMEMU_CONTROL_H

#include <stdint.h>

/* TCP control protocol. A single-client JSON-RPC 2.0 listener on
 * 127.0.0.1:<port> that lets external programs (the MCP bridge,
 * test scripts, nc for poking around) drive the emulator
 * programmatically. Runs alongside the interactive monitor — both
 * see the same emulator state. See control.c for the method
 * dispatch table and event topics.
 *
 * Threading: single-threaded. control_tick() is polled from the main
 * loop (and from the tty idle hook) every ~1ms of wall time. Accept +
 * recv are non-blocking. */

/* Bind on 127.0.0.1:port and start listening. port = 0 disables the
 * feature entirely. Returns 0 on success. */
int  control_init(uint16_t port);

/* Poll the listener socket (accept new client if any) and the client
 * socket (drain received bytes, dispatch complete JSON-RPC messages).
 * Called from the main loop at each batch boundary and from the tty
 * idle hook during monitor waits. */
void control_tick(void);

/* Clean shutdown: disconnect any client, close the listener. */
void control_shutdown(void);

/* --- Events emitted by the rest of the emulator ---------------------
 *
 * These functions are safe no-ops when no client is connected or no
 * client has subscribed to the topic in question. */

void control_event_cpu_stopped(const char *reason);   /* halt|breakpoint|pause|timeout */
void control_event_console_output(uint8_t byte);      /* a single CP/M console TX byte */

/* Monitor I/O events — emitted while the CPU is parked in the interactive
 * MON> prompt. The local CMD window still owns the visual prompt; these
 * events let a control client (the MCP bridge) attach simultaneously and
 * see / drive the same prompt remotely. monitor.output fires per byte the
 * monitor would print; monitor.entered / monitor.exited bracket each
 * session so the client knows whether the CPU is paused at MON> right
 * now without having to scrape the byte stream. */
void control_event_monitor_output(uint8_t byte);
void control_event_monitor_entered(const char *reason);  /* halt|breakpoint|break|power-on */
void control_event_monitor_exited(void);

/* --- Pause request from control client ------------------------------
 *
 * A client's cpu.pause call sets a flag that the main loop checks
 * after each batch; when set, it breaks out of the run loop as if a
 * breakpoint had fired. Clearing happens automatically when the pause
 * takes effect. */
int  control_pause_requested(void);
void control_clear_pause_request(void);
/* STOPPED run state (FRONT_PANEL.md section 9): the CPU holds - no
 * instructions run - but there is no MON> prompt. Entered on a pause
 * request, left by cpu.run / the monitor. */
int  control_cpu_stopped(void);
void control_request_pause(void);  /* stop at the next instruction (panel STOP) */
void control_set_stopped(int stopped);

#endif
