#ifndef CPMEMU_RTC_H
#define CPMEMU_RTC_H

/* IMSAI / Z80pack-style RTC card on ports 41h (CLKCMD) and 42h (CLKDAT).
 *
 * Protocol matches what the supplied CP/M 3 BNKBIOS3 expects:
 *   OUT 41H, n      select field 0..7 (or 0FFh to toggle BCD/decimal)
 *   IN  42H         read currently selected field
 *
 * Fields (BCD unless noted):
 *   0 seconds  1 minutes  2 hours (0..23)
 *   3 days-since-1978-01-01 low byte  (binary, NOT bcd)
 *   4 days-since-1978-01-01 high byte (binary, NOT bcd)
 *   5 day-of-month  6 month  7 year (last two digits)
 *
 * Writes to the data port are ignored - we mirror Z80pack's "host clock
 * is read-only" behavior, so DATE SET inside CP/M is a no-op. */
void rtc_init(void);

#endif
