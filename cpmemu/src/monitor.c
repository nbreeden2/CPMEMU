#include "monitor.h"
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
#include "sound.h"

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
#include <ctype.h>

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

/* printf-like, routed through tty_tx so output stays on the same stream
 * as the monitor prompt and doesn't fight with the CP/M VT100 state. */
static void mon_printf(const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n > sizeof buf - 1) n = (int)sizeof buf - 1;
    for (int i = 0; i < n; i++) tty_tx((uint8_t)buf[i]);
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
            if (i == 8) tty_tx(' ');            /* extra mid-row gap */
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
        for (int i = 0; i < 16; i++) tty_tx((uint8_t)ascii[i]);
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
    uint8_t  buf[64];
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
    trace_printf("MON: D %04X..%04X (%d bytes)", write_addr, cur_addr, count);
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
    trace_printf("MON: X %s=%04X", name, val);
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
                            trace_printf("MON: N/K switches=%02X", val);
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

/* MON> M [Z80 | 8080 [NOP|TRAP]] — show or set the CPU personality.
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
        trace_printf("MON: M Z80");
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
        trace_printf("MON: M 8080 %s", newt == TRAP_TRAP ? "TRAP" : "NOP");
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
    trace_printf("MON: F %04X..%04X=%02X skipped=%d",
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
    trace_printf("MON: C %04X..%04X -> %04X skipped=%d",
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

    uint8_t pat[64];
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
    trace_printf("MON: W %04X..%04X -> %s", start, end, fname);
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
    trace_printf("MON: K switches=%02X", val);
}

/* Input a byte from an I/O port and display it. Reads are real — they
 * go through io_in and may have side effects (e.g. consuming a TTY byte). */
static void cmd_port_in(const char *p) {
    uint8_t port;
    const char *q;
    if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;
    if (*q != 0) { mon_puts("?\r\n"); return; }
    uint8_t v = io_in(port);
    mon_printf("port %02X -> %02X\r\n", (unsigned)port, (unsigned)v);
    trace_printf("MON: I %02X = %02X", port, v);
}

/* Output a byte to an I/O port. */
static void cmd_port_out(const char *p) {
    uint8_t port, val;
    const char *q;
    if (!parse_byte(p, &port, &q)) { mon_puts("?\r\n"); return; }
    if (!parse_byte(q, &val,  &q)) { mon_puts("?\r\n"); return; }
    while (*q == ' ' || *q == '\t') q++;
    if (*q != 0) { mon_puts("?\r\n"); return; }
    io_out(port, val);
    mon_printf("port %02X <- %02X\r\n", (unsigned)port, (unsigned)val);
    trace_printf("MON: O %02X = %02X", port, val);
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
static void cmd_speed(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) {
        if (g_config.cpu_speed_mhz <= 0) mon_puts("CPU speed: unlimited\r\n");
        else mon_printf("CPU speed: %d MHz\r\n", g_config.cpu_speed_mhz);
        return;
    }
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
    trace_printf("MON: V cpu_speed=%d", n);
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
        trace_printf("MON: Y - stopping trace");
        trace_close();
        return;
    }

    /* Rest of line is filename, verbatim (matches L/W convention). */
    const char *fname = p;
    if (trace_open(fname) != 0) {
        mon_puts("? cannot open trace file\r\n");
        return;
    }
    trace_printf("MON: Y %s starting trace", fname);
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

static void cmd_help(void) {
    mon_puts("Commands:\r\n");
    mon_puts("  G xxxx      run from hex address xxxx\r\n");
    mon_puts("  G           resume CPU from current PC\r\n");
    mon_puts("  R           reset (PC=0000)\r\n");
    mon_puts("  L <file>    load Intel HEX file into RAM\r\n");
    mon_puts("  E xxxx      examine byte at xxxx\r\n");
    mon_puts("  E           examine next byte\r\n");
    mon_puts("  E +nn       dump nn (decimal) bytes from current\r\n");
    mon_puts("  E xxxx +nn  dump nn (decimal) bytes from xxxx\r\n");
    mon_puts("  E ssss eeee dump inclusive range ssss..eeee\r\n");
    mon_puts("  D xxxx vv.. deposit bytes at xxxx (3-4 digit addr)\r\n");
    mon_puts("  D vv ..     deposit bytes at current+1 (1-2 digit)\r\n");
    mon_puts("  X           show CPU registers\r\n");
    mon_puts("  X reg val   set register (A, BC, IX, IM, A', AF', ...)\r\n");
    mon_puts("  T           single-step one instruction (needs 132-col window)\r\n");
    mon_puts("  T +nn       single-step nn (decimal) instructions\r\n");
    mon_puts("  N           interactive step (needs 132-col window)\r\n");
    mon_puts("  N xxxx      set PC=xxxx, then interactive step\r\n");
    mon_puts("  IRQ [nn]    raise maskable interrupt (data byte FF default)\r\n");
    mon_puts("  NMI         raise non-maskable interrupt (vector 0066)\r\n");
    mon_puts("  M           show CPU personality (Z80 / 8080)\r\n");
    mon_puts("  M Z80       Z80 personality\r\n");
    mon_puts("  M 8080 [NOP|TRAP]   8080 personality (default NOP)\r\n");
    mon_puts("  B           list breakpoints\r\n");
    mon_puts("  B xxxx      set breakpoint at xxxx\r\n");
    mon_puts("  B -xxxx     clear breakpoint at xxxx\r\n");
    mon_puts("  B -         clear all breakpoints\r\n");
    mon_puts("  F ssss eeee vv     fill range with byte\r\n");
    mon_puts("  C ssss eeee dddd   copy range to dddd\r\n");
    mon_puts("  S ssss eeee v..    search range for byte pattern\r\n");
    mon_puts("  W ssss eeee file   write range to Intel HEX\r\n");
    mon_puts("  I pp        input from port pp, show value\r\n");
    mon_puts("  O pp vv     output vv to port pp\r\n");
    mon_puts("  K           show CP-A DATA switches (port FF input)\r\n");
    mon_puts("  K vv        set DATA switches to vv\r\n");
    mon_puts("  P           list protected 1K blocks\r\n");
    mon_puts("  P xxxx      protect 1K block containing xxxx\r\n");
    mon_puts("  P -xxxx     unprotect block\r\n");
    mon_puts("  P -         unprotect all blocks\r\n");
    mon_puts("  U           disassemble one instruction at PC\r\n");
    mon_puts("  U xxxx      disassemble one instruction at xxxx\r\n");
    mon_puts("  U +nn       disassemble nn (decimal) instructions from PC\r\n");
    mon_puts("  U xxxx +nn  disassemble nn (decimal) instructions from xxxx\r\n");
    mon_puts("  U ssss eeee disassemble inclusive range\r\n");
    mon_puts("  Y           show trace status\r\n");
    mon_puts("  Y file      start tracing to file\r\n");
    mon_puts("  Y -         stop tracing\r\n");
    mon_puts("  V           show CPU clock speed\r\n");
    mon_puts("  V n         throttle CPU to n MHz (0 = unlimited)\r\n");
    mon_puts("  A           list registered S-100 cards and their ports\r\n");
    mon_puts("  CART        ask the sound-player what's loaded in its cart\r\n");
    mon_puts("  Q           quit emulator\r\n");
    mon_puts("  ? or H      this help\r\n");
}

/* List every registered S-100 card with the I/O ports it claims.
 * Output one line per card; the port list is contiguous-range-
 * collapsed (e.g., "02-05 08") so a card with many ports stays
 * readable. Memory ranges aren't shown today — no card uses them
 * yet; add when one does. */
static void cmd_cards(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != 0) { mon_puts("?\r\n"); return; }

    int n = s100_card_count();
    if (n == 0) { mon_puts("(no cards registered)\r\n"); return; }

    for (int i = 0; i < n; i++) {
        const s100_card_t *c = s100_card_at(i);
        mon_printf("  %-8s ports:", c->name ? c->name : "(unnamed)");

        int run_start = -1, last = -1, any = 0;
        for (int port = 0; port < 256; port++) {
            int owner = s100_port_owner((uint8_t)port);
            if (owner == i) {
                if (run_start < 0) { run_start = port; }
                last = port;
            } else if (run_start >= 0) {
                if (run_start == last) mon_printf(" %02X",        run_start);
                else                   mon_printf(" %02X-%02X",   run_start, last);
                run_start = -1; last = -1; any = 1;
            }
        }
        if (run_start >= 0) {
            if (run_start == last) mon_printf(" %02X",      run_start);
            else                   mon_printf(" %02X-%02X", run_start, last);
            any = 1;
        }
        if (!any) mon_puts(" (none)");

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

/* Full system reset. Drives the Z80 RESET line (PC=0, IFF cleared, IM 0)
 * and broadcasts reset to every registered S-100 card via its .reset
 * callback (see s100.h). Cards without a callback are skipped.
 * Note: RESET does NOT clear RAM or ROM contents — a real S-100 RESET
 * switch only pulses the CPU's RESET line. Matches the behaviour of
 * cpu.reset over the control protocol. */
static void system_reset(void) {
    cpu_reset(0x0000);
    s100_reset_all();
    trace_printf("MON: system reset, PC=0000");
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
        trace_printf("MON: L %s failed", fname);
        return;
    }
    if (!r.any_loaded) {
        mon_puts("? empty hex\r\n");
        trace_printf("MON: L %s — empty", fname);
        return;
    }
    mon_printf("Loaded %04X-%04X, %u bytes\r\n",
               r.first_addr, r.last_addr, (unsigned)r.bytes_loaded);
    if (r.skipped) {
        mon_printf("? %u bytes skipped (protected)\r\n",
                   (unsigned)r.skipped);
    }
    trace_printf("MON: L %s loaded=%u skipped=%u",
                 fname, (unsigned)r.bytes_loaded, (unsigned)r.skipped);
}

void monitor_enter(void) {
    char line[64];

    mon_puts("\r\n*** MONITOR ***\r\n");
    /* Halt-source banner. The personality drives the prefix (Z80 vs
     * 8080); if the halt was an 8080-mode opcode trap, also emit the
     * specific reason string and clear it (one-shot). */
    if (cpu_trap_reason[0]) {
        mon_printf("%s\r\n", cpu_trap_reason);
        cpu_trap_reason[0] = 0;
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

    for (;;) {
        mon_puts("MON> ");
        size_t n = mon_readline(line, sizeof line);
        if (n == 0 && line[0] == 0) {
            /* mon_readline returns 0 for an empty CR AND for a shutdown
             * signal (tty_rx returned 0 because tty_request_stop fired).
             * Distinguish: on shutdown, return from the monitor so main's
             * outer loop sees stop_flag and tears down cleanly. Otherwise
             * the empty line just re-prompts. */
            if (tty_stop_requested()) return;
            continue;
        }

        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;

        /* Keyword commands first — multi-letter forms that would
         * otherwise dispatch to a single-letter command (CART vs C,
         * IRQ vs I, NMI vs N). End of word is EOL, space, or tab. */
        {
            static const char KW[] = "CART";
            const char *q = p;
            int i = 0;
            while (KW[i] && q[i] && toupper((unsigned char)q[i]) == KW[i]) i++;
            if (KW[i] == 0 && (q[i] == 0 || q[i] == ' ' || q[i] == '\t')) {
                cmd_cart(q + i);
                continue;
            }
        }
        {
            static const char KW[] = "IRQ";
            const char *q = p;
            int i = 0;
            while (KW[i] && q[i] && toupper((unsigned char)q[i]) == KW[i]) i++;
            if (KW[i] == 0 && (q[i] == 0 || q[i] == ' ' || q[i] == '\t')) {
                cmd_irq(q + i);
                continue;
            }
        }
        {
            static const char KW[] = "NMI";
            const char *q = p;
            int i = 0;
            while (KW[i] && q[i] && toupper((unsigned char)q[i]) == KW[i]) i++;
            if (KW[i] == 0 && (q[i] == 0 || q[i] == ' ' || q[i] == '\t')) {
                cmd_nmi_raise();
                continue;
            }
        }
        /* M [args] — CPU personality. Single-letter prefix; require
         * the next character to be whitespace or EOL so we don't
         * shadow a future 2+ letter command starting with M. */
        if ((p[0] == 'M' || p[0] == 'm') &&
            (p[1] == 0 || p[1] == ' ' || p[1] == '\t')) {
            cmd_mode(p + 1);
            continue;
        }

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
        if (cmd == 'A') {
            cmd_cards(p);
            continue;
        }
        if (cmd == 'R') {
            /* R takes no argument. Reset the CPU and broadcast to
             * the S-100 cards, then stay at the monitor prompt — the
             * MON> prompt is the "stopped" state, like an IMSAI front
             * panel with STOP held. The user types G (or G xxxx) to
             * actually run from PC=0. Releasing the CPU here would
             * let it execute NOPs from 0x0000 until it hit the BIOS
             * vector and unintentionally launch whatever's there. */
            while (*p == ' ' || *p == '\t') p++;
            if (*p != 0) { mon_puts("?\r\n"); continue; }
            system_reset();
            continue;
        }
        if (cmd == 'L') {
            /* Filename is the rest of the line, preserved verbatim so
             * mixed-case paths survive. Empty filename → error. */
            cmd_load(p);
            continue;
        }
        if (cmd == 'E') {
            cmd_examine(p);
            continue;
        }
        if (cmd == 'D') {
            cmd_deposit(p);
            continue;
        }
        if (cmd == 'X') {
            cmd_regs(p);
            continue;
        }
        if (cmd == 'Y') {
            cmd_trace(p);
            continue;
        }
        if (cmd == 'V') {
            cmd_speed(p);
            continue;
        }
        if (cmd == 'T') {
            cmd_step(p);
            continue;
        }
        if (cmd == 'N') {
            cmd_nstep(p);
            continue;
        }
        if (cmd == 'B') {
            cmd_bp(p);
            continue;
        }
        if (cmd == 'F') {
            cmd_fill(p);
            continue;
        }
        if (cmd == 'C') {
            cmd_copy(p);
            continue;
        }
        if (cmd == 'S') {
            cmd_search(p);
            continue;
        }
        if (cmd == 'W') {
            cmd_write_hex(p);
            continue;
        }
        if (cmd == 'I') {
            cmd_port_in(p);
            continue;
        }
        if (cmd == 'O') {
            cmd_port_out(p);
            continue;
        }
        if (cmd == 'K') {
            cmd_switches(p);
            continue;
        }
        if (cmd == 'P') {
            cmd_protect(p);
            continue;
        }
        if (cmd == 'U') {
            cmd_unasm(p);
            continue;
        }
        if (cmd == '?' || cmd == 'H') {
            while (*p == ' ' || *p == '\t') p++;
            if (*p != 0) { mon_puts("?\r\n"); continue; }
            cmd_help();
            continue;
        }
        if (cmd == 'Q') {
            while (*p == ' ' || *p == '\t') p++;
            if (*p != 0) { mon_puts("?\r\n"); continue; }
            mon_puts("goodbye\r\n");
            trace_printf("MON: Q quit requested");
            emulator_request_exit();
            return;
        }
        if (cmd == 0) continue;                 /* blank line */
        mon_puts("?\r\n");
    }
}
