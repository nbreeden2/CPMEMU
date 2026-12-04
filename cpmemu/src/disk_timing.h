#ifndef CPMEMU_DISK_TIMING_H
#define CPMEMU_DISK_TIMING_H

/* Disk timing model (DISK_DISPLAY.md sections 8-9): how long seeks, head
 * load and rotation take on a real drive, so a controller can report
 * "busy" until then. Near enough is the goal (8.5): one generic drive per
 * kind, seek + head load + rotation + one sector.
 *
 * Each disk controller (DA_FIF, DA_DCDD, DA_CFDC, DA_WDI from
 * disk_activity.h) has its own on/off switch, set from its *_TIMING key,
 * MON> TIMING, the control port or the disk-display window. Off = the
 * controller behaves exactly as without this file. The model only answers
 * questions; it never touches a controller's state. */

#include <stdint.h>

/* ---- the switches -------------------------------------------------------- */

/* Apply the *_TIMING keys (main, after the controllers are installed).
 * A key for a controller that isn't fitted, or FIF_TIMING with
 * FIF = fdcserver, is ignored (config.c warned at load time). */
void dt_init(void);

/* Timing can be used on this controller (it is fitted, with its disk work
 * inside cpmemu). */
int  dt_available(int ctrl);

int  dt_enabled(int ctrl);
int  dt_any_enabled(void);

/* Switch a controller's timing; safe at any moment (9). Turning it off
 * first runs the controller's flush callback, so a pending operation
 * completes at once. Returns 0, or -1 if the controller isn't available. */
int  dt_set(int ctrl, int on);

/* A controller with work that can be pending registers how to finish it
 * now (data moved, result posted) - for switching off and snapshots. */
typedef void (*dt_flush_fn)(void);
void dt_register_flush(int ctrl, dt_flush_fn fn);

/* Finish every pending timed operation now (before a snapshot save). */
void dt_flush_all(void);

/* ---- the clock (8.2) ----------------------------------------------------- */

/* Model time in microseconds: emulated (cpu.cycles at CPU_SPEED) when a
 * speed is set, else the host's wall clock. A change of CPU_SPEED
 * restarts the rotations; heads stay put. */
uint64_t dt_now(void);

/* ---- the drives (8.3, 8.4) ----------------------------------------------- */

/* Microseconds from now until physical sector `sec` (0-based) of `spt` on
 * cylinder `cyl` has passed under the head: step (settle included), head
 * load if the head was unloaded, rotation to the sector, the sector
 * itself. Moves the modelled head to `cyl` and loads it. */
uint64_t dt_access(int ctrl, int unit, int cyl, int sec, int spt);

/* Microseconds to step from the modelled cylinder to `cyl` (no rotation);
 * moves the modelled head there. */
uint64_t dt_seek(int ctrl, int unit, int cyl);

/* Microseconds for one track step on this drive. */
uint64_t dt_step_us(int ctrl, int unit);

/* Head load (88-DCDD HDLOAD) / unload; dt_head_load returns the time
 * until the head is down (0 if it already is or the drive has none). */
uint64_t dt_head_load(int ctrl, int unit);
void     dt_head_unload(int ctrl, int unit);

/* The sector (0-based, of `spt`) under the head now. */
int  dt_sector_under_head(int ctrl, int unit, int spt);

/* Rotation for the display: 0-65535 = fraction of a turn since the index
 * pulse, -1 when the controller's timing is off. */
int  dt_angle(int ctrl, int unit);

/* The drive's speed in rpm (from its kind and controller). */
int  dt_rpm(int ctrl, int unit);

/* Controller names for MON>, the control port and messages: "FIF",
 * "DCDD", "CFDC", "WDI"; dt_ctrl_by_name returns -1 for an unknown one. */
const char *dt_ctrl_name(int ctrl);
int  dt_ctrl_by_name(const char *name);

#endif /* CPMEMU_DISK_TIMING_H */
