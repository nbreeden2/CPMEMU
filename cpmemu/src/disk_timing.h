#ifndef CPMEMU_DISK_TIMING_H
#define CPMEMU_DISK_TIMING_H

/* Disk timing model (DISK_DISPLAY.md sections 8-9): how long a seek, head
 * load and rotation take on a real drive, so the controller can report
 * "busy" until then. Near enough is the goal (8.5): one generic drive per
 * kind, seek + head load + rotation + one sector.
 *
 * Only the IMSAI FIF (FIF = internal) uses it, switched by FIF_TIMING,
 * MON> TIMING, the control port or the disk-display window. Off = the FIF
 * behaves exactly as without this file. The model only answers questions;
 * it never touches the controller's state. The functions take a controller
 * id (DA_* from disk_activity.h) to match the activity record; every other
 * controller is simply never available. */

#include <stdint.h>

/* Apply FIF_TIMING (main, after the FIF is installed). Ignored with
 * FIF = fdcserver (config.c warned at load time). */
void dt_init(void);

/* Timing can be used on this controller: the FIF with its disks inside
 * cpmemu. */
int  dt_available(int ctrl);

int  dt_enabled(int ctrl);
int  dt_any_enabled(void);

/* Switch timing; safe at any moment (9). Turning it off first runs the
 * controller's flush callback, so a pending operation completes at once.
 * Returns 0, or -1 if the controller isn't available. */
int  dt_set(int ctrl, int on);

/* The controller registers how to finish pending work now (data moved,
 * result posted) - for switching off and snapshots. */
typedef void (*dt_flush_fn)(void);
void dt_register_flush(int ctrl, dt_flush_fn fn);

/* Finish every pending timed operation now (before a snapshot save). */
void dt_flush_all(void);

/* Model time in microseconds (8.2): emulated (cpu.cycles at CPU_SPEED)
 * when a speed is set, else the host's wall clock. A change of CPU_SPEED
 * restarts the rotations; heads stay put. */
uint64_t dt_now(void);

/* Microseconds from now until physical sector `sec` (0-based) of `spt` on
 * cylinder `cyl` has passed under the head: step (settle included), head
 * load if the head was unloaded, rotation to the sector, the sector
 * itself. Moves the modelled head to `cyl` and loads it. */
uint64_t dt_access(int ctrl, int unit, int cyl, int sec, int spt);

/* Rotation for the display: 0-65535 = fraction of a turn since the index
 * pulse, -1 when timing is off. */
int  dt_angle(int ctrl, int unit);

/* The drive's speed in rpm for the display; 0 for a controller without
 * timing. */
int  dt_rpm(int ctrl, int unit);

/* Controller name for messages: "FIF", "DCDD", "CFDC", "WDI". */
const char *dt_ctrl_name(int ctrl);

#endif /* CPMEMU_DISK_TIMING_H */
