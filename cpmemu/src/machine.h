#ifndef CPMEMU_MACHINE_H
#define CPMEMU_MACHINE_H

/* Whole-machine operations shared by the monitor, the control port and
 * the graphical front panel (FRONT_PANEL.md section 10). */

#include <stdint.h>

/* The ROM image start-up loaded (CNF ROM= or --rom), for power-on. */
void     machine_set_rom(const char *path);

/* The power-on jump: AUTOSTART if set, else 0000. Every reset uses it. */
uint16_t machine_poweron_pc(void);
/* Where a reset (not power-on) starts: machine_poweron_pc(), or 0000 with
 * a Tarbell boot ROM fitted. */
uint16_t machine_reset_pc(void);

/* RESET: CPU to the power-on jump; ext_clear also resets every card
 * (the CP-A's EXT CLR, MON> RESET). Memory is untouched. */
void     machine_reset(int ext_clear);

/* POWER on: RAM wakes up random (RAM_SEED repeats it), ROM reloaded,
 * every card reset, CPU at the power-on jump. Returns the seed used. */
uint32_t machine_power_on(void);

#endif
