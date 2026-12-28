#include "monitor.h"
#include "control.h"
#include "cpu.h"
#include "tty.h"
#include "trace.h"
#include "hex.h"
#include "memory.h"
#include "bp.h"
#include "io.h"
#include "disasm.h"
#include "config.h"
#include "s100.h"
#include "bpio.h"
#include "sound.h"
#include "serial_modem.h"
#include "dcdd.h"
#include "cromemco_fdc_card.h"
#include "tarbell.h"
#include "proctec_cuts.h"
#include "fif_local_glue.h"
#include "disk_activity.h"
#include "disk_timing.h"
#include "am9511_card.h"
#include "snapshot.h"
#include "bglog.h"
#include "speed_meter.h"
#include "docs_open.h"

/* Defined in main.c. Asks the outer run loop to shut down. */
extern void emulator_request_exit(void);

/* Defined in main.c. Restarts the CPU-speed throttle's measurement
 * window so a speed change (or monitor exit) takes effect cleanly. */
extern void speed_session_reset(void);

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "machine.h"
#include "panel.h"
#ifdef _WIN32
#include <io.h>       /* _findfirst / _findnext for FIF DIR / DCDD DIR */
#endif
#include "plat.h"

/* Parse a decimal count (1..65535) starting at *p. Skips leading
 * whitespace internally. *after points past the digits on success.
 * Returns 1 on success, 0 on no-digits / overflow / non-decimal char.
 *
 * Used for the "+nn" count after E and U — by user request these are
 * decimal, even though everywhere else (addresses, ports, byte values)
 * is hex. The mental model: addresses are hex (period-correct, matches
 * the disassembly), but "how many do I want" is more naturally decimal. */
static int parse_decimal_count(const char *p, uint16_t *out, const char **after) {
    while (*p == ' ' || *p == '\t') p++;
    char *end = NULL;
    unsigned long v = strtoul(p, &end, 10);
    if (end == p) return 0;             /* no digits */
    if (v == 0 || v > 0xFFFF) return 0; /* zero or too big */
    *out = (uint16_t)v;
    *after = end;
    return 1;
}

/* Send one byte of monitor output to both the local CMD window (where
 * the human's MON> prompt lives) and any subscribed control-protocol
 * client. The multiplexed model lets a remote client see exactly what
 * the human sees, byte-for-byte, without taking the prompt away from
 * the CMD window. */
static void mon_tx(uint8_t c) {
    tty_tx(c);
    control_event_monitor_output(c);
}

static void mon_puts(const char *s) {
    while (*s) mon_tx((uint8_t)*s++);
}

static void mon_hex4(uint16_t v) {
    static const char hex[] = "0123456789ABCDEF";
    mon_tx((uint8_t)hex[(v >> 12) & 0xF]);
    mon_tx((uint8_t)hex[(v >>  8) & 0xF]);
    mon_tx((uint8_t)hex[(v >>  4) & 0xF]);
    mon_tx((uint8_t)hex[(v >>  0) & 0xF]);
}

/* printf-like, routed through mon_tx so output stays on the same stream
 * as the monitor prompt and doesn't fight with the CP/M VT100 state.
 * Bytes are mirrored to subscribed control-protocol clients. */
static void mon_printf(const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n > sizeof buf - 1) n = (int)sizeof buf - 1;
    for (int i = 0; i < n; i++) mon_tx((uint8_t)buf[i]);
}

/* The line being typed, for monitor_show_message's redraw. g_prompt_live
 * is set only while the main MON> prompt waits (not a sub-prompt such as
 * NEXT's "switches (hex):"). */
static const char *g_rl_buf;
static size_t      g_rl_len;
static int         g_prompt_live;

static void con_puts(const char *s);

/* Read one line with minimal editing. Returns bytes written (excluding NUL).
 * A byte of 0 from tty_rx means the main loop is shutting down — we return
 * a zero-length, NUL-terminated buffer so the caller can bail.
 *
 * Key escape sequences (arrows, F-keys: ESC O x, ESC [ ... final) are
 * swallowed whole rather than typed into the line. F1 at the main MON>
 * prompt turns the line into "DOCS <first word typed>" and enters it:
 * the manual, at that command's section.
 *
 * A line longer than the buffer is refused, not cut short: the first
 * character that doesn't fit rings the bell, the rest are dropped, and
 * Enter prints "? line too long" and returns an empty line, so nothing
 * half-typed runs. */
static size_t mon_readline(char *buf, size_t bufsz) {
    size_t n = 0;
    int over = 0;
    g_rl_buf = buf;
    g_rl_len = 0;
    for (;;) {
        uint8_t c = tty_rx();
        if (c == 0) {
            buf[n] = 0;
            return 0;
        }
        if (c == 0x1B) {
            uint8_t c2 = tty_rx();
            if (c2 == 0) { buf[n] = 0; return 0; }
            int f1 = 0, seq = 1;
            if (c2 == 'O') {                            /* SS3: F1-F4, keypad */
                uint8_t c3 = tty_rx();
                if (c3 == 0) { buf[n] = 0; return 0; }
                f1 = (c3 == 'P');
            } else if (c2 == '[') {                     /* CSI ... final byte */
                char s[8];
                int k = 0;
                for (;;) {
                    uint8_t c3 = tty_rx();
                    if (c3 == 0) { buf[n] = 0; return 0; }
                    if (k < 7) s[k++] = (char)c3;
                    if (c3 >= 0x40 && c3 <= 0x7E) break;
                }
                s[k] = 0;
                f1 = (strcmp(s, "11~") == 0);           /* F1 on some terminals */
            } else {
                seq = 0;                                /* bare ESC: keep the key after it */
                c = c2;
            }
            if (seq) {
                if (f1 && g_prompt_live) {
                    char word[24];
                    size_t i = 0, w = 0;
                    while (i < n && (buf[i] == ' ' || buf[i] == '\t')) i++;
                    while (i < n && buf[i] != ' ' && buf[i] != '\t' && w + 1 < sizeof word)
                        word[w++] = buf[i++];
                    word[w] = 0;
                    n = (size_t)snprintf(buf, bufsz, w ? "DOCS %s" : "DOCS", word);
                    if (n >= bufsz) n = bufsz - 1;
                    con_puts("\r\x1b[KMON> ");          /* show what F1 runs */
                    con_puts(buf);
                    mon_puts("\r\n");
                    return n;
                }
                continue;
            }
        }
        if (c == '\r' || c == '\n') {
            mon_puts("\r\n");
            if (over) {
                mon_printf("? line too long (at most %u characters)\r\n",
                           (unsigned)(bufsz - 1));
                n = 0;
            }
            buf[n] = 0;
            return n;
        }
        if (c == 0x08 || c == 0x7F) {           /* BS / DEL */
            if (over) continue;                 /* the line is refused anyway */
            if (n > 0) { n--; mon_puts("\b \b"); }
            g_rl_len = n;
            continue;
        }
        if (c < 0x20) continue;                 /* ignore other control chars */
        if (n + 1 < bufsz) {
            buf[n++] = (char)c;
            mon_tx(c);
        } else if (!over) {
            over = 1;
            mon_tx(0x07);                       /* bell: this one didn't fit */
        }
        g_rl_len = n;
    }
}

/* Local console only (tty_tx, not mon_tx): control-protocol clients wait
 * for "MON> " in the monitor output, so a redrawn prompt must not reach
 * them. */
static void con_puts(const char *s) {
    while (*s) tty_tx((uint8_t)*s++);
}

int monitor_show_message(const char *msg) {
    if (!g_prompt_live) return 0;
    con_puts("\r\x1b[K");                       /* clear the prompt line */
    con_puts(msg);
    con_puts("\r\nMON> ");
    for (size_t i = 0; i < g_rl_len; i++) tty_tx((uint8_t)g_rl_buf[i]);
    return 1;
}

static int g_welcome_shown;

void monitor_welcome_once(void) {
    if (g_welcome_shown) return;
    g_welcome_shown = 1;
    if (!g_config.welcome) return;
    con_puts("\r\n");
    con_puts(g_config.welcome);
}

/* "N new log messages (LOG to view)" before a prompt, if any arrived while
 * the console belonged to something else. Local console only, as above. */
static void show_unseen(void) {
    int n = bglog_take_unseen();
    if (n > 0) {
        char m[80];
        snprintf(m, sizeof m, "%d new log message%s (LOG to view)\r\n",
                 n, n == 1 ? "" : "s");
        con_puts(m);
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

/* Parse a hex prefix: skip leading whitespace, consume 1..4 hex digits,
 * return a pointer just past the last digit. Unlike parse_hex4 it tolerates
 * trailing characters — the caller inspects them. Returns NULL if no
 * digits were found or the value exceeds FFFF. */
static const char *parse_hex_prefix(const char *s, uint16_t *out) {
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
        if (v > 0xFFFF) return NULL;
        ndig++;
        s++;
    }
    if (ndig == 0) return NULL;
    *out = (uint16_t)v;
    return s;
}

/* Front-panel "current address" register. Persists across monitor
 * entries. `E xxxx` sets it; bare `E` advances by 1 (saturating at FFFF);
 * `E +xx` dumps xx bytes and leaves it at the last-shown address. */
static uint16_t cur_addr = 0;

static void show_byte_at(uint16_t a) {
    mon_printf("%04X: %02X\r\n", (unsigned)a, (unsigned)mem_read(a));
}

/* Classic hex dump: 16 bytes per row, aligned to a 16-byte boundary.
 * Cells outside [start, start+count) are blanked so partial rows at the
 * ends show just the requested bytes. */
static void dump_range(uint16_t start, uint32_t count) {
    uint32_t end = (uint32_t)start + count;   /* exclusive, may be 0x10000 */
    uint32_t row_base = (uint32_t)start & ~0xFu;
    while (row_base < end) {
        mon_printf("%04X:", (unsigned)(row_base & 0xFFFF));
        char ascii[16];
        for (int i = 0; i < 16; i++) {
            if (i == 8) mon_tx(' ');            /* extra mid-row gap */
            uint32_t a = row_base + (uint32_t)i;
            if (a < (uint32_t)start || a >= end) {
                mon_puts("   ");
                ascii[i] = ' ';
            } else {
                uint8_t b = mem_read((uint16_t)a);
                mon_printf(" %02X", (unsigned)b);
                ascii[i] = (b >= 0x20 && b < 0x7F) ? (char)b : '.';
            }
        }
        mon_puts("  ");
        for (int i = 0; i < 16; i++) mon_tx((uint8_t)ascii[i]);
        mon_puts("\r\n");
        row_base += 16;
    }
}

/* Six syntactic forms:
 *   E                — advance current by 1 (saturates at FFFF), show byte
 *   E xxxx           — set current=xxxx, show byte there
 *   E +nn            — dump nn (decimal) bytes from current; advance
 *   E xxxx +nn       — set current=xxxx, dump nn (decimal) bytes, advance
 *   E ssss eeee      — dump inclusive range ssss..eeee, advance to eeee
 *   (the xxxx form alone with no second token and no + is just "show one")
 * Addresses (xxxx, ssss, eeee) are hex; the count after "+" is DECIMAL
 * (1..65535). Ranges past FFFF stop there rather than wrap. Ranges with
 * eeee < ssss are rejected. */
static void cmd_examine(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    if (*p == 0) {
        if (cur_addr < 0xFFFF) cur_addr++;
        show_byte_at(cur_addr);
        return;
    }

    if (*p != '+') {
        uint16_t addr;
        const char *after = parse_hex_prefix(p, &addr);
        if (!after) { mon_puts("?\r\n"); return; }
        cur_addr = addr;
        p = after;
        while (*p == ' ' || *p == '\t') p++;
    }

    if (*p == 0) {
        show_byte_at(cur_addr);
        return;
    }

    if (*p == '+') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) { mon_puts("?\r\n"); return; }   /* "E +" with no count */

        uint16_t count;
        const char *after;
        /* Count after "+" is DECIMAL, not hex — addresses are hex,
         * but "how many bytes do I want" reads more naturally in
         * decimal (E +20 = 20 bytes, not 32). */
        if (!parse_decimal_count(p, &count, &after)) {
            mon_puts("?\r\n"); return;
        }
        while (*after == ' ' || *after == '\t') after++;
        if (*after != 0) { mon_puts("?\r\n"); return; }

        uint32_t end = (uint32_t)cur_addr + (uint32_t)count;
        if (end > 0x10000) end = 0x10000;
        dump_range(cur_addr, end - (uint32_t)cur_addr);
        cur_addr = (uint16_t)(end - 1);
        return;
    }

    /* Range form: E ssss eeee. The first hex already set cur_addr = ssss. */
    uint16_t end_addr;
    const char *after = parse_hex_prefix(p, &end_addr);
    if (!after) { mon_puts("?\r\n"); return; }
    while (*after == ' ' || *after == '\t') after++;
    if (*after != 0) { mon_puts("?\r\n"); return; }
    if (end_addr < cur_addr) { mon_puts("?\r\n"); return; }

    uint32_t count = (uint32_t)end_addr - (uint32_t)cur_addr + 1;
    dump_range(cur_addr, count);
    cur_addr = end_addr;
}

/* Deposit bytes into memory.
 *   D xxxx vv [vv...]  — write bytes starting at xxxx; current := last-written
 *   D vv [vv...]       — advance current by 1, write vv, continue advancing
 * First token is treated as an address if it has 3-4 hex digits, as a
 * byte value if 1-2. Byte values must fit in 0..FF. ROM addresses are
 * silently skipped by mem_write; a trailing warning reports the count.
 * Writes past FFFF are rejected (no partial writes). */
static void cmd_deposit(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) { mon_puts("?\r\n"); return; }

    const char *tok = p;
    uint16_t first;
    const char *after = parse_hex_prefix(p, &first);
    if (!after) { mon_puts("?\r\n"); return; }
    int first_digits = (int)(after - tok);

    uint16_t write_addr;
    uint8_t  buf[128];
    int      count = 0;

    if (first_digits >= 3) {
        /* Address form. */
        write_addr = first;
        p = after;
    } else {
        /* Value form: first token is a byte, lands at cur_addr+1. */
        if (cur_addr >= 0xFFFF) { mon_puts("? overflow\r\n"); return; }
        write_addr = (uint16_t)(cur_addr + 1);
        buf[count++] = (uint8_t)first;
        p = after;
    }

    /* Parse remaining byte values. */
    for (;;) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) break;
        const char *btok = p;
        uint16_t bv;
        const char *ba = parse_hex_prefix(p, &bv);
        if (!ba) { mon_puts("?\r\n"); return; }
        if (bv > 0xFF || (ba - btok) > 2) { mon_puts("?\r\n"); return; }
        if (count >= (int)sizeof buf) { mon_puts("? too many\r\n"); return; }
        buf[count++] = (uint8_t)bv;
        p = ba;
    }

    if (count == 0) { mon_puts("?\r\n"); return; }

    if ((uint32_t)write_addr + (uint32_t)count - 1u > 0xFFFF) {
        mon_puts("? overflow\r\n");
        return;
    }

    int skipped = 0;
    for (int i = 0; i < count; i++) {
        uint16_t a = (uint16_t)(write_addr + i);
        if (!mem_write(a, buf[i])) skipped++;
    }
    cur_addr = (uint16_t)(write_addr + count - 1);
    if (skipped > 0) {
        mon_printf("? %d bytes skipped (protected)\r\n", skipped);
    }
    trace_printf("MON: DEPOSIT %04X..%04X (%d bytes)", write_addr, cur_addr, count);
}

/* Decode F into an 8-letter flag display. The Z80 names are SZ5H3PNC;
 * the 8080 names are SZ0A0P1C — same bit positions but the always-0
 * bits 5/3 are labeled "0" and the always-1 bit 1 is "1" per Intel
 * docs. Each slot shows the letter if set, '-' if clear. */
static void decode_flags_z80(uint8_t f, char *out) {
    static const char names[8] = "SZ5H3PNC";
    for (int i = 0; i < 8; i++) {
        uint8_t bit = (uint8_t)(0x80u >> i);
        out[i] = (f & bit) ? names[i] : '-';
    }
    out[8] = 0;
}

static void decode_flags_8080(uint8_t f, char *out) {
    static const char names[8] = "SZ0A0P1C";
    for (int i = 0; i < 8; i++) {
        uint8_t bit = (uint8_t)(0x80u >> i);
        out[i] = (f & bit) ? names[i] : '-';
    }
    out[8] = 0;
}

static void decode_flags(uint8_t f, char *out) {
    if (cpu_personality == PERS_8080) decode_flags_8080(f, out);
    else                              decode_flags_z80(f, out);
}

static void show_regs_z80(void) {
    char flags[9];
    decode_flags_z80(cpu.f, flags);

    uint16_t bc = (uint16_t)((cpu.b << 8) | cpu.c);
    uint16_t de = (uint16_t)((cpu.d << 8) | cpu.e);
    uint16_t hl = (uint16_t)((cpu.h << 8) | cpu.l);
    uint16_t af2 = (uint16_t)((cpu.a_ << 8) | cpu.f_);
    uint16_t bc2 = (uint16_t)((cpu.b_ << 8) | cpu.c_);
    uint16_t de2 = (uint16_t)((cpu.d_ << 8) | cpu.e_);
    uint16_t hl2 = (uint16_t)((cpu.h_ << 8) | cpu.l_);

    mon_printf("PC=%04X SP=%04X  A=%02X F=%02X(%s)  BC=%04X DE=%04X HL=%04X\r\n",
        cpu.pc, cpu.sp, cpu.a, cpu.f, flags, bc, de, hl);
    mon_printf("IX=%04X IY=%04X  AF'=%04X BC'=%04X DE'=%04X HL'=%04X\r\n",
        cpu.ix, cpu.iy, af2, bc2, de2, hl2);
    mon_printf("I=%02X R=%02X IM=%d IFF1=%d IFF2=%d%s\r\n",
        cpu.i, cpu.r, cpu.im, cpu.iff1, cpu.iff2,
        cpu.halted ? "  [HALTED]" : "");
}

/* 8080-flavored register dump: only the 8080-visible state. No IX/IY,
 * no shadow set, no I/R/IM/IFF — those don't exist on a real 8080. */
static void show_regs_8080(void) {
    char flags[9];
    decode_flags_8080(cpu.f, flags);

    uint16_t bc = (uint16_t)((cpu.b << 8) | cpu.c);
    uint16_t de = (uint16_t)((cpu.d << 8) | cpu.e);
    uint16_t hl = (uint16_t)((cpu.h << 8) | cpu.l);

    mon_printf("PC=%04X SP=%04X  A=%02X F=%02X(%s)  BC=%04X DE=%04X HL=%04X%s\r\n",
        cpu.pc, cpu.sp, cpu.a, cpu.f, flags, bc, de, hl,
        cpu.halted ? "  [HALTED]" : "");
}

static void show_regs(void) {
    if (cpu_personality == PERS_8080) show_regs_8080();
    else                              show_regs_z80();
}

/* Register setters — one trivial function per name. Macros keep the
 * boilerplate manageable. Return 1 on success, 0 if value out of range. */
#define R8_SETTER(nm, field)                                            \
    static int set_##nm(uint16_t v) {                                   \
        if (v > 0xFF) return 0;                                         \
        cpu.field = (uint8_t)v;                                         \
        return 1;                                                       \
    }
#define R16P_SETTER(nm, hi, lo)                                         \
    static int set_##nm(uint16_t v) {                                   \
        cpu.hi = (uint8_t)(v >> 8);                                     \
        cpu.lo = (uint8_t)v;                                            \
        return 1;                                                       \
    }
#define R16_SETTER(nm, field)                                           \
    static int set_##nm(uint16_t v) { cpu.field = v; return 1; }

R8_SETTER (A,  a)  R8_SETTER (F,  f)  R8_SETTER (B,  b)  R8_SETTER (C,  c)
R8_SETTER (D,  d)  R8_SETTER (E,  e)  R8_SETTER (H,  h)  R8_SETTER (L,  l)
R8_SETTER (I,  i)  R8_SETTER (R,  r)
R16P_SETTER(AF, a, f) R16P_SETTER(BC, b, c)
R16P_SETTER(DE, d, e) R16P_SETTER(HL, h, l)
R16_SETTER (IX, ix) R16_SETTER (IY, iy) R16_SETTER (SP, sp) R16_SETTER (PC, pc)
R8_SETTER (A2, a_) R8_SETTER (F2, f_) R8_SETTER (B2, b_) R8_SETTER (C2, c_)
R8_SETTER (D2, d_) R8_SETTER (E2, e_) R8_SETTER (H2, h_) R8_SETTER (L2, l_)
R16P_SETTER(AF2, a_, f_) R16P_SETTER(BC2, b_, c_)
R16P_SETTER(DE2, d_, e_) R16P_SETTER(HL2, h_, l_)

static int set_IM  (uint16_t v) { if (v > 2) return 0; cpu.im   = (uint8_t)v; return 1; }
static int set_IFF1(uint16_t v) { if (v > 1) return 0; cpu.iff1 = (uint8_t)v; return 1; }
static int set_IFF2(uint16_t v) { if (v > 1) return 0; cpu.iff2 = (uint8_t)v; return 1; }

static const struct {
    const char *name;
    int (*setter)(uint16_t);
} REG_TABLE[] = {
    {"A", set_A}, {"F", set_F}, {"B", set_B}, {"C", set_C},
    {"D", set_D}, {"E", set_E}, {"H", set_H}, {"L", set_L},
    {"I", set_I}, {"R", set_R},
    {"AF", set_AF}, {"BC", set_BC}, {"DE", set_DE}, {"HL", set_HL},
    {"IX", set_IX}, {"IY", set_IY}, {"SP", set_SP}, {"PC", set_PC},
    {"IM", set_IM}, {"IFF1", set_IFF1}, {"IFF2", set_IFF2},
    {"A'", set_A2}, {"F'", set_F2}, {"B'", set_B2}, {"C'", set_C2},
    {"D'", set_D2}, {"E'", set_E2}, {"H'", set_H2}, {"L'", set_L2},
    {"AF'", set_AF2}, {"BC'", set_BC2}, {"DE'", set_DE2}, {"HL'", set_HL2},
    {NULL, NULL}
};

static int reg_name_eq(const char *a, const char *b) {
    while (*a && *b) {
        int ca = toupper((unsigned char)*a);
        int cb = toupper((unsigned char)*b);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

/*   X           — show all registers
 *   X reg val   — set reg to val (hex), then show all
 * Register names are case-insensitive; shadow set uses apostrophe
 * (A', F', ..., HL'). IM accepts 0..2; IFF1/IFF2 accept 0..1. */
static void cmd_regs(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) { show_regs(); return; }

    /* Parse register name token (up to next whitespace). */
    char name[8];
    size_t nlen = 0;
    while (*p && *p != ' ' && *p != '\t') {
        if (nlen + 1 >= sizeof name) { mon_puts("?\r\n"); return; }
        name[nlen++] = *p++;
    }
    name[nlen] = 0;

    int (*setter)(uint16_t) = NULL;
    for (int i = 0; REG_TABLE[i].name; i++) {
        if (reg_name_eq(name, REG_TABLE[i].name)) { setter = REG_TABLE[i].setter; break; }
    }
    if (!setter) { mon_puts("?\r\n"); return; }

    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) { mon_puts("?\r\n"); return; }

    uint16_t val;
    const char *after = parse_hex_prefix(p, &val);
    if (!after) { mon_puts("?\r\n"); return; }
    while (*after == ' ' || *after == '\t') after++;
    if (*after != 0) { mon_puts("?\r\n"); return; }

    if (!setter(val)) { mon_puts("? value\r\n"); return; }
    trace_printf("MON: REGISTER %s=%04X", name, val);
    show_regs();
}

/* disasm_line and parse_byte are defined further down; forward-declared
 * here so N's interactive step can use them. */
static int disasm_line(uint16_t addr);
static int parse_byte(const char *p, uint8_t *out, const char **after);

/* Print the "address + bytes + mnemonic" prefix used by N's interactive
 * single-step. No trailing newline — N writes this before waiting for
 * SPACE, so the cursor sits at the end of the line. When the user
 * presses SPACE the post-step register suffix is appended on the same
 * line, then \r\n closes it and a fresh prefix is printed for the
 * next instruction. Width = exactly 31 chars, matching T's prefix
 * (4 addr + 2 space + 11 bytes + 2 space + 12 mnemonic) so a step's
 * "before-and-after" reads as one continuous line. */
static void print_nstep_prefix(uint16_t addr) {
    char mnemonic[48], bytes[16];
    int len = disasm_one_personality(addr, mnemonic, sizeof mnemonic);
    int off = 0;
    for (int j = 0; j < len; j++) {
        off += snprintf(bytes + off, sizeof bytes - off, "%s%02X",
                        j > 0 ? " " : "",
                        (unsigned)mem_read((uint16_t)(addr + j)));
    }
    mon_printf("%04X  %-11s  %-12s",
               (unsigned)addr, bytes, mnemonic);
}

/* Print "  PC=... HL=...[\r\n]" — the register snapshot used by both
 * T (after stepping) and N (after SPACE). Caller has already printed
 * the 31-char prefix portion. The two leading spaces here align the
 * register block at column 33 across all variants. */
static void print_step_suffix(int halted) {
    char flags[9];
    decode_flags(cpu.f, flags);
    uint16_t bc = (uint16_t)((cpu.b << 8) | cpu.c);
    uint16_t de = (uint16_t)((cpu.d << 8) | cpu.e);
    uint16_t hl = (uint16_t)((cpu.h << 8) | cpu.l);
    mon_printf("  PC=%04X SP=%04X A=%02X F=%02X(%s) "
               "BC=%04X DE=%04X HL=%04X%s\r\n",
        (unsigned)cpu.pc, cpu.sp, cpu.a, cpu.f, flags,
        bc, de, hl,
        halted ? " [HALTED]" : "");
}

/* Interactive single-step. Flow:
 *   1. Print the prefix line for the instruction at current PC (no
 *      \r\n — sits open at end of line waiting for SPACE).
 *   2. SPACE: run the instruction, append the post-step register
 *      suffix to that same line + \r\n, then print a new prefix for
 *      the next instruction.
 *   3. K: closes the prefix line, prompts for switches, reprints
 *      the prefix.
 *   4. ESC / shutdown: closes the prefix line and returns.
 *
 * Same ~91-column width as T — needs a 132-col window.
 *
 *   N          start stepping from current PC
 *   N xxxx     set PC=xxxx, then start stepping (also clears HALT) */
static void cmd_nstep(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) {
        uint16_t addr;
        const char *after = parse_hex_prefix(p, &addr);
        if (!after) { mon_puts("?\r\n"); return; }
        while (*after == ' ' || *after == '\t') after++;
        if (*after != 0) { mon_puts("?\r\n"); return; }
        cpu.pc = addr;
        cpu.halted = 0;  /* same convention as G xxxx */
    }

    if (cpu.halted) {
        mon_puts("CPU halted - use R or G xxxx first\r\n");
        return;
    }

    mon_puts("Single-step: SPACE = next, K = set switches, ESC = exit\r\n");
    /* Initial register snapshot — these are the values going INTO the
     * first instruction, mirroring the "registers shown on line N are
     * the inputs to instruction on line N+1" arrangement that holds
     * for every subsequent step. The "<Current Registers>" label is
     * left-padded to 31 chars so the register block aligns with the
     * post-step lines below it. */
    mon_printf("%-31s", "<Current Registers>");
    print_step_suffix(0);
    print_nstep_prefix(cpu.pc);   /* opens the first prefix line */

    for (;;) {
        /* Wait for SPACE, K, or ESC. Ignore everything else. Multi-byte
         * escape sequences (arrow keys) start with 0x1B followed by
         * more bytes already queued; peek and drain so a stray arrow
         * doesn't exit the mode. */
        uint8_t c;
        for (;;) {
            c = tty_rx();
            if (c == 0) {                               /* shutdown */
                mon_puts("\r\n");                       /* close open prefix */
                return;
            }
            if (c == 0x1B) {
                if (tty_rx_ready()) {
                    while (tty_rx_ready()) (void)tty_rx();
                    continue;
                }
                mon_puts("\r\n");                       /* close open prefix */
                return;                                 /* bare ESC */
            }
            if (c == ' ') break;
            if (c == 'K' || c == 'k') {
                /* Inline switch-set without leaving step mode. The
                 * \r\n at the start of "switches (hex):" closes the
                 * currently-open prefix line. After K input we reprint
                 * the prefix so the user is back in the wait state. */
                char sline[8];
                mon_puts("\r\nswitches (hex): ");
                size_t n2 = mon_readline(sline, sizeof sline);
                if (n2 > 0) {
                    const char *q = sline;
                    uint8_t val;
                    const char *after;
                    while (*q == ' ' || *q == '\t') q++;
                    if (parse_byte(q, &val, &after)) {
                        while (*after == ' ' || *after == '\t') after++;
                        if (*after == 0) {
                            io_set_switches(val);
                            trace_printf("MON: NEXT/KEY switches=%02X", val);
                        } else mon_puts("?\r\n");
                    } else mon_puts("?\r\n");
                }
                print_nstep_prefix(cpu.pc);             /* reopen prefix */
                continue;
            }
        }

        /* SPACE → run the previewed instruction and append the
         * post-step register snapshot to its prefix line. The
         * registers shown on this line are the state going INTO the
         * next instruction (which we preview on the line below). */
        cpu_step();
        print_step_suffix(cpu.halted);

        if (cpu.halted) return;

        /* Open the next prefix line for the upcoming instruction. */
        print_nstep_prefix(cpu.pc);
    }
}

/* MON> IRQ [nn] — raise a maskable interrupt at the next instruction
 * boundary. Optional data byte (hex, default FF) is meaningful only
 * for IM 0 / IM 2; ignored in IM 1. Useful for testing interrupt
 * handlers and "pause from outside" debugger flows. The CPU defers
 * acceptance until IFF1 is set, so an IRQ raised under DI sits
 * pending until the next EI. */
static void cmd_irq(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    uint8_t data = 0xFF;
    if (*p) {
        const char *after;
        if (!parse_byte(p, &data, &after)) { mon_puts("?\r\n"); return; }
        while (*after == ' ' || *after == '\t') after++;
        if (*after) { mon_puts("?\r\n"); return; }
    }
    cpu_irq(data);
    mon_printf("IRQ raised (data=%02X, im=%d, iff1=%d)\r\n",
               (unsigned)data, cpu.im, cpu.iff1);
    trace_printf("MON: IRQ data=%02X im=%d iff1=%d", data, cpu.im, cpu.iff1);
}

/* MON> NMI — raise a non-maskable interrupt at the next instruction
 * boundary. Bypasses IFF1, vectors to 0x0066, wakes from HALT. The
 * canonical "external pause" trigger for an NMI-driven debugger. */
static void cmd_nmi_raise(void) {
    cpu_nmi();
    mon_puts("NMI raised\r\n");
    trace_printf("MON: NMI");
}

/* MON> MODE [Z80 | 8080 [NOP|TRAP]] — show or set the CPU personality.
 *
 *   M               show current
 *   M Z80           Z80 mode (full Zilog set, default)
 *   M 8080          8080 mode, NOP-and-advance on Z80-only opcodes
 *   M 8080 NOP      same as above (explicit)
 *   M 8080 TRAP     8080 mode, halt on Z80-only opcodes with reason
 *
 * Affects: instruction execution (12 Z80-only opcodes), the
 * disassembler (Intel mnemonics in 8080 mode), and the register
 * display (drops IX/IY/shadow/I/R/IM/IFF in 8080 mode, swaps Z80
 * flag letter pattern for SZ0A0P1C). Survives R / G / etc.; the
 * CPU CNF key sets the boot default. */
static void cmd_mode(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) {
        if (cpu_personality == PERS_Z80) {
            mon_puts("CPU: Z80\r\n");
        } else {
            mon_printf("CPU: 8080 %s\r\n",
                       cpu_trap_mode == TRAP_TRAP ? "TRAP" : "NOP");
        }
        return;
    }
    /* First token: Z80 or 8080. */
    char tok[16];
    int i = 0;
    while (*p && *p != ' ' && *p != '\t' && i + 1 < (int)sizeof tok) {
        tok[i++] = (char)toupper((unsigned char)*p++);
    }
    tok[i] = 0;
    if (strcmp(tok, "Z80") == 0) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p) { mon_puts("?\r\n"); return; }
        cpu_personality = PERS_Z80;
        mon_puts("CPU: Z80\r\n");
        trace_printf("MON: MODE Z80");
        return;
    }
    if (strcmp(tok, "8080") == 0) {
        trap_mode_t newt = TRAP_NOP;
        while (*p == ' ' || *p == '\t') p++;
        if (*p) {
            i = 0;
            while (*p && *p != ' ' && *p != '\t' && i + 1 < (int)sizeof tok) {
                tok[i++] = (char)toupper((unsigned char)*p++);
            }
            tok[i] = 0;
            if      (strcmp(tok, "NOP")  == 0) newt = TRAP_NOP;
            else if (strcmp(tok, "TRAP") == 0) newt = TRAP_TRAP;
            else { mon_puts("?\r\n"); return; }
            while (*p == ' ' || *p == '\t') p++;
            if (*p) { mon_puts("?\r\n"); return; }
        }
        cpu_personality = PERS_8080;
        cpu_trap_mode   = newt;
        mon_printf("CPU: 8080 %s\r\n", newt == TRAP_TRAP ? "TRAP" : "NOP");
        trace_printf("MON: MODE 8080 %s", newt == TRAP_TRAP ? "TRAP" : "NOP");
        return;
    }
    mon_puts("?\r\n");
}

/* Single-step one or more instructions. Two forms:
 *   T           — step one instruction
 *   T +nn       — step nn (decimal) instructions
 * (Bare "T nn" without "+" is rejected as a typo to keep the syntax
 * uniform with E +nn and U +nn — addresses are hex, counts after "+"
 * are decimal.) Each step prints one line: pre-step address + opcode
 * bytes + mnemonic + post-step register snapshot. ~91 columns per
 * line — needs a 132-wide CMD window. Stops early on HALT. */
static void cmd_step(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    panel_wake();       /* STEP turns a powered-off panel back on, no reset */

    uint32_t n = 1;
    if (*p == '+') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) { mon_puts("?\r\n"); return; }
        uint16_t v;
        const char *after;
        if (!parse_decimal_count(p, &v, &after)) {
            mon_puts("?\r\n"); return;
        }
        while (*after == ' ' || *after == '\t') after++;
        if (*after != 0) { mon_puts("?\r\n"); return; }
        n = v;
    } else if (*p != 0) {
        /* Bare "T 10" (no +) used to step 10h=16 instructions. Now
         * rejected — the user wants count parsing consistent across
         * E, U, and T, so always require "+nn". */
        mon_puts("?\r\n"); return;
    }

    for (uint32_t i = 0; i < n; i++) {
        /* Reuse N's prefix helper — same 31-char width — then append
         * the register suffix. T runs without user interaction, so
         * the prefix and suffix both appear in one shot per step. */
        print_nstep_prefix(cpu.pc);
        cpu_step();
        print_step_suffix(cpu.halted);

        if (cpu.halted) break;
    }
}

/* Parse a byte value (1-2 hex digits). Skips leading whitespace internally;
 * *after is left pointing past the digits. Returns 1 on success, 0 on
 * failure (bad digits, value > FF, or more than two digits). */
static int parse_byte(const char *p, uint8_t *out, const char **after) {
    while (*p == ' ' || *p == '\t') p++;
    const char *tok = p;
    uint16_t v;
    const char *end = parse_hex_prefix(p, &v);
    if (!end) return 0;
    if (v > 0xFF || (end - tok) > 2) return 0;
    *out = (uint8_t)v;
    *after = end;
    return 1;
}

/* Fill ssss..eeee inclusive with byte vv. */
static void cmd_fill(const char *p) {
    uint16_t start, end;
    uint8_t val;
    const char *q;

    while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &start);
    if (!q) { mon_puts("?\r\n"); return; }
    p = q; while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &end);
    if (!q) { mon_puts("?\r\n"); return; }
    p = q; while (*p == ' ' || *p == '\t') p++;
    if (!parse_byte(p, &val, &q)) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;
    if (*q != 0) { mon_puts("?\r\n"); return; }
    if (end < start) { mon_puts("?\r\n"); return; }

    int skipped = 0;
    for (uint32_t a = start; a <= end; a++) {
        if (!mem_write((uint16_t)a, val)) skipped++;
    }
    uint32_t count = (uint32_t)end - (uint32_t)start + 1;
    mon_printf("Filled %04X-%04X, %u byte%s",
        (unsigned)start, (unsigned)end, (unsigned)count, count == 1 ? "" : "s");
    if (skipped > 0) mon_printf(", %d protected", skipped);
    mon_puts("\r\n");
    trace_printf("MON: FILL %04X..%04X=%02X skipped=%d",
        start, end, val, skipped);
}

/* Copy ssss..eeee to dddd. memmove-style: reverses direction when the
 * destination overlaps the source's tail, so self-overlap is safe. */
static void cmd_copy(const char *p) {
    uint16_t s, e, d;
    const char *q;

    while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &s); if (!q) { mon_puts("?\r\n"); return; }
    p = q; while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &e); if (!q) { mon_puts("?\r\n"); return; }
    p = q; while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &d); if (!q) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;
    if (*q != 0) { mon_puts("?\r\n"); return; }
    if (e < s) { mon_puts("?\r\n"); return; }

    uint32_t len = (uint32_t)e - (uint32_t)s + 1;
    if ((uint32_t)d + len - 1 > 0xFFFF) { mon_puts("? overflow\r\n"); return; }

    int skipped = 0;
    if (d > s && d <= e) {
        for (uint32_t i = len; i > 0; i--) {
            uint16_t sa = (uint16_t)(s + i - 1);
            uint16_t da = (uint16_t)(d + i - 1);
            if (!mem_write(da, mem_read(sa))) skipped++;
        }
    } else {
        for (uint32_t i = 0; i < len; i++) {
            uint16_t sa = (uint16_t)(s + i);
            uint16_t da = (uint16_t)(d + i);
            if (!mem_write(da, mem_read(sa))) skipped++;
        }
    }
    mon_printf("Copied %04X-%04X to %04X-%04X, %u byte%s",
        (unsigned)s, (unsigned)e, (unsigned)d,
        (unsigned)(d + len - 1), (unsigned)len, len == 1 ? "" : "s");
    if (skipped > 0) mon_printf(", %d protected", skipped);
    mon_puts("\r\n");
    trace_printf("MON: COPY %04X..%04X -> %04X skipped=%d",
        s, e, d, skipped);
}

/* Search ssss..eeee for a byte pattern. Prints matching start addresses
 * (8 per line) followed by a count. A match is the first byte of a
 * pattern that fits entirely within the range. */
static void cmd_search(const char *p) {
    uint16_t start, end;
    const char *q;

    while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &start); if (!q) { mon_puts("?\r\n"); return; }
    p = q; while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &end);   if (!q) { mon_puts("?\r\n"); return; }
    p = q;

    uint8_t pat[128];
    int pn = 0;
    for (;;) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) break;
        uint8_t b;
        if (!parse_byte(p, &b, &q)) { mon_puts("?\r\n"); return; }
        if (pn >= (int)sizeof pat) { mon_puts("? too many\r\n"); return; }
        pat[pn++] = b;
        p = q;
    }
    if (pn == 0) { mon_puts("?\r\n"); return; }
    if (end < start) { mon_puts("?\r\n"); return; }
    if ((uint32_t)(end - start + 1) < (uint32_t)pn) {
        mon_puts("not found\r\n");
        return;
    }

    int found = 0, per_line = 0;
    uint32_t last = (uint32_t)end - (uint32_t)pn + 1;
    for (uint32_t a = start; a <= last; a++) {
        int ok = 1;
        for (int i = 0; i < pn; i++) {
            if (mem_read((uint16_t)(a + i)) != pat[i]) { ok = 0; break; }
        }
        if (!ok) continue;
        mon_printf("%04X%s", (unsigned)a, (per_line == 7) ? "\r\n" : " ");
        per_line = (per_line == 7) ? 0 : per_line + 1;
        found++;
    }
    if (per_line > 0) mon_puts("\r\n");
    if (found == 0) mon_puts("not found\r\n");
    else mon_printf("%d match%s\r\n", found, found == 1 ? "" : "es");
}

/* Write ssss..eeee to an Intel HEX file. Uses 16-byte type-00 records
 * and a final type-01 EOF record. fopen with "w" so \n becomes \r\n on
 * Windows; the resulting file is standard DOS-style hex. */
static void cmd_write_hex(const char *p) {
    uint16_t start, end;
    const char *q;

    while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &start); if (!q) { mon_puts("?\r\n"); return; }
    p = q; while (*p == ' ' || *p == '\t') p++;
    q = parse_hex_prefix(p, &end);   if (!q) { mon_puts("?\r\n"); return; }
    p = q; while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) { mon_puts("?\r\n"); return; }
    if (end < start) { mon_puts("?\r\n"); return; }

    const char *fname = p;
    FILE *f = fopen(fname, "w");
    if (!f) { mon_puts("? cannot open file\r\n"); return; }

    uint32_t a = start;
    while (a <= end) {
        uint32_t left = end - a + 1;
        int count = left > 16 ? 16 : (int)left;
        int sum = count + ((int)(a >> 8) & 0xFF) + ((int)a & 0xFF) + 0;
        fprintf(f, ":%02X%04X00", count, (unsigned)a);
        for (int i = 0; i < count; i++) {
            uint8_t b = mem_read((uint16_t)(a + i));
            fprintf(f, "%02X", b);
            sum += b;
        }
        int cksum = (-sum) & 0xFF;
        fprintf(f, "%02X\n", cksum);
        a += (uint32_t)count;
    }
    fprintf(f, ":00000001FF\n");
    int err = ferror(f);
    fclose(f);
    if (err) { mon_puts("? write error\r\n"); return; }

    uint32_t total = (uint32_t)end - (uint32_t)start + 1;
    mon_printf("Wrote %04X-%04X (%u bytes) to %s\r\n",
        (unsigned)start, (unsigned)end, (unsigned)total, fname);
    trace_printf("MON: WRITE %04X..%04X -> %s", start, end, fname);
}

/* Print one line: "AAAA  BB BB BB BB  MNEMONIC". Returns instruction
 * length so the caller can advance through a range. */
static int disasm_line(uint16_t addr) {
    char mnemonic[48];
    int n = disasm_one_personality(addr, mnemonic, sizeof mnemonic);
    char bytes[16];
    int off = 0;
    for (int i = 0; i < n; i++) {
        off += snprintf(bytes + off, sizeof bytes - off, "%s%02X",
                        i > 0 ? " " : "",
                        (unsigned)mem_read((uint16_t)(addr + i)));
    }
    mon_printf("%04X  %-11s  %s\r\n", (unsigned)addr, bytes, mnemonic);
    return n;
}

/* Five syntactic forms — default address is always cpu.pc (no
 * persistent cursor across calls; the user uses T/N to step the PC,
 * U to look at code, and the two compose naturally). Addresses are
 * hex; the count after "+" is DECIMAL (1..65535):
 *   U            — disassemble one instruction at cpu.pc
 *   U xxxx       — disassemble one instruction at xxxx
 *   U +nn        — disassemble nn (decimal) instructions starting at cpu.pc
 *   U xxxx +nn   — disassemble nn (decimal) instructions starting at xxxx
 *   U ssss eeee  — disassemble every instruction whose start is in
 *                  ssss..eeee; the last may extend past eeee. */
static void cmd_unasm(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    uint16_t addr = cpu.pc;     /* default — always the current PC */
    if (*p != '+' && *p != 0) {
        uint16_t a;
        const char *after = parse_hex_prefix(p, &a);
        if (!after) { mon_puts("?\r\n"); return; }
        addr = a;
        p = after;
        while (*p == ' ' || *p == '\t') p++;
    }

    uint32_t pos = addr;

    if (*p == 0) {
        disasm_line((uint16_t)pos);
        return;
    }

    if (*p == '+') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) { mon_puts("?\r\n"); return; }
        uint16_t count;
        const char *after;
        /* Decimal count after "+", same as E. */
        if (!parse_decimal_count(p, &count, &after)) {
            mon_puts("?\r\n"); return;
        }
        while (*after == ' ' || *after == '\t') after++;
        if (*after != 0) { mon_puts("?\r\n"); return; }
        for (uint16_t i = 0; i < count; i++) {
            if (pos > 0xFFFF) break;
            pos += disasm_line((uint16_t)pos);
        }
        return;
    }

    /* Range form: addr was just set to ssss above; now parse eeee. */
    uint16_t end;
    const char *after = parse_hex_prefix(p, &end);
    if (!after) { mon_puts("?\r\n"); return; }
    while (*after == ' ' || *after == '\t') after++;
    if (*after != 0) { mon_puts("?\r\n"); return; }
    if (end < addr) { mon_puts("?\r\n"); return; }

    while (pos <= (uint32_t)end) {
        pos += disasm_line((uint16_t)pos);
        if (pos > 0xFFFF) break;
    }
}

/* Render the 8-bit value as the LED/switch visual: ■ for set bits
 * (in ANSI red), · for unset. Uses CP437 0xFE and 0xF9 characters so
 * it works without UTF-8 console support. Caller prints the
 * surrounding label and hex. */
static void render_bits(uint8_t v) {
    for (int b = 7; b >= 0; b--) {
        if ((v >> b) & 1) mon_puts("\033[31m\xFE");
        else              mon_puts("\033[0m\xF9");
    }
    mon_puts("\033[0m");
}

/* CP-A DATA switches (input port FF).
 *   K          show current switch state
 *   K vv       set switches to vv (0..FF) */
static void cmd_switches(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) {
        uint8_t v = io_get_switches();
        mon_puts("switches ");
        render_bits(v);
        mon_printf(" (%02X)\r\n", v);
        return;
    }
    uint8_t val;
    const char *after;
    if (!parse_byte(p, &val, &after)) { mon_puts("?\r\n"); return; }
    while (*after == ' ' || *after == '\t') after++;
    if (*after != 0) { mon_puts("?\r\n"); return; }
    io_set_switches(val);
    trace_printf("MON: KEY switches=%02X", val);
}

/* Input a byte from an I/O port and display it. Reads are real — they
 * go through the card and may have side effects (e.g. consuming a TTY
 * byte). Goes through s100_port_in directly rather than io_in so that
 * monitor inspection does not fire BPIO watches. */
static void cmd_port_in(const char *p) {
    uint8_t port;
    const char *q;
    if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;
    if (*q != 0) { mon_puts("?\r\n"); return; }
    uint8_t v = s100_port_in(port);
    mon_printf("port %02X -> %02X\r\n", (unsigned)port, (unsigned)v);
    trace_printf("MON: INP %02X = %02X", port, v);
}

/* Output a byte to an I/O port. Bypasses BPIO for the same reason as
 * cmd_port_in. */
static void cmd_port_out(const char *p) {
    uint8_t port, val;
    const char *q;
    if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
    if (!parse_byte(q, &val,  &q)) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;
    if (*q != 0) { mon_puts("?\r\n"); return; }
    s100_port_out(port, val);
    mon_printf("port %02X <- %02X\r\n", (unsigned)port, (unsigned)val);
    trace_printf("MON: OUTP %02X = %02X", port, val);
}

/* Render one direction's per-port last-value grid. The log lives in
 * s100.c; each cell is fetched via the supplied accessor (uint16:
 * bit 8 = touched, bits 0..7 = last value). Layout — total 70 cols,
 * fits any 80-col terminal:
 *
 *   =============================== Reads ================================
 *        00  01  02  03  04  05  06  07  -  08  09  0A  0B  0C  0D  0E  0F
 *   00:  --  --  0D  01  --  --  --  --  -  --  --  --  --  --  --  --  --
 *   ...
 *   F0:  --  --  --  --  --  --  F4  --  -  --  --  --  --  --  --  --  --
 *
 * Each cell is 2 chars: hex value if touched, "--" if not. The mid-row
 * dash splits 0..7 from 8..F to keep the eye anchored. */
static void render_port_grid(const char *dir, uint16_t (*get)(uint8_t)) {
    /* Banner: 70 chars total, "==..== <dir> ==..==". */
    int dlen = (int)strlen(dir);
    int eq_total = 70 - dlen - 2;          /* 2 spaces flanking dir */
    if (eq_total < 2) eq_total = 2;
    int eq_left  = eq_total / 2;
    int eq_right = eq_total - eq_left;
    for (int i = 0; i < eq_left;  i++) mon_tx('=');
    mon_printf(" %s ", dir);
    for (int i = 0; i < eq_right; i++) mon_tx('=');
    mon_puts("\r\n");

    /* Column header: "   " + 8x"  XX" + "  -" + 8x"  XX". */
    mon_puts("   ");
    for (int c = 0; c < 16; c++) {
        if (c == 8) mon_puts("  -");
        mon_printf("  %02X", c);
    }
    mon_puts("\r\n");

    /* 16 rows. */
    for (int r = 0; r < 16; r++) {
        mon_printf("%X0:", r);
        for (int c = 0; c < 16; c++) {
            if (c == 8) mon_puts("  -");
            uint16_t v = get((uint8_t)((r << 4) | c));
            if (v & 0x100) mon_printf("  %02X", v & 0xFF);
            else           mon_puts("  --");
        }
        mon_puts("\r\n");
    }
}

/* PORTS [R | W | C]
 *
 *   PORTS         — both grids stacked, reads then writes
 *   PORTS R       — reads grid only
 *   PORTS W       — writes grid only
 *   PORTS C       — clear the log, no grid
 *
 * The log survives system RESET; only PORTS C zeroes it. The typical
 * workflow is: PORTS C → G xxxx (let program run, halt or break) →
 * PORTS R / PORTS W to see what ports it touched and with what value. */
static void cmd_ports(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    if (*p == 0) {
        render_port_grid("Reads",  s100_port_last_read);
        mon_puts("\r\n");
        render_port_grid("Writes", s100_port_last_write);
        return;
    }

    char sub = (char)toupper((unsigned char)*p);
    const char *q = p + 1;
    while (*q == ' ' || *q == '\t') q++;
    if (*q != 0) { mon_puts("?\r\n"); return; }

    switch (sub) {
    case 'R': render_port_grid("Reads",  s100_port_last_read);  break;
    case 'W': render_port_grid("Writes", s100_port_last_write); break;
    case 'C':
        s100_port_log_clear();
        mon_puts("port log cleared\r\n");
        trace_printf("MON: PORTS C");
        break;
    default:  mon_puts("?\r\n"); break;
    }
}

/* LOGIO pp fname | LOGIO CLOSE [pp] | LOGIO
 *
 * Bare LOGIO          — list every active (port → file).
 * LOGIO pp fname      — open fname (truncating) and log every byte the
 *                       CPU OUTs to port pp, one "%02X\n" per write.
 *                       fflush per write — slow but durable. Adds a
 *                       slot; re-using pp replaces that slot's file.
 * LOGIO CLOSE         — close every slot.
 * LOGIO CLOSE pp      — close just port pp's slot.
 *
 * Up to LOGIO_MAX ports can be logged simultaneously. The hook is in
 * io_out, so MCP/monitor port pokes do NOT show up — only real CPU I/O.
 */
static void cmd_logio(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    /* Bare LOGIO — list all active slots. */
    if (*p == 0) {
        int any = 0;
        for (int i = 0; i < LOGIO_MAX; i++) {
            uint8_t port;
            const char *path;
            if (io_logio_get(i, &port, &path)) {
                mon_printf("LOGIO: port %02X -> %s\r\n",
                           (unsigned)port, path);
                any = 1;
            }
        }
        if (!any) mon_puts("LOGIO: not active\r\n");
        return;
    }

    /* LOGIO CLOSE [pp] — case-insensitive. Checked before parse_byte
     * because 'C' is a hex digit and would otherwise be eaten as a
     * port number. */
    if ((p[0] | 0x20) == 'c' && (p[1] | 0x20) == 'l' &&
        (p[2] | 0x20) == 'o' && (p[3] | 0x20) == 's' &&
        (p[4] | 0x20) == 'e') {
        const char *q = p + 5;
        while (*q == ' ' || *q == '\t') q++;

        /* LOGIO CLOSE — close all. */
        if (*q == 0) {
            if (io_logio_get(0, NULL, NULL)) {
                io_logio_close_all();
                mon_puts("LOGIO closed\r\n");
                trace_printf("MON: LOGIO CLOSE");
            } else {
                mon_puts("LOGIO: not active\r\n");
            }
            return;
        }

        /* LOGIO CLOSE pp — close one slot. */
        uint8_t port;
        const char *r;
        if (parse_byte(q, &port, &r)) {
            while (*r == ' ' || *r == '\t') r++;
            if (*r == 0) {
                if (io_logio_close_port(port)) {
                    mon_printf("LOGIO: port %02X closed\r\n", (unsigned)port);
                    trace_printf("MON: LOGIO CLOSE %02X", (unsigned)port);
                } else {
                    mon_printf("LOGIO: port %02X not active\r\n", (unsigned)port);
                }
                return;
            }
        }
        /* Fell through — malformed. */
        mon_puts("?\r\n");
        return;
    }

    /* LOGIO pp fname */
    uint8_t port;
    const char *q;
    if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;
    if (*q == 0) { mon_puts("? need filename\r\n"); return; }

    /* Take everything after the port as the filename, trimming trailing
     * whitespace. No quoting, no escapes — paths with spaces are taken
     * literally up to EOL. */
    size_t len = strlen(q);
    while (len > 0 && (q[len-1] == ' ' || q[len-1] == '\t')) len--;
    char fname[128];
    if (len >= sizeof fname) { mon_puts("? path too long\r\n"); return; }
    memcpy(fname, q, len);
    fname[len] = 0;

    int rc = io_logio_open(port, fname);
    if (rc == -2) {
        mon_printf("? all %d LOGIO slots in use; close one first\r\n", LOGIO_MAX);
        return;
    }
    if (rc != 0) {
        mon_printf("? cannot open %s\r\n", fname);
        return;
    }
    mon_printf("LOGIO: port %02X -> %s\r\n", (unsigned)port, fname);
    trace_printf("MON: LOGIO %02X %s", (unsigned)port, fname);
}

/* List one slot's BPIO state. Called per port for which the slot is
 * active — silent when the slot is OFF. */
static void bpio_list_slot(uint8_t port, uint8_t dir) {
    uint8_t mode = bpio_mode(port, dir);
    if (mode == BPIO_OFF) return;
    char dch = (dir == BPIO_DIR_R) ? 'R' : 'W';
    if (mode == BPIO_ANY) {
        mon_printf("  %c %02X  any\r\n", dch, (unsigned)port);
        return;
    }
    uint8_t vals[256];
    int n = bpio_values(port, dir, vals, 256);
    mon_printf("  %c %02X ", dch, (unsigned)port);
    for (int i = 0; i < n; i++) {
        mon_printf(" %02X", (unsigned)vals[i]);
    }
    mon_puts("\r\n");
}

/* List all BPIO slots in one direction (BPIO_DIR_R / BPIO_DIR_W) or
 * both (BPIO_DIR_ALL). Empty means "no watches" — say so. */
static void bpio_list(int dir) {
    int dlo = (dir == BPIO_DIR_ALL) ? 0 : dir;
    int dhi = (dir == BPIO_DIR_ALL) ? 1 : dir;
    int found = 0;
    for (int d = dlo; d <= dhi; d++) {
        for (int p = 0; p < 256; p++) {
            if (bpio_mode((uint8_t)p, (uint8_t)d) != BPIO_OFF) {
                if (!found) mon_puts("BPIO watches:\r\n");
                bpio_list_slot((uint8_t)p, (uint8_t)d);
                found = 1;
            }
        }
    }
    if (!found) mon_puts("no BPIO watches\r\n");
}

/* Per-port I/O breakpoints with optional value-set filter.
 *   BPIO                       list everything
 *   BPIO R | W                 list one direction
 *   BPIO -                     clear everything
 *   BPIO R - | W -             clear one direction
 *   BPIO -pp                   clear both directions on port pp
 *   BPIO R -pp | W -pp         clear one direction on port pp
 *   BPIO R pp | W pp           any-value watch on port pp
 *   BPIO R pp v1 [v2..v16]     value-set watch (max 16 values)
 *   BPIO W pp v1 [v2..v16]     same, writes
 *
 * On match, the CPU drops to MON> at the next instruction boundary
 * with a banner identifying the triggering port and value. */
static void cmd_bpio(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    /* Bare BPIO: list both directions. */
    if (*p == 0) { bpio_list(BPIO_DIR_ALL); return; }

    /* Direction-less clear forms: BPIO -, BPIO -pp. */
    if (*p == '-') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) {
            int n = bpio_clear_dir(BPIO_DIR_ALL);
            mon_printf("BPIO cleared (%d slot%s)\r\n",
                       n, n == 1 ? "" : "s");
            trace_printf("MON: BPIO clear all (%d)", n);
            return;
        }
        uint8_t port;
        const char *q;
        if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
        while (*q == ' ' || *q == '\t') q++;
        if (*q != 0) { mon_puts("?\r\n"); return; }
        int n = bpio_clear_port(port, BPIO_DIR_ALL);
        mon_printf("BPIO cleared port %02X (%d slot%s)\r\n",
                   (unsigned)port, n, n == 1 ? "" : "s");
        trace_printf("MON: BPIO clear port %02X (%d)", (unsigned)port, n);
        return;
    }

    /* All other forms require an R/W direction. */
    char dirch = (char)toupper((unsigned char)*p);
    int dir;
    if      (dirch == 'R') dir = BPIO_DIR_R;
    else if (dirch == 'W') dir = BPIO_DIR_W;
    else { mon_puts("?\r\n"); return; }
    p++;
    while (*p == ' ' || *p == '\t') p++;

    /* List one direction: BPIO R / BPIO W (also accepts trailing `?`
     * for users who think of it as a query form). */
    if (*p == 0 || *p == '?') {
        if (*p == '?') p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != 0) { mon_puts("?\r\n"); return; }
        bpio_list(dir);
        return;
    }

    /* Clear forms: BPIO {R|W} -, BPIO {R|W} -pp. */
    if (*p == '-') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) {
            int n = bpio_clear_dir(dir);
            mon_printf("BPIO %c cleared (%d slot%s)\r\n",
                       dirch, n, n == 1 ? "" : "s");
            trace_printf("MON: BPIO clear %c (%d)", dirch, n);
            return;
        }
        uint8_t port;
        const char *q;
        if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
        while (*q == ' ' || *q == '\t') q++;
        if (*q != 0) { mon_puts("?\r\n"); return; }
        int n = bpio_clear_port(port, dir);
        if (n == 0) { mon_puts("? no watch\r\n"); return; }
        mon_printf("BPIO %c %02X cleared\r\n", dirch, (unsigned)port);
        trace_printf("MON: BPIO clear %c %02X", dirch, (unsigned)port);
        return;
    }

    /* Set form: BPIO {R|W} pp [v1..v16]. */
    uint8_t port;
    const char *q;
    if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;

    uint8_t values[BPIO_MAX_VALUES] = { 0 };
    int nvalues = 0;
    while (*q != 0) {
        if (nvalues >= BPIO_MAX_VALUES) {
            mon_printf("? too many values (max %d)\r\n", BPIO_MAX_VALUES);
            return;
        }
        uint8_t v;
        if (!parse_byte(q, &v, &q)) { mon_puts("?\r\n"); return; }
        values[nvalues++] = v;
        while (*q == ' ' || *q == '\t') q++;
    }

    uint8_t mode = (nvalues == 0) ? BPIO_ANY : BPIO_SET;
    if (bpio_set(port, (uint8_t)dir, mode, values, nvalues) != 0) {
        mon_puts("?\r\n");
        return;
    }
    if (mode == BPIO_ANY) {
        mon_printf("BPIO %c %02X any\r\n", dirch, (unsigned)port);
        trace_printf("MON: BPIO %c %02X any", dirch, (unsigned)port);
    } else {
        mon_printf("BPIO %c %02X (%d value%s)\r\n",
                   dirch, (unsigned)port, nvalues, nvalues == 1 ? "" : "s");
        trace_printf("MON: BPIO %c %02X set (%d)",
                     dirch, (unsigned)port, nvalues);
    }
}

/* Write-protect 1K blocks, mirroring the IMSAI CP-A's PROTECT switch.
 *   P           list protected blocks
 *   P xxxx      protect the 1K block containing xxxx
 *   P -xxxx     unprotect
 *   P -         unprotect all
 * Protection is enforced by mem_write alongside ROM marks. RESET does
 * NOT clear protect bits — a real CP-A holds them across reset too. */
static void cmd_protect(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    if (*p == 0) {
        int found = 0;
        for (uint32_t b = 0; b < 0x10000u; b += 0x400) {
            if (!mem_prot_1k_is_set((uint16_t)b)) continue;
            if (found == 0) mon_puts("protected blocks:\r\n");
            mon_printf("  %04X-%04X\r\n",
                (unsigned)b, (unsigned)(b + 0x3FF));
            found++;
        }
        if (found == 0) mon_puts("no protected blocks\r\n");
        return;
    }

    if (*p == '-') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) {
            int n = 0;
            for (uint32_t b = 0; b < 0x10000u; b += 0x400) {
                if (mem_prot_1k_is_set((uint16_t)b)) n++;
            }
            if (n == 0) { mon_puts("no protected blocks\r\n"); return; }
            mem_prot_clear_all();
            mon_printf("cleared %d block%s\r\n", n, n == 1 ? "" : "s");
            return;
        }
        uint16_t addr;
        const char *after = parse_hex_prefix(p, &addr);
        if (!after) { mon_puts("?\r\n"); return; }
        while (*after == ' ' || *after == '\t') after++;
        if (*after != 0) { mon_puts("?\r\n"); return; }
        if (!mem_prot_1k_is_set(addr)) { mon_puts("? not protected\r\n"); return; }
        mem_prot_clear_1k(addr);
        return;
    }

    uint16_t addr;
    const char *after = parse_hex_prefix(p, &addr);
    if (!after) { mon_puts("?\r\n"); return; }
    while (*after == ' ' || *after == '\t') after++;
    if (*after != 0) { mon_puts("?\r\n"); return; }
    mem_prot_set_1k(addr);
}

/* CPU speed (throttle rate).
 *   V           show current speed
 *   V 0         unlimited (run at host speed)
 *   V n         throttle to n MHz (1..1000) */
/* CLOCK with no argument: the setting, then the speed the CPU really ran
 * at over the last few seconds of running (speed_meter.c). */
static void speed_show(void) {
    if (g_config.cpu_speed_mhz <= 0) mon_puts("CPU speed: unlimited\r\n");
    else mon_printf("CPU speed: %d MHz\r\n", g_config.cpu_speed_mhz);
    double mhz, secs;
    if (speed_meter_get(&mhz, &secs)) {
        const char *fmt = mhz >= 100 ? "%.0f" : mhz >= 10 ? "%.1f" : "%.2f";
        char num[32];
        snprintf(num, sizeof num, fmt, mhz);
        mon_printf("Measured:  %s MHz over the last %.1f s of running\r\n",
                   num, secs);
    } else {
        mon_puts("Measured:  not yet - let the CPU run a moment\r\n");
    }
}

static void cmd_speed(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) { speed_show(); return; }
    /* parse integer */
    int n = 0, d = 0;
    while (*p >= '0' && *p <= '9') {
        n = n * 10 + (*p - '0');
        if (n > 1000) { mon_puts("?\r\n"); return; }
        p++; d++;
    }
    if (!d) { mon_puts("?\r\n"); return; }
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return; }
    g_config.cpu_speed_mhz = n;
    speed_session_reset();
    speed_meter_reset();            /* old speed's history no longer applies */
    trace_printf("MON: CLOCK cpu_speed=%d", n);
    if (n == 0) mon_puts("CPU speed: unlimited\r\n");
    else mon_printf("CPU speed: %d MHz\r\n", n);
}

/* Runtime trace toggle. Tracing is a lightweight append-to-file log of
 * framework events (FIF, monitor actions, unknown opcodes). No CPU
 * per-instruction trace today — that would require adding hooks to
 * cpu_step.
 *   Y           show status (ON/OFF, path if ON)
 *   Y file      start / replace: close any open trace and open `file`
 *   Y -         stop tracing */
static void cmd_trace(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    if (*p == 0) {
        const char *path = trace_path();
        if (path) mon_printf("trace ON: %s\r\n", path);
        else      mon_puts("trace OFF\r\n");
        return;
    }

    if (*p == '-') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != 0) { mon_puts("?\r\n"); return; }
        if (!trace_path()) { mon_puts("trace not active\r\n"); return; }
        trace_printf("MON: TRACE - stopping trace");
        trace_close();
        return;
    }

    /* Rest of line is filename, verbatim (matches L/W convention). */
    const char *fname = p;
    if (trace_open(fname) != 0) {
        mon_puts("? cannot open trace file\r\n");
        return;
    }
    trace_printf("MON: TRACE %s starting trace", fname);
    mon_printf("tracing to %s\r\n", fname);
}

static void bp_list_cb(uint16_t addr) {
    mon_printf("  %04X\r\n", (unsigned)addr);
}

/* Breakpoints:
 *   B           list
 *   B xxxx      set at xxxx
 *   B -xxxx     clear the BP at xxxx
 *   B -         clear all
 * The main loop checks bp_is_set(cpu.pc) BEFORE fetching the instruction,
 * so the user sees the breakpoint PC in its pre-execution state. G from a
 * breakpointed PC steps past it once; continuing after that re-arms. */
static void cmd_bp(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    if (*p == 0) {
        if (g_bp_count == 0) {
            mon_puts("no breakpoints\r\n");
        } else {
            mon_printf("breakpoints (%d):\r\n", g_bp_count);
            bp_foreach(bp_list_cb);
        }
        return;
    }

    if (*p == '-') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) {
            if (g_bp_count == 0) { mon_puts("no breakpoints\r\n"); return; }
            int n = g_bp_count;
            bp_clear_all();
            mon_printf("cleared %d breakpoint%s\r\n", n, n == 1 ? "" : "s");
            return;
        }
        uint16_t addr;
        const char *after = parse_hex_prefix(p, &addr);
        if (!after) { mon_puts("?\r\n"); return; }
        while (*after == ' ' || *after == '\t') after++;
        if (*after != 0) { mon_puts("?\r\n"); return; }
        if (!bp_is_set(addr)) { mon_puts("? no bp\r\n"); return; }
        bp_clear(addr);
        return;
    }

    uint16_t addr;
    const char *after = parse_hex_prefix(p, &addr);
    if (!after) { mon_puts("?\r\n"); return; }
    while (*after == ' ' || *after == '\t') after++;
    if (*after != 0) { mon_puts("?\r\n"); return; }
    bp_set(addr);
}

/* List every registered S-100 card with the I/O ports it claims.
 * Output one line per card; the port list is contiguous-range-
 * collapsed (e.g., "02-05 08") so a card with many ports stays
 * readable. Then one "shared" line per port that more than one card
 * decodes. Memory ranges aren't shown today. */
static void cmd_cards(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return; }

    int n = s100_card_count();
    if (n == 0) { mon_puts("(no cards registered)\r\n"); return; }

    for (int i = 0; i < n; i++) {
        const s100_card_t *c = s100_card_at(i);
        /* %-22s: widest current card name is "cpmemu SOUND MIDI UART" (22
         * chars). Bump if a longer one is added. */
        mon_printf("  %-22s", s100_card_label(c));

        /* Cards with no ports (FRONTPANEL, DISKVIEW: links to companion
         * programs) skip the "ports:" field; their status takes its place. */
        int owns = 0;
        for (int port = 0; port < 256 && !owns; port++)
            if (s100_port_owned_by((uint8_t)port, i)) owns = 1;
        if (!owns) {
            const char *s = c->status ? c->status() : NULL;
            if (s && *s) { mon_puts(" "); mon_puts(s); }
            mon_puts("\r\n");
            continue;
        }
        mon_puts(" ports:");

        int run_start = -1, last = -1;
        for (int port = 0; port < 256; port++) {
            if (s100_port_owned_by((uint8_t)port, i)) {
                if (run_start < 0) { run_start = port; }
                last = port;
            } else if (run_start >= 0) {
                if (run_start == last) mon_printf(" %02X",        run_start);
                else                   mon_printf(" %02X-%02X",   run_start, last);
                run_start = -1; last = -1;
            }
        }
        if (run_start >= 0) {
            if (run_start == last) mon_printf(" %02X",      run_start);
            else                   mon_printf(" %02X-%02X", run_start, last);
        }

        /* Optional one-line status from the card (e.g. "[player connected]"
         * for the SOUND card). Skipped when the card doesn't expose one. */
        if (c->status) {
            const char *s = c->status();
            if (s && *s) {
                mon_puts("  ");
                mon_puts(s);
            }
        }
        mon_puts("\r\n");
    }

    /* Ports more than one card decodes: wire-AND reads, writes reach
     * every card. "by design" = all owners in one share group (e.g. the
     * Cromemco bank-select port 40h); anything else is an overlap. */
    for (int port = 0; port < 256; port++) {
        int k, cnt = s100_port_owner_count((uint8_t)port);
        if (cnt < 2) continue;
        mon_printf("  shared %02X:", port);
        for (k = 0; k < cnt; k++) {
            const s100_card_t *c =
                s100_card_at(s100_port_owner_at((uint8_t)port, k));
            mon_printf("%s %s", k ? "," : "", s100_card_label(c));
        }
        mon_puts(s100_port_shared_by_design((uint8_t)port)
                 ? "  [by design]\r\n" : "  [OVERLAP]\r\n");
    }
}

/* List every live modem backend with one line per instance — its
 * mode (CMD/DATA/RING), whether the listen socket is bound, the
 * dialed-host (if a session is up or was), the S0 auto-answer ring
 * count, and how many bytes are queued from the modem to the DTE
 * (RING strings, AT echoes, result codes that haven't yet been read
 * by the SIO-2 channel). Useful for "is the modem actually talking?"
 * diagnostics without bringing up QTERM. */
static void cmd_modem(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return; }

    int n = serial_modem_count();
    if (n == 0) { mon_puts("(no modem backends installed)\r\n"); return; }

    for (int i = 0; i < n; i++) {
        serial_modem_status_t s;
        if (serial_modem_status(i, &s) < 0) continue;
        const char *mode_name =
            s.mode == MM_STATUS_DATA    ? "DATA"    :
            s.mode == MM_STATUS_RINGING ? "RINGING" :
                                          "COMMAND";
        mon_printf("  modem #%d  %s  mode=%s",
                   i, s.backend_name ? s.backend_name : "(unnamed)", mode_name);
        if (s.listen_port > 0) {
            mon_printf("  listen=%d%s", s.listen_port,
                       s.listening ? "" : "(not listening)");
        }
        if (s.connected && s.dialed_host && *s.dialed_host) {
            mon_printf("  peer=%s:%d", s.dialed_host, s.dialed_port);
        } else if (s.connected) {
            mon_puts("  peer=(inbound)");
        }
        mon_printf("  S0=%u  phonebook=%d  queued=%d\r\n",
                   (unsigned)s.s0, s.phonebook_count, s.to_dte_queued);
    }
}

/* Ask the running sound-player what's loaded in its cart, print a
 * table. Synchronous query — the helper blocks up to 500ms for the
 * CART_INFO frame to arrive. No-player and timeout both surface as
 * "(no response)". */
static void cmd_cart(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return; }

    sound_cart_info_t info;
    if (sound_query_cart(&info) != 0 || !info.connected) {
        mon_puts("SOUND cart: (no response from sound-player)\r\n");
        return;
    }
    if (info.n_slots == 0) {
        mon_puts("SOUND cart: (empty)\r\n");
        return;
    }
    mon_printf("SOUND cart: %d slot(s) loaded\r\n", info.n_slots);
    for (int i = 0; i < info.n_slots; i++) {
        const sound_cart_slot_t *s = &info.slots[i];
        const char *fmt = "?";
        switch (s->format) {
        case SOUND_FMT_MIDI: fmt = "MIDI"; break;
        case SOUND_FMT_SID:  fmt = "SID";  break;
        case SOUND_FMT_WAV:  fmt = "WAV";  break;
        }
        mon_printf("  slot %2u  %-4s  %s\r\n",
                   (unsigned)s->slot, fmt, s->name);
    }
}

/* List the disk-image files/dirs on a host directory - the mountable images.
 * Recognizes .unpacked directories and .dsk / .hdd image files. Used by
 * FIF DIR and DCDD DIR. `label` names the drive path in the header. */
static void list_disk_images(const char *dir, const char *label) {
    const char *d = (dir && *dir) ? dir : ".";
    mon_printf("%s disk images in %s:\r\n", label, d);
    char pattern[600];
    snprintf(pattern, sizeof pattern, "%s" PLAT_SEP_S "*", d);
    struct _finddata_t fd;
    intptr_t h = _findfirst(pattern, &fd);
    if (h == -1) { mon_puts("  (cannot read directory)\r\n"); return; }
    int count = 0;
    do {
        if (fd.name[0] == '.') continue;                 /* skip . .. and dotfiles */
        int is_dir = (fd.attrib & _A_SUBDIR) != 0;
        const char *ext = strrchr(fd.name, '.');
        int show = 0;
        if (is_dir) { if (ext && _stricmp(ext, ".unpacked") == 0) show = 1; }
        else if (ext && (_stricmp(ext, ".dsk") == 0 ||
                         _stricmp(ext, ".hdd") == 0)) show = 1;
        if (show) { mon_printf("  %s%s\r\n", fd.name, is_dir ? PLAT_SEP_S : ""); count++; }
    } while (_findnext(h, &fd) == 0);
    _findclose(h);
    if (count == 0) mon_puts("  (none found)\r\n");
    else            mon_printf("  %d image(s)\r\n", count);
}

/* Show one DCDD drive slot's state as a single line. Used by both
 * "DCDD" (no args, all 4 drives) and "DCDD <letter>" (one drive). */
static void dcdd_show_drive(int idx) {
    dcdd_drive_info_t info;
    dcdd_get_info(idx, &info);
    if (info.mounted) {
        mon_printf("  drive %c: %s (%d tracks)%s\r\n",
                   'A' + idx, dcdd_display_path(idx), info.tracks_per_disk,
                   info.readonly ? " [R/O]" : "");
    } else {
        mon_printf("  drive %c: <unmounted>\r\n", 'A' + idx);
    }
}

/* DCDD card status and mount management.
 *   DCDD                    list all 4 drives + path prefix
 *   DCDD <letter>           show one drive
 *   DCDD MOUNT <letter> <file>   mount file on drive
 *   DCDD UNMOUNT <letter>        unmount drive
 *
 * MOUNT path-resolution rules: a bare filename (no slash, backslash,
 * or drive-letter colon) is joined with the configured DCDD_PATH
 * prefix. Everything else is taken as-is. */
static void cmd_dcdd(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    /* No args - list everything. */
    if (*p == 0) {
        const char *pfx = dcdd_get_path_prefix();
        if (pfx && *pfx) mon_printf("  PATH=%s\r\n", pfx);
        for (int i = 0; i < DCDD_NUM_DRIVES; i++) dcdd_show_drive(i);
        return;
    }

    /* First whitespace-delimited token, uppercased. */
    char tok[32];
    int n = 0;
    while (*p && *p != ' ' && *p != '\t' && n < (int)sizeof tok - 1) {
        tok[n++] = (char)toupper((unsigned char)*p);
        p++;
    }
    tok[n] = 0;
    while (*p == ' ' || *p == '\t') p++;

    /* DIR - list the mountable images in the PATH= folder. */
    if (strcmp(tok, "DIR") == 0) {
        list_disk_images(dcdd_get_path_prefix(), "DCDD");
        return;
    }

    /* Single drive letter - show that drive. */
    if (n == 1 && tok[0] >= 'A' && tok[0] <= ('A' + DCDD_NUM_DRIVES - 1)) {
        if (*p) { mon_puts("?\r\n"); return; }
        dcdd_show_drive(tok[0] - 'A');
        return;
    }

    /* MOUNT <letter> <file> */
    if (strcmp(tok, "MOUNT") == 0) {
        if (!*p) { mon_puts("usage: DCDD MOUNT <A|B|C|D> <file>\r\n"); return; }
        char letter = (char)toupper((unsigned char)*p);
        if (letter < 'A' || letter > ('A' + DCDD_NUM_DRIVES - 1)) {
            mon_puts("?\r\n"); return;
        }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) { mon_puts("usage: DCDD MOUNT <A|B|C|D> <file>\r\n"); return; }

        /* Rest of line is the filename; trim trailing whitespace. */
        char file[512];
        int flen = 0;
        while (*p && flen < (int)sizeof file - 1) file[flen++] = *p++;
        while (flen > 0 && (file[flen-1] == ' ' || file[flen-1] == '\t' ||
                             file[flen-1] == '\r' || file[flen-1] == '\n')) flen--;
        file[flen] = 0;

        char err[256];
        if (dcdd_mount(letter - 'A', file, 0, err, sizeof err) == 0) {
            dcdd_show_drive(letter - 'A');
            mon_puts("  (warm-boot CP/M with Ctrl-C at A> to refresh)\r\n");
            dcdd_persist();
        } else {
            mon_printf("MOUNT failed: %s\r\n", err);
        }
        return;
    }

    /* UNMOUNT <letter> */
    if (strcmp(tok, "UNMOUNT") == 0) {
        if (!*p) { mon_puts("usage: DCDD UNMOUNT <A|B|C|D>\r\n"); return; }
        char letter = (char)toupper((unsigned char)*p);
        if (letter < 'A' || letter > ('A' + DCDD_NUM_DRIVES - 1)) {
            mon_puts("?\r\n"); return;
        }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p) { mon_puts("?\r\n"); return; }

        char err[256];
        if (dcdd_unmount(letter - 'A', err, sizeof err) == 0) {
            mon_printf("  drive %c: <unmounted>\r\n", letter);
            mon_puts("  (warm-boot CP/M with Ctrl-C at A> to refresh)\r\n");
            dcdd_persist();
        } else {
            mon_printf("UNMOUNT failed: %s\r\n", err);
        }
        return;
    }

    mon_puts("?\r\n");
}

/* ---- FIF internal disk core (FIF=internal) mount management ------------- *
 * Parallel to the DCDD command, but for the built-in in-process FIF backend.
 * The five fixed CP/M drive letters map to the internal core's units. MOUNT /
 * UNMOUNT edit the live drive map AND rewrite diskmap.json so the change
 * persists across restarts. Only exposed/usable when FIF=internal is active
 * (see avail_fif_internal). */

static const char FIF_LETTERS[] = "ABCDI";

/* One FIF drive slot as a single line. */
static void fif_show_drive(char letter) {
    int t = fif_local_drive_type(letter);   /* 2=DIR, 1=IMG, 0=unmounted, -1=bad */
    if (t <= 0) { mon_printf("  %c:  (unmounted)\r\n", letter); return; }
    char path[300];
    fif_local_drive_path(letter, path, sizeof path);
    mon_printf("  %c:  %-3s  %s\r\n", letter, t == 2 ? "DIR" : "IMG", path);
}

/* FIF card status and mount management (internal backend).
 *   FIF                          list all drives (A B C D I)
 *   FIF <letter>                 show one drive
 *   FIF MOUNT <letter> <file>    mount file/dir, then persist diskmap.json
 *   FIF UNMOUNT <letter>         unmount, then persist diskmap.json
 * Mount paths resolve like diskmap entries: relative to diskmap.json's dir
 * unless absolute. Caveat: mounting/unmounting a drive CP/M has already
 * logged into can trip the disk-change ([B1]) halt - change drives CP/M
 * hasn't used yet. */
static void cmd_fif(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    if (*p == 0) {
        mon_puts("FIF internal disk core:\r\n");
        for (const char *L = FIF_LETTERS; *L; L++) fif_show_drive(*L);
        return;
    }

    char tok[16]; int n = 0;
    while (p[n] && p[n] != ' ' && p[n] != '\t' && n + 1 < (int)sizeof tok) {
        tok[n] = (char)toupper((unsigned char)p[n]); n++;
    }
    tok[n] = 0;
    p += n;
    while (*p == ' ' || *p == '\t') p++;

    /* DIR - list the mountable images in the diskmap's own folder. */
    if (strcmp(tok, "DIR") == 0) {
        char dir[600];
        if (fif_local_diskmap_dir(dir, sizeof dir) != 0) {
            mon_puts("? internal FIF backend not active\r\n"); return;
        }
        list_disk_images(dir, "FIF");
        return;
    }

    if (n == 1 && strchr(FIF_LETTERS, tok[0])) {
        fif_show_drive(tok[0]);
        return;
    }

    if (strcmp(tok, "MOUNT") == 0) {
        if (!*p) { mon_puts("usage: FIF MOUNT <A|B|C|D|I> <file>\r\n"); return; }
        char letter = (char)toupper((unsigned char)*p);
        if (!strchr(FIF_LETTERS, letter)) {
            mon_puts("? drive must be A B C D or I\r\n"); return;
        }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) { mon_puts("usage: FIF MOUNT <A|B|C|D|I> <file>\r\n"); return; }
        int r = fif_local_mount(letter, p, 0);
        if (r == 0) {
            if (fif_local_save() != 0)
                mon_puts("? mounted, but diskmap.json save failed\r\n");
            fif_show_drive(letter);
        } else {
            mon_printf("? mount failed (%s)\r\n",
                       r == -1 ? "bad drive" :
                       r == -2 ? "path not found" : "won't fit / can't scan");
        }
        return;
    }

    if (strcmp(tok, "UNMOUNT") == 0) {
        if (!*p) { mon_puts("usage: FIF UNMOUNT <A|B|C|D|I>\r\n"); return; }
        char letter = (char)toupper((unsigned char)*p);
        if (!strchr(FIF_LETTERS, letter)) {
            mon_puts("? drive must be A B C D or I\r\n"); return;
        }
        if (fif_local_unmount(letter) == 0) {
            if (fif_local_save() != 0)
                mon_puts("? unmounted, but diskmap.json save failed\r\n");
            mon_printf("%c: unmounted\r\n", letter);
        } else {
            mon_puts("? bad drive\r\n");
        }
        return;
    }

    mon_puts("usage: FIF [DIR | letter | MOUNT x file | UNMOUNT x]\r\n");
}

/* Cromemco 16FDC (CFDC) disk status and mount management - the Cromemco
 * counterpart to DCDD/FIF above.
 *   CFDC                       list all 4 drives + disks dir
 *   CFDC DIR                   list mountable images in the disks dir
 *   CFDC <letter>              show one drive
 *   CFDC MOUNT <letter> <file> mount a bare filename on a drive
 *   CFDC UNMOUNT <letter>      unmount a drive
 *
 * Mounts persist: after MOUNT/UNMOUNT the dedicated CFDC.disks.cnf
 * (config's cfdc_state_file) is rewritten, so they survive a restart -
 * same model as DCDD/FIF. (In-memory only, with a warning, if the CFDC
 * keys live mixed in a profile rather than a dedicated disks file.) The
 * FDC re-opens by filename on every access, so a mount takes effect
 * immediately - but CDOS/CP-M caches the directory, so warm-boot (Ctrl-C
 * at A> / A.) after swapping. */
static void cfdc_show_drive(int idx) {
    const char *fn = cromemco_fdc_card_drive(idx);
    if (fn) mon_printf("  drive %c: %s\r\n", 'A' + idx, fn);
    else    mon_printf("  drive %c: <unmounted>\r\n", 'A' + idx);
}

static void cmd_cfdc(const char *p) {
    while (*p == ' ' || *p == '\t') p++;

    if (*p == 0) {
        const char *dir = cromemco_fdc_card_disks_dir();
        if (dir) mon_printf("  disks dir=%s\r\n", dir);
        for (int i = 0; i < CROMEMCO_FDC_NUM_DRIVES; i++) cfdc_show_drive(i);
        return;
    }

    char tok[32];
    int n = 0;
    while (*p && *p != ' ' && *p != '\t' && n < (int)sizeof tok - 1)
        tok[n++] = (char)toupper((unsigned char)*p++);
    tok[n] = 0;
    while (*p == ' ' || *p == '\t') p++;

    if (strcmp(tok, "DIR") == 0) {
        const char *dir = cromemco_fdc_card_disks_dir();
        list_disk_images(dir, "CFDC");
        return;
    }

    if (n == 1 && tok[0] >= 'A' && tok[0] <= ('A' + CROMEMCO_FDC_NUM_DRIVES - 1)) {
        if (*p) { mon_puts("?\r\n"); return; }
        cfdc_show_drive(tok[0] - 'A');
        return;
    }

    if (strcmp(tok, "MOUNT") == 0) {
        if (!*p) { mon_puts("usage: CFDC MOUNT <A|B|C|D> <file>\r\n"); return; }
        char letter = (char)toupper((unsigned char)*p);
        if (letter < 'A' || letter > ('A' + CROMEMCO_FDC_NUM_DRIVES - 1)) {
            mon_puts("?\r\n"); return;
        }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) { mon_puts("usage: CFDC MOUNT <A|B|C|D> <file>\r\n"); return; }

        char file[512];
        int flen = 0;
        while (*p && flen < (int)sizeof file - 1) file[flen++] = *p++;
        while (flen > 0 && (file[flen-1] == ' ' || file[flen-1] == '\t' ||
                            file[flen-1] == '\r' || file[flen-1] == '\n')) flen--;
        file[flen] = 0;

        char err[300];
        if (cromemco_fdc_card_mount(letter - 'A', file, err, sizeof err) == 0) {
            cfdc_show_drive(letter - 'A');
            cromemco_fdc_card_persist();
            mon_puts("  (warm-boot with Ctrl-C at the OS prompt to re-read)\r\n");
        } else {
            mon_printf("MOUNT failed: %s\r\n", err);
        }
        return;
    }

    if (strcmp(tok, "UNMOUNT") == 0) {
        if (!*p) { mon_puts("usage: CFDC UNMOUNT <A|B|C|D>\r\n"); return; }
        char letter = (char)toupper((unsigned char)*p);
        if (letter < 'A' || letter > ('A' + CROMEMCO_FDC_NUM_DRIVES - 1)) {
            mon_puts("?\r\n"); return;
        }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p) { mon_puts("?\r\n"); return; }

        char err[300];
        if (cromemco_fdc_card_unmount(letter - 'A', err, sizeof err) == 0) {
            mon_printf("  drive %c: <unmounted>\r\n", letter);
            cromemco_fdc_card_persist();
            mon_puts("  (warm-boot with Ctrl-C at the OS prompt to re-read)\r\n");
        } else {
            mon_printf("UNMOUNT failed: %s\r\n", err);
        }
        return;
    }

    mon_puts("usage: CFDC [DIR | letter | MOUNT x file | UNMOUNT x]\r\n");
}

/* Tarbell 1011D disk status and mounts - as MON> CFDC.
 *   TARBELL                       list the 4 drives + disks dir
 *   TARBELL DIR                   list mountable images in the disks dir
 *   TARBELL <letter>              show one drive
 *   TARBELL MOUNT <letter> <file> mount a bare filename on a drive
 *   TARBELL UNMOUNT <letter>      unmount a drive
 * Mounts persist through a dedicated TARBELL.disks.cnf. The card opens the
 * image for every sector, so a mount takes effect at once; CP/M caches the
 * directory, so warm-boot (Ctrl-C at A>) after a swap. */
static void tarbell_show_drive(int idx) {
    const char *fn = tarbell_drive(idx);
    if (fn) mon_printf("  drive %c: %s\r\n", 'A' + idx, fn);
    else    mon_printf("  drive %c: <unmounted>\r\n", 'A' + idx);
}

static void cmd_tarbell(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) {
        const char *dir = tarbell_disks_dir();
        if (dir) mon_printf("  disks dir=%s\r\n", dir);
        for (int i = 0; i < TARBELL_NUM_DRIVES; i++) tarbell_show_drive(i);
        return;
    }
    char tok[32];
    int n = 0;
    while (*p && *p != ' ' && *p != '\t' && n < (int)sizeof tok - 1)
        tok[n++] = (char)toupper((unsigned char)*p++);
    tok[n] = 0;
    while (*p == ' ' || *p == '\t') p++;

    if (strcmp(tok, "DIR") == 0) { list_disk_images(tarbell_disks_dir(), "TARBELL"); return; }
    if (n == 1 && tok[0] >= 'A' && tok[0] < 'A' + TARBELL_NUM_DRIVES) {
        if (*p) { mon_puts("?\r\n"); return; }
        tarbell_show_drive(tok[0] - 'A');
        return;
    }
    if (strcmp(tok, "MOUNT") == 0 || strcmp(tok, "UNMOUNT") == 0) {
        int mount = tok[0] == 'M';
        const char *use = mount ? "usage: TARBELL MOUNT <A|B|C|D> <file>\r\n"
                                : "usage: TARBELL UNMOUNT <A|B|C|D>\r\n";
        if (!*p) { mon_puts(use); return; }
        char letter = (char)toupper((unsigned char)*p);
        if (letter < 'A' || letter >= 'A' + TARBELL_NUM_DRIVES) { mon_puts("?\r\n"); return; }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        char err[300];
        if (mount) {
            if (!*p) { mon_puts(use); return; }
            char file[512];
            int flen = 0;
            while (*p && flen < (int)sizeof file - 1) file[flen++] = *p++;
            while (flen > 0 && (file[flen-1] == ' ' || file[flen-1] == '\t' ||
                                file[flen-1] == '\r' || file[flen-1] == '\n')) flen--;
            file[flen] = 0;
            if (tarbell_mount(letter - 'A', file, err, sizeof err) != 0) {
                mon_printf("MOUNT failed: %s\r\n", err);
                return;
            }
            tarbell_show_drive(letter - 'A');
        } else {
            if (*p) { mon_puts("?\r\n"); return; }
            if (tarbell_unmount(letter - 'A', err, sizeof err) != 0) {
                mon_printf("UNMOUNT failed: %s\r\n", err);
                return;
            }
            mon_printf("  drive %c: <unmounted>\r\n", letter);
        }
        tarbell_persist();
        mon_puts("  (warm-boot with Ctrl-C at the A> prompt to re-read)\r\n");
        return;
    }
    mon_puts("usage: TARBELL [DIR | letter | MOUNT x file | UNMOUNT x]\r\n");
}

/* Am9511 APU status. Shows the chip's status register decoded into
 * the flag set the datasheet documents (busy, sign of top of stack,
 * top is zero, carry/borrow from MSB) plus the error code field.
 * Stack depth and last opcode aren't shown today - peeking at them
 * would require touching the upstream chip-context struct, which we
 * skip to keep future Z80pack re-syncs as a clean cp -r. */
static const char *apu_err_name(uint8_t s) {
    /* Per AM_ERR_* in am9511/am9511.h: error bits are in mask 0x1E. */
    switch (s & 0x1E) {
    case 0x00: return "none";
    case 0x10: return "divide-by-zero";
    case 0x08: return "sqrt/log of negative";
    case 0x18: return "argument too large";
    case 0x04: return "underflow";
    case 0x02: return "overflow";
    default:   return "unknown";
    }
}

static void cmd_apu(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return; }

    if (!am9511_card_installed()) {
        mon_puts("  APU: not installed (APU = off in config)\r\n");
        return;
    }

    uint8_t s = am9511_card_status();
    mon_printf("  APU  ports: A2 (data) A3 (status / command)\r\n");
    mon_printf("  status: %02X  flags: %c%c%c%c  error: %s\r\n",
               s,
               (s & 0x80) ? 'B' : '-',   /* busy */
               (s & 0x40) ? 'S' : '-',   /* sign — top of stack negative */
               (s & 0x20) ? 'Z' : '-',   /* zero — top of stack is 0 */
               (s & 0x01) ? 'C' : '-',   /* carry/borrow from MSB */
               apu_err_name(s));
}

/* SAVE / RESTORE — emulator state snapshot. Phase 1: CPU + 64 K RAM
 * only, no card state. Snapshot goes into a folder (not a single
 * file); path is relative to cpmemu's CWD or absolute. See
 * snapshot.h for the on-disk format. */
static void cmd_save(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) { mon_puts("? need folder name\r\n"); return; }

    /* Strip trailing whitespace from the path argument. */
    char path[512];
    size_t n = 0;
    while (*p && *p != '\r' && *p != '\n' && n < sizeof path - 1) {
        path[n++] = *p++;
    }
    while (n > 0 && (path[n-1] == ' ' || path[n-1] == '\t')) n--;
    path[n] = 0;

    if (snapshot_save(path) == 0) {
        mon_printf("Saved snapshot to %s/\r\n", path);
        trace_printf("MON: SAVE %s ok", path);
    } else {
        mon_puts("? save failed\r\n");
        trace_printf("MON: SAVE %s failed", path);
    }
}

static void cmd_restore(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) { mon_puts("? need folder name\r\n"); return; }

    char path[512];
    size_t n = 0;
    while (*p && *p != '\r' && *p != '\n' && n < sizeof path - 1) {
        path[n++] = *p++;
    }
    while (n > 0 && (path[n-1] == ' ' || path[n-1] == '\t')) n--;
    path[n] = 0;

    if (snapshot_restore(path) == 0) {
        mon_printf("Restored snapshot from %s/\r\n", path);
        mon_printf("CPU: PC=%04X SP=%04X cycles=%llu\r\n",
                   cpu.pc, cpu.sp, (unsigned long long)cpu.cycles);
        trace_printf("MON: RESTORE %s ok PC=%04X", path, cpu.pc);
    } else {
        mon_puts("? restore failed\r\n");
        trace_printf("MON: RESTORE %s failed", path);
    }
}

/* Full system reset. Drives the Z80 RESET line (PC=0, IFF cleared, IM 0)
 * and broadcasts reset to every registered S-100 card via its .reset
 * callback (see s100.h). Cards without a callback are skipped.
 * Note: RESET does NOT clear RAM or ROM contents — a real S-100 RESET
 * switch only pulses the CPU's RESET line. Matches the behaviour of
 * cpu.reset over the control protocol. */
static void system_reset(void) {
    /* RESET lands on the power-on jump (AUTOSTART, else 0000), as the
     * real circuit does on every reset (FRONT_PANEL.md 10.2). */
    machine_reset(1);
}

/* Command dispatch return codes. Most commands return MON_CONTINUE to
 * loop back to the MON> prompt. MON_RESUME exits the monitor so the
 * outer run loop can step the CPU; MON_QUIT additionally signals the
 * emulator to tear down. */
#define MON_CONTINUE 0
#define MON_RESUME   1
#define MON_QUIT     2

/* GO [xxxx] — resume CPU. Bare GO continues from current PC; GO xxxx
 * sets PC first. Both clear the halted flag so a previous HALT or
 * trap doesn't immediately re-stop. */
static int cmd_go(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    panel_wake();       /* GO turns a powered-off panel back on, no reset */
    if (*p == 0) {
        cpu.halted = 0;
        trace_printf("MON: GO (resume at PC=%04X)", cpu.pc);
        return MON_RESUME;
    }
    uint16_t addr;
    if (parse_hex4(p, &addr)) {
        cpu.pc = addr;
        cpu.halted = 0;
        trace_printf("MON: GO %04X", addr);
        return MON_RESUME;
    }
    mon_puts("?\r\n");
    return MON_CONTINUE;
}

/* RESET — pulse the CPU's RESET line + broadcast to S-100 cards.
 * Stays at MON> prompt (period-correct: a real CP-A RESET doesn't
 * automatically restart the CPU; the user has to GO). */
static int cmd_reset(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return MON_CONTINUE; }
    system_reset();
    return MON_CONTINUE;
}

/* QUIT — exit the emulator cleanly. */
/* MON> WELCOME: the profile's welcome text again. A command reply, so it
 * goes to control-protocol clients as well. */
static int cmd_welcome(const char *p) {
    (void)p;
    g_welcome_shown = 1;
    if (g_config.welcome) mon_puts(g_config.welcome);
    else mon_puts("this profile has no welcome text (\"#:\" lines)\r\n");
    return MON_CONTINUE;
}

static int cmd_quit(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return MON_CONTINUE; }
    mon_puts("goodbye\r\n");
    trace_printf("MON: QUIT");
    emulator_request_exit();
    return MON_QUIT;
}

/* HELP / ? — print the grouped command summary (defined further down,
 * forward-declared for the dispatch table). */
static int cmd_docs(const char *args);
static void cmd_help(void);
static int cmd_help_disp(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return MON_CONTINUE; }
    cmd_help();
    return MON_CONTINUE;
}

/* Forward decl: cmd_load is defined further down (the file's been
 * grown additively); needed up here for the wrapper that the CMDS
 * table references. */
static void cmd_load(const char *fname);
static int wrap_load(const char *p) { cmd_load(p); return MON_CONTINUE; }

/* Trivial wrappers around existing void-returning handlers so they
 * fit the cmd_fn_t signature. */
static int wrap_examine(const char *p) { cmd_examine(p);    return MON_CONTINUE; }
static int wrap_deposit(const char *p) { cmd_deposit(p);    return MON_CONTINUE; }
static int wrap_regs   (const char *p) { cmd_regs(p);       return MON_CONTINUE; }
static int wrap_step   (const char *p) { cmd_step(p);       return MON_CONTINUE; }
static int wrap_nstep  (const char *p) { cmd_nstep(p);      return MON_CONTINUE; }
static int wrap_bp     (const char *p) { cmd_bp(p);         return MON_CONTINUE; }
static int wrap_fill   (const char *p) { cmd_fill(p);       return MON_CONTINUE; }
static int wrap_copy   (const char *p) { cmd_copy(p);       return MON_CONTINUE; }
static int wrap_search (const char *p) { cmd_search(p);     return MON_CONTINUE; }
static int wrap_write  (const char *p) { cmd_write_hex(p);  return MON_CONTINUE; }
static int wrap_pin    (const char *p) { cmd_port_in(p);    return MON_CONTINUE; }
static int wrap_pout   (const char *p) { cmd_port_out(p);   return MON_CONTINUE; }
static int wrap_ports  (const char *p) { cmd_ports(p);      return MON_CONTINUE; }
static int wrap_bpio   (const char *p) { cmd_bpio(p);       return MON_CONTINUE; }
static int wrap_logio  (const char *p) { cmd_logio(p);      return MON_CONTINUE; }
static int wrap_switch (const char *p) { cmd_switches(p);   return MON_CONTINUE; }
static int wrap_protect(const char *p) { cmd_protect(p);    return MON_CONTINUE; }
static int wrap_unasm  (const char *p) { cmd_unasm(p);      return MON_CONTINUE; }
static int wrap_trace  (const char *p) { cmd_trace(p);      return MON_CONTINUE; }
static int wrap_speed  (const char *p) { cmd_speed(p);      return MON_CONTINUE; }
static int wrap_cards  (const char *p) { cmd_cards(p);      return MON_CONTINUE; }
static int wrap_cart   (const char *p) { cmd_cart(p);       return MON_CONTINUE; }
static int wrap_modem  (const char *p) { cmd_modem(p);      return MON_CONTINUE; }
static int wrap_dcdd   (const char *p) { cmd_dcdd(p);       return MON_CONTINUE; }
static int wrap_fif    (const char *p) { cmd_fif(p);        return MON_CONTINUE; }
static int wrap_cfdc   (const char *p) { cmd_cfdc(p);       return MON_CONTINUE; }
static int wrap_tarbell(const char *p) { cmd_tarbell(p);    return MON_CONTINUE; }

/* MON> TAPE - the CUTS card's two cassette recorders (VDM1_CARD.md 5.5). */
static void tape_show_unit(int unit) {
    cuts_info_t in;
    cuts_info(unit, &in);
    if (!in.name) {
        mon_printf("  unit %d: empty%s\r\n", unit, in.motor ? "  motor on" : "");
        return;
    }
    mon_printf("  unit %d: %s  %.1f s of %.1f s  motor %s  %s%s%s\r\n", unit,
               in.name, in.pos_s, in.len_s, in.motor ? "on " : "off",
               in.rec ? "REC" : "PLAY", in.changed ? "  changed" : "",
               in.readonly ? "  write-protected" : "");
}

static void cmd_tape(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) {
        const char *dir = cuts_tapes_dir();
        if (dir) mon_printf("  tapes dir=%s\r\n", dir);
        for (int u = 1; u <= CUTS_UNITS; u++) tape_show_unit(u);
        mon_printf("  speed %d bps%s, UART status %02X\r\n",
                   cuts_speed300() ? 300 : 1200, cuts_fast() ? " (fast)" : " (real)",
                   cuts_status_byte());
        return;
    }
    if ((*p != '1' && *p != '2') || (p[1] && p[1] != ' ' && p[1] != '\t')) {
        mon_puts("usage: TAPE [1|2 LOAD file | NEW file | EJECT | REWIND | POS secs | PLAY | RECORD]\r\n");
        return;
    }
    int unit = *p++ - '0';
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) { tape_show_unit(unit); return; }
    char op[16];
    int n = 0;
    while (*p && *p != ' ' && *p != '\t' && n < (int)sizeof op - 1)
        op[n++] = (char)toupper((unsigned char)*p++);
    op[n] = 0;
    while (*p == ' ' || *p == '\t') p++;
    char arg[512];
    int an = 0;
    while (*p && an < (int)sizeof arg - 1) arg[an++] = *p++;
    while (an > 0 && (arg[an-1] == ' ' || arg[an-1] == '\t' || arg[an-1] == '\r' ||
                      arg[an-1] == '\n')) an--;
    arg[an] = 0;
    char err[700];
    if (cuts_tape_op(unit, op, arg, err, sizeof err) != 0) {
        mon_printf("TAPE %s failed: %s\r\n", op, err);
        return;
    }
    tape_show_unit(unit);
}

static int wrap_tape(const char *p) { cmd_tape(p); return MON_CONTINUE; }
static int wrap_apu    (const char *p) { cmd_apu(p);        return MON_CONTINUE; }

/* DISK [n] - the disk activity record (DISK_DISPLAY.md section 11): each
 * controller's drives, totals, and the last n (default 16) accesses. */
static void disk_out(const char *s) { mon_puts(s); }
static int wrap_disk(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    int n = 16;
    if (*p) {
        n = atoi(p);
        if (n < 1 || n > DA_RING) { mon_puts("? DISK [n]  (n = 1-256)\r\n"); return MON_CONTINUE; }
    }
    da_report(disk_out, n);
    return MON_CONTINUE;
}

/* TIMING [ON|OFF] - real-drive disk timing for the IMSAI FIF
 * (DISK_DISPLAY.md 11). No argument: its state. Live, and safe at any
 * moment; the profile file is not changed. */
static int wrap_timing(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (!dt_available(DA_FIF)) {
        mon_puts("? Disk timing is for the IMSAI FIF with FIF = internal\r\n");
        return MON_CONTINUE;
    }
    if (*p) {
        char w[8];
        int n = 0;
        while (p[n] && p[n] != ' ' && p[n] != '\t' && n < 7) { w[n] = p[n]; n++; }
        w[n] = 0;
        if (_stricmp(w, "ON") == 0)       dt_set(DA_FIF, 1);
        else if (_stricmp(w, "OFF") == 0) dt_set(DA_FIF, 0);
        else { mon_puts("? TIMING [ON | OFF]\r\n"); return MON_CONTINUE; }
    }
    mon_puts(dt_enabled(DA_FIF) ? "FIF timing on\r\n" : "FIF timing off\r\n");
    return MON_CONTINUE;
}

/* Command availability predicates (cmd_entry_t.avail). A command whose avail()
 * returns 0 is hidden from HELP and not dispatchable; NULL avail = always on. */
static int avail_dcdd(void)         { return g_config.dcdd_enabled; }
static int avail_cfdc(void)         { return g_config.cfdc_enabled; }
static int avail_tarbell(void)      { return g_config.tarbell_enabled; }
static int avail_cuts(void)         { return g_config.cuts_enabled; }
static int avail_disk(void)         { return da_any_registered(); }
static int avail_fif_internal(void) {
    return g_config.fif_enabled &&
           g_config.fif_backend == FIF_BACKEND_INTERNAL &&
           fif_local_active();
}
static int wrap_save   (const char *p) { cmd_save(p);       return MON_CONTINUE; }
static int wrap_restore(const char *p) { cmd_restore(p);    return MON_CONTINUE; }
static int wrap_irq    (const char *p) { cmd_irq(p);        return MON_CONTINUE; }
static int wrap_nmi    (const char *p) { (void)p; cmd_nmi_raise(); return MON_CONTINUE; }
static int wrap_mode   (const char *p) { cmd_mode(p);       return MON_CONTINUE; }

/* Command dispatch table.
 *
 * Each row defines a verb name, the minimum number of characters the
 * user must type to select it (must be enough that no other entry
 * shares that prefix), and the handler. Lookup is case-insensitive,
 * prefix-match: typing 2+ chars (more if needed for uniqueness) at
 * MON> picks the corresponding entry. The two single-letter
 * exceptions are HELP (also matched by `?` via special-case) and
 * QUIT, both with min_chars=1 for muscle-memory convenience.
 *
 * Ambiguous prefixes:
 *   RE → RESET vs REGISTER. Need 3 chars (RES / REG).
 *   CA → CART vs CARDS. Need 4 chars (CART / CARD).
 *   LO → LOAD vs LOG vs LOGIO. Need 3 chars for LOAD / LOG (LOA / LOG),
 *   4 for LOGIO (LOGI).
 *   MODE prefix-matches both MODE and MODEM, so MODEM requires the
 *   full 5-char name (min_chars=5); short prefixes still pick MODE.
 *
 * Add new commands here; the dispatcher picks them up automatically
 * and the help generator iterates the same table. */
typedef int (*cmd_fn_t)(const char *args);

static int wrap_log(const char *args);     /* below, after the table */

typedef struct {
    const char *name;       /* full uppercase command name */
    int         min_chars;  /* minimum unique prefix length */
    cmd_fn_t    fn;
    const char *usage;      /* "VERB [args]" — left column of HELP */
    const char *desc;       /* description — right column of HELP */
    int         group;      /* 0 = execution, 1 = memory, 2 = cpu, 3 = i/o, 4 = system */
    int       (*avail)(void); /* NULL = always available; else shown/usable iff avail() */
} cmd_entry_t;

#define G_EXEC   0
#define G_MEM    1
#define G_CPU    2
#define G_IO     3
#define G_SYS    4

static const cmd_entry_t CMDS[] = {
    /* Execution */
    { "GO",       2, cmd_go,         "GO [xxxx]",                              "run from xxxx (or resume from PC)",            G_EXEC },
    { "RESET",    3, cmd_reset,      "RESET",                                  "reset CPU + cards to AUTOSTART (or 0000); stays at MON>", G_EXEC },
    { "STEP",     2, wrap_step,      "STEP [+nn]",                             "single-step one (or nn decimal) instructions", G_EXEC },
    { "NEXT",     2, wrap_nstep,     "NEXT [xxxx]",                            "interactive step (SPACE=next, ESC=exit)",      G_EXEC },
    { "BREAK",    2, wrap_bp,        "BREAK [xxxx | -xxxx | -]",               "list / set / clear breakpoints",               G_EXEC },
    { "IRQ",      2, wrap_irq,       "IRQ [nn]",                               "raise maskable interrupt (data byte FF default)", G_EXEC },
    { "NMI",      2, wrap_nmi,       "NMI",                                    "raise non-maskable interrupt (vector 0066)",   G_EXEC },

    /* Memory */
    { "EXAMINE",  2, wrap_examine,   "EXAMINE [xxxx | xxxx +nn | ssss eeee]",  "show byte / dump",                             G_MEM  },
    { "DEPOSIT",  2, wrap_deposit,   "DEPOSIT [xxxx] vv ..",                   "write bytes at xxxx (or current+1)",           G_MEM  },
    { "FILL",     2, wrap_fill,      "FILL ssss eeee vv",                      "fill range with byte",                         G_MEM  },
    { "COPY",     2, wrap_copy,      "COPY ssss eeee dddd",                    "copy range to dddd",                           G_MEM  },
    { "SEARCH",   2, wrap_search,    "SEARCH ssss eeee v..",                   "search range for byte pattern",                G_MEM  },
    { "LOAD",     3, wrap_load,      "LOAD <file>",                            "load Intel HEX file into RAM",                 G_MEM  },
    { "WRITE",    2, wrap_write,     "WRITE ssss eeee file",                   "write range to Intel HEX",                     G_MEM  },
    { "PROTECT",  2, wrap_protect,   "PROTECT [xxxx | -xxxx | -]",             "list / set / clear 1K write protect",          G_MEM  },

    /* CPU state */
    { "REGISTER", 3, wrap_regs,      "REGISTER [reg val]",                     "show registers / set one",                     G_CPU  },
    { "DISASS",   2, wrap_unasm,     "DISASS [xxxx | xxxx +nn | ssss eeee]",   "disassemble at PC / addr / range",             G_CPU  },
    { "MODE",     2, wrap_mode,      "MODE [Z80 | 8080 [NOP|TRAP]]",           "show / set CPU personality",                   G_CPU  },
    { "CLOCK",    2, wrap_speed,     "CLOCK [n]",                              "show / set CPU clock (MHz; 0 = unlimited)",    G_CPU  },

    /* I/O & front panel */
    { "INP",      2, wrap_pin,       "INP pp",                                 "input from port pp",                           G_IO   },
    { "OUTP",     2, wrap_pout,      "OUTP pp vv",                             "output vv to port pp",                         G_IO   },
    { "KEY",      2, wrap_switch,    "KEY [vv]",                               "show / set CP-A DATA switches (port FF input)", G_IO  },
    { "PORTS",    2, wrap_ports,     "PORTS [R | W | C]",                      "per-port last-value grid (reads/writes/clear)", G_IO  },
    { "BPIO",     2, wrap_bpio,      "BPIO [{R|W} [pp [v..]] | -pp | -]",      "I/O breakpoint (any value or value-set)",      G_IO  },
    { "LOGIO",    4, wrap_logio,    "LOGIO pp fname | LOGIO CLOSE [pp]",      "log every byte written to port pp to a file",  G_IO  },

    /* System */
    { "CARDS",    4, wrap_cards,     "CARDS",                                  "list registered S-100 cards and their ports",  G_SYS  },
    { "CART",     4, wrap_cart,      "CART",                                   "ask the sound-player what's loaded in its cart", G_SYS },
    { "MODEM",    5, wrap_modem,     "MODEM",                                  "list modem backends and their state",          G_SYS  },
    { "DCDD",     2, wrap_dcdd,      "DCDD [DIR | letter | MOUNT x file | UNMOUNT x]", "list images / show / mount / unmount DCDD drives", G_SYS, avail_dcdd },
    { "FIF",      3, wrap_fif,       "FIF [DIR | letter | MOUNT x file | UNMOUNT x]",  "list images / show / mount / unmount FIF drives",  G_SYS, avail_fif_internal },
    { "CFDC",     2, wrap_cfdc,      "CFDC [DIR | letter | MOUNT x file | UNMOUNT x]", "list images / show / mount / unmount 16FDC drives", G_SYS, avail_cfdc },
    { "TAPE",     3, wrap_tape,      "TAPE [n LOAD f | NEW f | EJECT | REWIND | POS s | PLAY | RECORD]", "the CUTS cassette units: show, load, record, wind", G_SYS, avail_cuts },
    { "TARBELL",  3, wrap_tarbell,   "TARBELL [DIR | letter | MOUNT x file | UNMOUNT x]", "list images / show / mount / unmount Tarbell drives", G_SYS, avail_tarbell },
    { "DISK",     4, wrap_disk,      "DISK [n]",                               "disk drives, totals and the last n (16) accesses", G_SYS, avail_disk },
    { "TIMING",   2, wrap_timing,    "TIMING [ON|OFF]",                        "real-drive disk timing for the FIF: show, or switch it", G_SYS, avail_disk },
    { "APU",      3, wrap_apu,       "APU",                                    "show Am9511 APU status (flags, error code)", G_SYS  },
    { "SAVE",     2, wrap_save,      "SAVE folder",                            "snapshot CPU + RAM to folder",                 G_SYS  },
    { "RESTORE",  4, wrap_restore,   "RESTORE folder",                         "restore CPU + RAM from folder",                G_SYS  },
    { "TRACE",    2, wrap_trace,     "TRACE [file | -]",                       "show / start / stop tracing",                  G_SYS  },
    { "LOG",      3, wrap_log,       "LOG [name] [n]",                         "last n (20) lines of logs\\cpmemu.log; name: DAZZLER SDI VIO VDM D7A SOUND TEK PANEL DISKVIEW", G_SYS },
    { "DOCS",     2, cmd_docs,       "DOCS [command | document]",              "open the manual in your web browser (F1 = DOCS for the word typed)", G_SYS },
    { "WELCOME",  2, cmd_welcome,    "WELCOME",                                "show the profile's welcome text again",        G_SYS  },
    { "QUIT",     1, cmd_quit,       "QUIT (Q)",                               "exit emulator",                                G_SYS  },
    { "HELP",     1, cmd_help_disp,  "HELP (H, ?)",                            "this help",                                    G_SYS  },
};

#define CMDS_N ((int)(sizeof CMDS / sizeof CMDS[0]))

/* The command a typed word names: the first available entry the word is
 * a prefix of, typed at least min_chars long. tok must be upper case. */
static const cmd_entry_t *find_cmd(const char *tok) {
    int tn = (int)strlen(tok);
    for (int i = 0; i < CMDS_N; i++) {
        const cmd_entry_t *e = &CMDS[i];
        if (e->avail && !e->avail()) continue;   /* hidden = not matchable */
        if (tn < e->min_chars) continue;
        int j = 0;
        while (j < tn && e->name[j] && tok[j] == e->name[j]) j++;
        if (j == tn) return e;                   /* tok is a prefix of name */
    }
    return NULL;
}

/* ---- DOCS: the manual in the browser ------------------------------------
 * DOCS            the index of all documents
 * DOCS <command>  MONITOR.html at that command's section. The section is
 *                 found in the generated page, not kept in a table: the
 *                 "`NAME` - ..." headings get GitHub-style ids that start
 *                 "name--" (a second name: "--name--"; "... and `LOG`":
 *                 ends "-log"). No heading of its own: the command summary.
 * DOCS <name>     a document whose file name starts with name (SDI ->
 *                 SDI_CARD.html); an exact name wins over a longer one.
 * F1 at the prompt runs DOCS with the first word typed (mon_readline). */

#define MAX_PATH_DOCS 260

static int id_matches(const char *id, size_t len, const char *name, int pass) {
    char pat[40];
    size_t pl;
    switch (pass) {
    case 0:  pl = (size_t)snprintf(pat, sizeof pat, "%s--", name);
             return len >= pl && strncmp(id, pat, pl) == 0;
    case 1:  pl = (size_t)snprintf(pat, sizeof pat, "--%s--", name);
             for (size_t i = 0; i + pl <= len; i++) if (strncmp(id + i, pat, pl) == 0) return 1;
             return 0;
    default: pl = (size_t)snprintf(pat, sizeof pat, "-%s", name);
             return len >= pl && strncmp(id + len - pl, pat, pl) == 0;
    }
}

/* The id of cmd's section in MONITOR.html, or "" if the page has none. */
static void monitor_anchor(const char *page, const char *cmd, char *out, size_t n) {
    out[0] = 0;
    FILE *f = fopen(page, "rb");
    if (!f) return;
    static char text[512 * 1024];
    size_t got = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[got] = 0;

    char name[24];
    size_t k = 0;
    for (; cmd[k] && k + 1 < sizeof name; k++) name[k] = (char)tolower((unsigned char)cmd[k]);
    name[k] = 0;

    for (int pass = 0; pass < 4; pass++) {
        const char *want = pass == 3 ? "81-command-summary" : NULL;
        for (const char *p = text; (p = strstr(p, " id=\"")) != NULL; ) {
            const char *id = p + 5;
            const char *e = strchr(id, '"');
            if (!e) break;
            size_t len = (size_t)(e - id);
            if (want ? (len == strlen(want) && strncmp(id, want, len) == 0)
                     : id_matches(id, len, name, pass)) {
                if (len >= n) len = n - 1;
                memcpy(out, id, len);
                out[len] = 0;
                return;
            }
            p = e;
        }
    }
}

static int cmd_docs(const char *args) {
    char dir[MAX_PATH_DOCS], file[MAX_PATH_DOCS + 64], anchor[96] = "";
    if (!docs_find(NULL, dir, sizeof dir)) {
        mon_puts("? no HTML docs found (docs\\index.html beside cpmemu.exe)\r\n");
        return MON_CONTINUE;
    }

    while (*args == ' ' || *args == '\t') args++;
    char tok[24];
    int tn = 0;
    while (args[tn] && args[tn] != ' ' && args[tn] != '\t' && tn + 1 < (int)sizeof tok) {
        tok[tn] = (char)toupper((unsigned char)args[tn]);
        tn++;
    }
    tok[tn] = 0;

    const char *what;
    if (tn == 0) {
        snprintf(file, sizeof file, "%s" PLAT_SEP_S "index.html", dir);
        what = "the document index";
    } else {
        const cmd_entry_t *c = tok[0] == '?' ? find_cmd("HELP") : find_cmd(tok);
        if (c) {
            snprintf(file, sizeof file, "%s" PLAT_SEP_S "MONITOR.html", dir);
            monitor_anchor(file, c->name, anchor, sizeof anchor);
            what = c->name;
        } else {
            /* A document: exact base name, else the only one it starts. */
            char pat[MAX_PATH_DOCS + 8], hit[MAX_PATH_DOCS] = "", list[200] = "";
            int hits = 0, exact = 0;
            snprintf(pat, sizeof pat, "%s" PLAT_SEP_S "*.html", dir);
            struct _finddata_t fd;
            intptr_t h = _findfirst(pat, &fd);
            if (h != -1) {
                do {
                    char base[MAX_PATH_DOCS];
                    snprintf(base, sizeof base, "%s", fd.name);
                    char *dot = strrchr(base, '.');
                    if (dot) *dot = 0;
                    if (_stricmp(base, "index") == 0) continue;
                    if (_strnicmp(base, tok, (size_t)tn) != 0) continue;
                    if (!exact && (int)strlen(base) == tn) { exact = 1; hits = 0; list[0] = 0; }
                    else if (exact) continue;
                    if (hits++ == 0) snprintf(hit, sizeof hit, "%s", fd.name);
                    size_t L = strlen(list);
                    snprintf(list + L, sizeof list - L, "%s%s", L ? " " : "", base);
                } while (_findnext(h, &fd) == 0);
                _findclose(h);
            }
            if (hits == 0) {
                mon_printf("? no command or document called %s (DOCS alone lists them all)\r\n", tok);
                return MON_CONTINUE;
            }
            if (hits > 1) {
                mon_printf("? %s could be: %s\r\n", tok, list);
                return MON_CONTINUE;
            }
            snprintf(file, sizeof file, "%s" PLAT_SEP_S "%s", dir, hit);
            what = hit;
        }
    }
    if (docs_open(file, anchor) != 0) {
        mon_puts("? could not open a browser; the page is:\r\n  ");
        mon_puts(file);
        mon_puts("\r\n");
        return MON_CONTINUE;
    }
    mon_printf("Opening %s in your browser:\r\n  ", what);
    mon_puts(file);
    if (anchor[0]) { mon_tx('#'); mon_puts(anchor); }
    mon_puts("\r\n");
    trace_printf("MON: DOCS %s -> %s#%s", tok, file, anchor);
    return MON_CONTINUE;
}

/* Print the command summary, grouped by category. The usage and
 * description are pulled from the CMDS table so adding a command
 * automatically updates this. Each group's description column is
 * left-aligned within that group — wider USAGE strings push the
 * column right; narrower groups stay tight. */
static void cmd_help(void) {
    static const char *GROUP_NAMES[5] = {
        "Execution",
        "Memory",
        "CPU state",
        "I/O & front panel",
        "System",
    };
    mon_puts("Commands - type any unique prefix (>= 2 chars; HELP, ? and Q\r\n"
             "are 1-char). RE = ambiguous (use RES or REG); CA = ambiguous\r\n"
             "(use CART or CARD). Hex addresses; counts after `+` are decimal.\r\n"
             "The full manual: DOCS, or F1 (DOCS for the command typed so far).\r\n");
    for (int g = 0; g < 5; g++) {
        /* First pass: find the widest USAGE in this group. */
        int max_w = 0;
        for (int i = 0; i < CMDS_N; i++) {
            if (CMDS[i].group != g) continue;
            if (CMDS[i].avail && !CMDS[i].avail()) continue;
            int n = (int)strlen(CMDS[i].usage);
            if (n > max_w) max_w = n;
        }
        /* Second pass: emit each row left-padded to max_w + 2-space gap. */
        mon_printf("\r\n%s:\r\n", GROUP_NAMES[g]);
        for (int i = 0; i < CMDS_N; i++) {
            if (CMDS[i].group != g) continue;
            if (CMDS[i].avail && !CMDS[i].avail()) continue;
            mon_printf("  %-*s  %s\r\n", max_w, CMDS[i].usage, CMDS[i].desc);
        }
    }
}

/* Load a HEX file into RAM (paper-tape style). Filename is taken as-is
 * from the command line with no case folding — mixed-case paths work. */
static void cmd_load(const char *fname) {
    while (*fname == ' ' || *fname == '\t') fname++;
    if (*fname == 0) { mon_puts("?\r\n"); return; }

    hex_result_t r;
    uint16_t start = 0;
    int rc = hex_load(fname, HEX_MODE_RAM, &start, &r);
    if (rc != 0) {
        /* hex_load already emitted a reason on stderr, but stderr is the
         * host console — echo a short confirmation to the emulated TTY so
         * the user sees something at the monitor prompt. */
        mon_puts("? load failed\r\n");
        trace_printf("MON: LOAD %s failed", fname);
        return;
    }
    if (!r.any_loaded) {
        mon_puts("? empty hex\r\n");
        trace_printf("MON: LOAD %s - empty", fname);
        return;
    }
    mon_printf("Loaded %04X-%04X, %u bytes\r\n",
               r.first_addr, r.last_addr, (unsigned)r.bytes_loaded);
    if (r.skipped) {
        mon_printf("? %u bytes skipped (protected)\r\n",
                   (unsigned)r.skipped);
    }
    trace_printf("MON: LOAD %s loaded=%u skipped=%u",
                 fname, (unsigned)r.bytes_loaded, (unsigned)r.skipped);
}

/* LOG [name] [n] — the last n (default 20) lines of logs\cpmemu.log, or of
 * a companion program's log (COMPANIONS.md section 8.4). The name may be
 * any unique prefix of two or more letters. */
static const struct { const char *name, *file; } LOG_NAMES[] = {
    { "CPMEMU",  "cpmemu" },
    { "DAZZLER", "dazzler-display" },
    { "SDI",     "sdi-display" },
    { "VIO",     "vio-display" },
    { "VDM",     "vdm-display" },
    { "D7A",     "d7a-player" },
    { "SOUND",   "sound-player" },
    { "TEK",     "tek-display" },
    { "PANEL",   "frontpanel-display" },
    { "DISKVIEW", "disk-display" },
};

static int wrap_log(const char *args) {
    const char *file = "cpmemu";
    unsigned want = 20;
    const char *p = args;
    for (;;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char tok[16];
        int tn = 0;
        while (p[tn] && p[tn] != ' ' && p[tn] != '\t' && tn + 1 < (int)sizeof tok) {
            tok[tn] = (char)toupper((unsigned char)p[tn]);
            tn++;
        }
        tok[tn] = 0;
        p += tn;
        if (isdigit((unsigned char)tok[0])) {
            want = (unsigned)strtoul(tok, NULL, 10);
            if (want == 0 || want > 1000) { mon_puts("? count 1-1000\r\n"); return MON_CONTINUE; }
            continue;
        }
        int hit = -1;
        for (int i = 0; tn >= 2 && i < (int)(sizeof LOG_NAMES / sizeof LOG_NAMES[0]); i++)
            if (strncmp(LOG_NAMES[i].name, tok, (size_t)tn) == 0) { hit = i; break; }
        if (hit < 0) {
            mon_puts("? LOG [CPMEMU | DAZZLER | SDI | VIO | VDM | D7A | SOUND | TEK | PANEL | DISKVIEW] [n]\r\n");
            return MON_CONTINUE;
        }
        file = LOG_NAMES[hit].file;
    }

    char path[520];
    if (bglog_path(file, path, sizeof path) != 0) { mon_puts("? no log folder\r\n"); return MON_CONTINUE; }
    FILE *f = fopen(path, "rb");
    if (!f) {                     /* mon_puts: the path may outrun mon_printf */
        mon_puts("no log yet: "); mon_puts(path); mon_puts("\r\n");
        return MON_CONTINUE;
    }

    /* The tail of the file is enough for any sensible count. */
    static char buf[65536];
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    long from = size > (long)sizeof buf - 1 ? size - (long)(sizeof buf - 1) : 0;
    fseek(f, from, SEEK_SET);
    size_t got = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[got] = 0;

    /* Walk back `want` lines from the end (ignoring a final newline). */
    size_t end = got;
    while (end && (buf[end - 1] == '\n' || buf[end - 1] == '\r')) end--;
    size_t start = end;
    unsigned lines = 0;
    while (start > 0) {
        if (buf[start - 1] == '\n' && ++lines == want) break;
        start--;
    }
    if (from > 0 && start == 0) {               /* cut mid-line: skip it */
        while (start < end && buf[start] != '\n') start++;
        if (start < end) start++;
    }
    for (size_t i = start; i < end; i++) {
        if (buf[i] == '\r') continue;
        if (buf[i] == '\n') mon_puts("\r\n");
        else mon_tx((uint8_t)buf[i]);
    }
    if (end > start) mon_puts("\r\n");
    if (strcmp(file, "cpmemu") == 0) (void)bglog_take_unseen();
    return MON_CONTINUE;
}

static int g_monitor_active = 0;

int monitor_is_active(void) { return g_monitor_active; }

void monitor_enter(void) {
    char line[256];

    g_monitor_active = 1;
    mon_puts("\r\n*** MONITOR ***\r\n");
    /* Halt-source banner. The personality drives the prefix (Z80 vs
     * 8080); if the halt was an 8080-mode opcode trap, also emit the
     * specific reason string and clear it (one-shot). */
    if (cpu_trap_reason[0]) {
        mon_printf("%s\r\n", cpu_trap_reason);
        cpu_trap_reason[0] = 0;
    }
    /* BPIO banner. cpu.pc captured at trigger time points one past the
     * IN/OUT instruction (which is always 2 bytes — `D3 nn` / `DB nn`
     * for 8080 forms, `ED 4x` / `ED Nx` for Z80 register/block forms),
     * so PC-2 is the instruction that did the I/O. */
    if (g_bpio_hit) {
        mon_printf("BPIO %c %02X = %02X (I/O at %04X)\r\n",
                   g_bpio_hit_dir == BPIO_DIR_R ? 'R' : 'W',
                   (unsigned)g_bpio_hit_port,
                   (unsigned)g_bpio_hit_value,
                   (unsigned)((uint16_t)(g_bpio_hit_pc - 2)));
        g_bpio_hit = 0;
    }
    const char *cpu_name = (cpu_personality == PERS_8080) ? "8080" : "Z80";
    mon_printf("%s %s at PC=", cpu_name,
               cpu.halted ? "HALTED" : "STOPPED");
    mon_hex4(cpu.pc);
    mon_puts("\r\n");
    /* Show the instruction at the current PC for immediate context. For
     * HALT this prints the HALT itself; for breakpoints it shows the
     * instruction that would execute on G; for Ctrl-\ it shows the
     * next instruction in the running program. */
    disasm_line(cpu.pc);
    trace_printf("MON: entered at PC=%04X halted=%d", cpu.pc, cpu.halted);
    monitor_welcome_once();

    for (;;) {
        show_unseen();
        mon_puts("MON> ");
        g_prompt_live = 1;
        size_t n = mon_readline(line, sizeof line);
        g_prompt_live = 0;
        if (n == 0 && line[0] == 0) {
            /* mon_readline returns 0 for an empty CR AND for a shutdown
             * signal (tty_rx returned 0 because tty_request_stop fired).
             * Distinguish: on shutdown, return from the monitor so main's
             * outer loop sees stop_flag and tears down cleanly. Otherwise
             * the empty line just re-prompts. */
            if (tty_stop_requested()) goto out;
            continue;
        }

        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == 0) continue;                 /* blank line */

        /* `?` is a special-case alias for HELP since it's the one
         * non-alphabetic command name. Everything else is the
         * verb-name prefix-match dispatch below. */
        if (*p == '?') {
            int rc = cmd_help_disp(p + 1);
            if (rc == MON_RESUME || rc == MON_QUIT) goto out;
            continue;
        }

        /* Extract the command word (letters only, up to whitespace
         * or EOL). Anything else after it goes to the handler. */
        char tok[24];
        int tn = 0;
        while (p[tn] && p[tn] != ' ' && p[tn] != '\t' &&
               tn + 1 < (int)sizeof tok) {
            tok[tn] = (char)toupper((unsigned char)p[tn]);
            tn++;
        }
        tok[tn] = 0;
        const char *args = p + tn;

        /* Walk the CMDS table for a unique prefix match. min_chars
         * per entry guarantees no ambiguity once typed long enough;
         * if the user types fewer chars than min, no entry matches. */
        const cmd_entry_t *match = find_cmd(tok);
        if (!match) {
            mon_puts("?\r\n");
            continue;
        }

        int rc = match->fn(args);
        if (rc == MON_RESUME || rc == MON_QUIT) goto out;
    }
out:
    g_monitor_active = 0;
}
