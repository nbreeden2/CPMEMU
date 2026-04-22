#include "monitor.h"
#include "cpu.h"
#include "tty.h"
#include "trace.h"

#include <stddef.h>
#include <stdint.h>
#include <ctype.h>

static void mon_puts(const char *s) {
    while (*s) tty_tx((uint8_t)*s++);
}

static void mon_hex4(uint16_t v) {
    static const char hex[] = "0123456789ABCDEF";
    tty_tx((uint8_t)hex[(v >> 12) & 0xF]);
    tty_tx((uint8_t)hex[(v >>  8) & 0xF]);
    tty_tx((uint8_t)hex[(v >>  4) & 0xF]);
    tty_tx((uint8_t)hex[(v >>  0) & 0xF]);
}

/* Read one line with minimal editing. Returns bytes written (excluding NUL).
 * A byte of 0 from tty_rx means the main loop is shutting down — we return
 * a zero-length, NUL-terminated buffer so the caller can bail. */
static size_t mon_readline(char *buf, size_t bufsz) {
    size_t n = 0;
    for (;;) {
        uint8_t c = tty_rx();
        if (c == 0) {
            buf[n] = 0;
            return 0;
        }
        if (c == '\r' || c == '\n') {
            mon_puts("\r\n");
            buf[n] = 0;
            return n;
        }
        if (c == 0x08 || c == 0x7F) {           /* BS / DEL */
            if (n > 0) { n--; mon_puts("\b \b"); }
            continue;
        }
        if (c < 0x20) continue;                 /* ignore other control chars */
        if (n + 1 < bufsz) {
            buf[n++] = (char)c;
            tty_tx(c);
        }
    }
}

/* Parse up to four hex digits. Leading whitespace skipped. Returns 1 on
 * success with *out set, 0 on any non-hex char or if no digits were seen. */
static int parse_hex4(const char *s, uint16_t *out) {
    while (*s == ' ' || *s == '\t') s++;
    uint32_t v = 0;
    int ndig = 0;
    while (*s) {
        int d;
        if (*s >= '0' && *s <= '9')       d = *s - '0';
        else if (*s >= 'A' && *s <= 'F')  d = *s - 'A' + 10;
        else if (*s >= 'a' && *s <= 'f')  d = *s - 'a' + 10;
        else break;
        v = (v << 4) | (uint32_t)d;
        if (v > 0xFFFF) return 0;
        ndig++;
        s++;
    }
    while (*s == ' ' || *s == '\t') s++;
    if (*s != 0) return 0;                      /* trailing garbage */
    if (ndig == 0) return 0;
    *out = (uint16_t)v;
    return 1;
}

/* Full system reset. Drives the Z80 RESET line (PC=0, IFF cleared, IM 0).
 * Additional device resets will be hooked in here as they are implemented. */
static void system_reset(void) {
    cpu_reset(0x0000);
    trace_printf("MON: system reset, PC=0000");
}

void monitor_enter(void) {
    char line[64];

    mon_puts("\r\n*** MONITOR ***\r\n");
    mon_puts(cpu.halted ? "Z80 HALTED at PC=" : "Z80 STOPPED at PC=");
    mon_hex4(cpu.pc);
    mon_puts("\r\n");
    trace_printf("MON: entered at PC=%04X halted=%d", cpu.pc, cpu.halted);

    for (;;) {
        mon_puts("MON> ");
        size_t n = mon_readline(line, sizeof line);
        if (n == 0 && line[0] == 0) {
            /* Empty line OR shutdown signal. mon_readline returns 0 for both;
             * distinguish by checking whether any chars were echoed — on an
             * empty CR we still saw at least the prompt cycle, on shutdown
             * tty_rx returned 0 immediately. Either way, looping re-prompts
             * is fine; the main loop's stop_flag will pull us out. */
            continue;
        }

        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        char cmd = (char)toupper((unsigned char)*p);
        if (*p) p++;

        if (cmd == 'G') {
            const char *q = p;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == 0) {
                /* Bare G — resume from current PC. */
                cpu.halted = 0;
                trace_printf("MON: G (resume at PC=%04X)", cpu.pc);
                return;
            }
            uint16_t addr;
            if (parse_hex4(p, &addr)) {
                cpu.pc = addr;
                cpu.halted = 0;
                trace_printf("MON: G %04X", addr);
                return;
            }
            mon_puts("?\r\n");
            continue;
        }
        if (cmd == 'R') {
            /* R takes no argument. */
            while (*p == ' ' || *p == '\t') p++;
            if (*p != 0) { mon_puts("?\r\n"); continue; }
            system_reset();
            return;
        }
        if (cmd == 0) continue;                 /* blank line */
        mon_puts("?\r\n");
    }
}
