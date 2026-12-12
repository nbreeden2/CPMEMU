#ifndef CPMEMU_BGLOG_H
#define CPMEMU_BGLOG_H

/* Background messages (COMPANIONS.md section 8.3): things cpmemu reports
 * at unpredictable times - a display connecting or dropping, a modem
 * ringing, a serial link failing, the front panel's POWER switch.
 *
 * Every message is appended to logs\cpmemu.log next to cpmemu.exe (once
 * bglog_open has run). Whether it also reaches the console depends on who
 * owns the console:
 *   - start-up (before bglog_go_live): printed to stderr, as always;
 *   - the MON> prompt waiting for input: printed, then the prompt and
 *     anything half-typed are redrawn so the prompt stays the last line;
 *   - anything else (CP/M running, a monitor command busy): not printed,
 *     because the screen belongs to the program; counted instead, and the
 *     next MON> prompt says how many are waiting (MON> LOG shows them).
 * Without bglog_go_live (CPMEMUTK) every message goes to stderr. */

/* Open logs\cpmemu.log next to the exe, replacing any earlier one, and
 * write a header naming the config. Silent if the folder can't be made. */
void bglog_open(const char *config_path);

/* The console now belongs to the monitor or the emulated program. */
void bglog_go_live(void);

/* Report a background message, printf-style. A trailing newline is
 * optional. */
void bglog(const char *fmt, ...);

/* Like bglog, for good news nobody needs interrupting for (a display
 * connected, the modem answered): once live it goes to logs\cpmemu.log
 * only - not printed at MON>, not counted as unseen. Before
 * bglog_go_live it prints to stderr like bglog. */
void bglog_info(const char *fmt, ...);

/* How many messages were logged without being shown since the last call;
 * resets the count. */
int bglog_take_unseen(void);

/* Path of logs\<name>.log next to the exe. 0 on success. */
int bglog_path(const char *name, char *buf, unsigned n);

#endif
