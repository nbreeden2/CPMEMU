#ifndef CPMEMU_AUTOSTART_H
#define CPMEMU_AUTOSTART_H

/* Companion autostart (COMPANIONS.md sections 6 and 7).
 *
 * autostart_companions() starts every companion whose _AUTOSTART key is on
 * and that companions_resolve() says can start: it skips one already
 * listening on its port, finds the exe next to cpmemu.exe (or in the dev
 * tree), sends its output to logs\<program>.log, keeps its window from
 * taking focus, and puts the window that was in front back in front.
 * Every companion runs in a job object, so it closes when cpmemu does.
 * Call once, after the cards and serial backends are set up.
 *
 * autostart_shutdown() lets sound-player leave on its own (it exits when
 * cpmemu's connection drops) for a moment, then closes the rest. Call
 * after s100_shutdown_all(). Not built into CPMEMUTK. */

void autostart_companions(void);
void autostart_shutdown(void);

#endif
