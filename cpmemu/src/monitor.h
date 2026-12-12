#ifndef CPMEMU_MONITOR_H
#define CPMEMU_MONITOR_H

/* Tiny front-panel monitor, entered when the emulated Z80 is HALTed or when
 * the user presses the break key (Ctrl-\). Emulates a turnkey S-100 system
 * with RESET and RUN switches: commands are
 *   G xxxx  — start running at hex address xxxx
 *   G       — resume execution from current PC
 *   R       — full system reset; execution restarts at 0000h
 * Returns when the user issues G or R; loops otherwise. */
void monitor_enter(void);

/* 1 while monitor_enter() is on the call stack — i.e. the CPU is parked
 * at the MON> prompt waiting for input. Used by the control protocol's
 * monitor.state RPC so a remote client can tell at a glance whether the
 * emulator is currently in MON> or running CP/M. */
int  monitor_is_active(void);

/* Show a background message (bglog.c) if the MON> prompt is waiting for
 * input: clear the input line, print `msg`, then redraw the prompt and
 * whatever was half-typed. Returns 1 if shown, 0 if the prompt isn't
 * waiting (the caller counts it instead). Console only: control-protocol
 * clients don't see it. */
int  monitor_show_message(const char *msg);

/* The profile's welcome text ("#:" lines, g_config.welcome), the first
 * time only: before the first MON> prompt, or by main.c before an
 * AUTOSTART run. Local console only. MON> WELCOME shows it again. */
void monitor_welcome_once(void);

#endif
