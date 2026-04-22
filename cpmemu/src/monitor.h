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

#endif
