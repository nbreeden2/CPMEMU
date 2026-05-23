#include "rtc.h"
#include "s100.h"

#include <stdint.h>
#include <time.h>

/* Selector last written to port 41h. The BIOS writes 0..7 to pick a
 * field, then reads port 42h. 0FFh toggles BCD vs decimal output for
 * the BCD-capable fields (BIOS doesn't use the toggle; we still
 * support it). */
static uint8_t g_sel = 0;
static int     g_bcd = 1;

static uint8_t to_bcd(int n) {
    return (uint8_t)(((n / 10) << 4) | (n % 10));
}

static uint8_t maybe_bcd(int n) {
    return g_bcd ? to_bcd(n) : (uint8_t)n;
}

/* Julian day number for a proleptic Gregorian Y/M/D (Fliegel & Van
 * Flandern). Defined for any positive Y/M/D the C library can give us.
 *
 * CP/M 3 numbers days starting at 1 = 1978-01-01, so we subtract one
 * less than JD(1978-01-01) to get the right offset. */
static int julian_day(int y, int m, int d) {
    int a = (14 - m) / 12;
    int yr = y + 4800 - a;
    int mo = m + 12 * a - 3;
    return d + (153 * mo + 2) / 5
             + 365 * yr + yr / 4 - yr / 100 + yr / 400
             - 32045;
}

/* JD(1978-01-01) - 1; CP/M treats 1978-01-01 as day 1, not day 0. */
#define JD_CPM_EPOCH 2443509

static uint8_t rtc_port_in(uint8_t port) {
    if (port != 0x42) return g_sel;     /* port 41h read returns last sel */

    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    if (!lt) return 0xFF;

    int year   = lt->tm_year + 1900;
    int month  = lt->tm_mon + 1;
    int day    = lt->tm_mday;
    int days   = julian_day(year, month, day) - JD_CPM_EPOCH;
    if (days < 0)        days = 0;
    if (days > 0xFFFF)   days = 0xFFFF;

    switch (g_sel) {
    case 0: return maybe_bcd(lt->tm_sec);
    case 1: return maybe_bcd(lt->tm_min);
    case 2: return maybe_bcd(lt->tm_hour);
    case 3: return (uint8_t)(days & 0xFF);
    case 4: return (uint8_t)((days >> 8) & 0xFF);
    case 5: return maybe_bcd(day);
    case 6: return maybe_bcd(month);
    case 7: return maybe_bcd(year % 100);
    default: return 0xFF;
    }
}

static void rtc_port_out(uint8_t port, uint8_t val) {
    if (port != 0x41) return;           /* writes to 42h ignored */
    if (val == 0xFF) { g_bcd = !g_bcd; return; }
    if (val <= 7)    g_sel = val;
}

static s100_card_t rtc_card = {
    .name     = "Z80pack RTC",
    .port_in  = rtc_port_in,
    .port_out = rtc_port_out,
};

void rtc_init(void) {
    static const uint8_t rtc_ports[] = { 0x41, 0x42 };
    s100_register(&rtc_card, rtc_ports, sizeof rtc_ports, 0, 0);
}
