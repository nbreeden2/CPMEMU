#include "config.h"
#include "card_desc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

cpmemu_config_t g_config;

void log_status(const char *fmt, ...) {
    if (g_config.verbose < 1) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* ---- Diagnostics + key observers (cpmemu --dry-run) ------------------- */

static config_key_fn  g_key_obs;
static config_diag_fn g_diag_obs;

void config_set_observers(config_key_fn on_key, config_diag_fn on_diag) {
    g_key_obs  = on_key;
    g_diag_obs = on_diag;
}

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/') b = p + 1;
    return b;
}

/* Every parser message goes through here: printed as before ("<file>
 * line N: msg" or "config: msg") and handed to the --dry-run observer.
 * file NULL = not tied to a line. */
static void cfg_diag(int is_error, const char *file, int line,
                     const char *fmt, va_list ap) {
    char msg[512];
    vsnprintf(msg, sizeof msg, fmt, ap);
    size_t n = strlen(msg);
    while (n && (msg[n-1] == '\n' || msg[n-1] == '\r')) msg[--n] = 0;
    if (file && line > 0)
        fprintf(stderr, "%s line %d: %s\n", base_name(file), line, msg);
    else
        fprintf(stderr, "config: %s\n", msg);
    if (g_diag_obs) g_diag_obs(is_error, file, line, msg);
}

/* An error on a line of a config file. */
static void cfg_err(const char *file, int line, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    cfg_diag(1, file, line, fmt, ap);
    va_end(ap);
}

/* A message not tied to a line ("config: ..."); file may be NULL. */
static void cfg_note(int is_error, const char *file, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    cfg_diag(is_error, file, 0, fmt, ap);
    va_end(ap);
}

static char *dup_str(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

/* Strip leading/trailing whitespace in place. Returns the (possibly moved)
 * pointer into the original buffer. */
static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n-1] == ' ' || s[n-1] == '\t' ||
                 s[n-1] == '\r' || s[n-1] == '\n')) {
        s[--n] = 0;
    }
    return s;
}

/* Strip a trailing inline comment from a value or path: the first '#' or ';'
 * that follows whitespace begins a comment (matching the full-line comment
 * chars), so "off   # note" -> "off". Only a whitespace-preceded marker counts,
 * so a value that itself contains '#'/';' (e.g. "foo#bar") is left intact.
 * Cuts at the marker and drops the whitespace before it. Modifies in place. */
static void strip_inline_comment(char *s) {
    for (char *p = s; *p; p++) {
        if ((*p == '#' || *p == ';') &&
            p != s && (p[-1] == ' ' || p[-1] == '\t')) {
            while (p > s && (p[-1] == ' ' || p[-1] == '\t')) p--;
            *p = 0;
            return;
        }
    }
}

static int ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

/* Parse an on/off boolean from a CNF value. Accepts the common
 * spellings so users don't have to remember which one we picked.
 * Returns 0 on success (out is set to 0 or 1), -1 if val is none
 * of the recognized forms. */
static int parse_on_off(const char *val, int *out) {
    if (ieq(val, "on") || ieq(val, "yes") || ieq(val, "true") ||
        strcmp(val, "1") == 0) { *out = 1; return 0; }
    if (ieq(val, "off") || ieq(val, "no") || ieq(val, "false") ||
        strcmp(val, "0") == 0) { *out = 0; return 0; }
    return -1;
}

static int is_abs_path(const char *p) {
    if (!p || !*p) return 0;
    if (p[0] == '\\' || p[0] == '/') return 1;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
        p[1] == ':') return 1;
    return 0;
}

/* Return a newly-allocated absolute path. If `val` is already absolute we
 * just dup it; otherwise it's resolved against the directory portion of
 * `cnf_path` so relative ROM= paths work regardless of CWD. */
#ifndef _WIN32
/* Linux (LINUX_PORT.md section 6.3): a profile written on Windows may say
 * ..\rom\x.hex. Every key the descriptor table marks as a path gets its
 * backslashes turned into slashes. Other values (which may hold escapes
 * such as \r) are left alone. */
static int is_path_key(const char *key) {
    for (int i = 0; i < card_desc_count(); i++) {
        const card_desc_t *d = card_desc_at(i);
        for (int k = 0; k < d->n_keys; k++)
            if (d->keys[k].type == KT_PATH && strcasecmp(key, d->keys[k].key) == 0)
                return 1;
    }
    return 0;
}
#endif

static char *resolve_path(const char *cnf_path, const char *val) {
    if (is_abs_path(val)) return dup_str(val);

    const char *sep = NULL;
    for (const char *p = cnf_path; *p; p++) {
        if (*p == '\\' || *p == '/') sep = p;
    }
    if (!sep) return dup_str(val);          /* cnf has no dir component */

    size_t dirlen = (size_t)(sep - cnf_path) + 1;
    size_t vlen = strlen(val);
    char *out = (char *)malloc(dirlen + vlen + 1);
    if (!out) return NULL;
    memcpy(out, cnf_path, dirlen);
    memcpy(out + dirlen, val, vlen + 1);
    return out;
}

static int parse_hex16(const char *s, uint16_t *out) {
    /* Accept plain 1-4 hex digits, optional 0x prefix. */
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    uint32_t v = 0;
    int ndig = 0;
    while (*s) {
        int d;
        if (*s >= '0' && *s <= '9')      d = *s - '0';
        else if (*s >= 'A' && *s <= 'F') d = *s - 'A' + 10;
        else if (*s >= 'a' && *s <= 'f') d = *s - 'a' + 10;
        else return 0;
        v = (v << 4) | (uint32_t)d;
        if (v > 0xFFFF) return 0;
        ndig++;
        s++;
    }
    if (ndig == 0) return 0;
    *out = (uint16_t)v;
    return 1;
}

int config_path_next_to_exe(char *buf, unsigned bufsz) {
    DWORD n = GetModuleFileNameA(NULL, buf, bufsz);
    if (n == 0 || n >= bufsz) return 1;
    /* Find last separator and replace the exe filename with CPMEMU.CNF. */
    char *sep = NULL;
    for (char *p = buf; *p; p++) if (*p == '\\' || *p == '/') sep = p;
    if (!sep) return 1;
    const char *tail = "CPMEMU.CNF";
    size_t dirlen = (size_t)(sep - buf) + 1;
    if (dirlen + strlen(tail) + 1 > bufsz) return 1;
    strcpy(sep + 1, tail);
    return 0;
}

int config_path_for_profile(const char *name, char *buf, unsigned bufsz) {
    if (!name || !*name) return 1;
    DWORD n = GetModuleFileNameA(NULL, buf, bufsz);
    if (n == 0 || n >= bufsz) return 1;
    /* Replace the exe filename with "profiles\<name>.cnf". */
    char *sep = NULL;
    for (char *p = buf; *p; p++) if (*p == '\\' || *p == '/') sep = p;
    if (!sep) return 1;
    size_t dirlen   = (size_t)(sep - buf) + 1;
    size_t name_len = strlen(name);
    /* "profiles\" + name + ".cnf" + NUL */
    size_t need = dirlen + 9 + name_len + 4 + 1;
    if (need > bufsz) return 1;
    char *p = buf + dirlen;
    memcpy(p, "profiles" PLAT_SEP_S, 9); p += 9;
    memcpy(p, name, name_len);  p += name_len;
    memcpy(p, ".cnf", 4);       p += 4;
    *p = 0;
    return 0;
}

void config_free(void) {
    free(g_config.rom_path);
    free(g_config.dazzler_host);
    free(g_config.frontpanel_host);
    free(g_config.diskview_host);
    free(g_config.sio_backend_spec);
    free(g_config.con_aux_spec);
    for (int i = 0; i < CFG_UART_INSTANCES; i++) {
        free(g_config.sio2[i].cha_spec);
        free(g_config.sio2[i].chb_spec);
        free(g_config.sio88[i].cha_spec);
        free(g_config.sio88[i].chb_spec);
    }
    free(g_config.tuart0a_spec);
    free(g_config.tuart1a_spec);
    free(g_config.tuart1b_spec);
    free(g_config.cfdc_disks_dir);
    for (int i = 0; i < 4; i++) free(g_config.cfdc_drive_path[i]);
    free(g_config.cfdc_state_file);
    free(g_config.tarbell_disks_dir);
    for (int i = 0; i < 4; i++) free(g_config.tarbell_drive_path[i]);
    free(g_config.tarbell_state_file);
    free(g_config.wdi_disks_dir);
    free(g_config.sdi_host);
    free(g_config.vio_rom_path);
    free(g_config.vio_host);
    free(g_config.vdm_host);
    free(g_config.cuts_tape[0]);
    free(g_config.cuts_tape[1]);
    free(g_config.cuts_tapes_dir);
    free(g_config.d7a_host);
    free(g_config.sound_host);
    free(g_config.sound_cart);
    free(g_config.sound_midi_backend_spec);
    free(g_config.ptr300_backend_spec);
    free(g_config.disks_root);
    free(g_config.fif_local_diskmap);
    free(g_config.fif_host);
    for (int i = 0; i < 4; i++) free(g_config.dcdd_drive_path[i]);
    free(g_config.dcdd_path_prefix);
    free(g_config.dcdd_state_file);
    memset(&g_config, 0, sizeof g_config);
}

/* Default disks_root: <exe_dir>/disks. Allocated with malloc; caller
 * frees via config_free. NULL on failure (GetModuleFileName error). */
static char *default_disks_root(void) {
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, sizeof buf);
    if (n == 0 || n >= sizeof buf) return NULL;
    char *sep = NULL;
    for (char *p = buf; *p; p++) if (*p == '\\' || *p == '/') sep = p;
    if (!sep) return NULL;
    const char *tail = "disks";
    size_t dirlen = (size_t)(sep - buf) + 1;
    size_t taillen = strlen(tail);
    char *out = (char *)malloc(dirlen + taillen + 1);
    if (!out) return NULL;
    memcpy(out, buf, dirlen);
    memcpy(out + dirlen, tail, taillen + 1);
    return out;
}

/* Case-insensitive "does s start with this word, followed by space/end?". */
static int starts_with_iword(const char *s, const char *word) {
    while (*word) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*word)) return 0;
        s++; word++;
    }
    return *s == 0 || *s == ' ' || *s == '\t';
}

#define CONFIG_MAX_INCLUDE_DEPTH 8

/* Forward declaration so parse_one can recurse on INCLUDE. */
static int parse_one(const char *path, int depth);

/* Disk-controller exclusivity. Only one of FIF / DCDD / CFDC (and any
 * future disk controller) may be active at a time. We record the parse
 * order in which each was last enabled (a monotonic counter that spans
 * INCLUDE files) so the LAST one enabled wins; resolve_disk_controllers
 * enforces it once parsing is done. Order 0 = "not explicitly enabled"
 * (left on only by a legacy default); those are dropped silently, while
 * overriding an explicitly-enabled controller prints a warning. */
static int g_disk_seq;
static int g_fif_order, g_dcdd_order, g_cfdc_order, g_tarbell_order;

static void resolve_disk_controllers(void) {
    struct { const char *name; int *en; int order; } c[] = {
        { "FIF",  &g_config.fif_enabled,  g_fif_order  },
        { "DCDD", &g_config.dcdd_enabled, g_dcdd_order },
        { "CFDC", &g_config.cfdc_enabled, g_cfdc_order },
        { "TARBELL", &g_config.tarbell_enabled, g_tarbell_order },
    };
    const int n = (int)(sizeof c / sizeof c[0]);

    /* Winner = the enabled controller set latest (highest order). If no
     * enabled controller was set explicitly (all orders 0), leave things
     * as they are - exclusivity only engages once one is actually chosen. */
    int win = -1, win_order = 0;
    for (int i = 0; i < n; i++)
        if (*c[i].en && c[i].order > win_order) { win = i; win_order = c[i].order; }
    if (win < 0) return;

    for (int i = 0; i < n; i++) {
        if (i == win || !*c[i].en) continue;
        if (c[i].order > 0)
            cfg_note(0, NULL,
                "%s turned off - %s is the active disk controller "
                "(only one at a time)\n", c[i].name, c[win].name);
        *c[i].en = 0;
    }
}

/* ---- Card instances and jumpered bases (PROFILE_EDITOR.md section 7) ---- */

/* Decimal baud throttle, 0..1000000 (0 = unthrottled). */
static int parse_baud(const char *key, const char *val,
                      const char *path, int lineno, int *out) {
    char *end;
    long n = strtol(val, &end, 10);
    while (*end == ' ' || *end == '\t') end++;
    if (*end != 0 || n < 0 || n > 1000000) {
        cfg_err(path, lineno, "bad %s '%s' "
                        "(want 0..1000000, 0=unthrottled)\n", key, val);
        return 0;
    }
    *out = (int)n;
    return 1;
}

/* A <card>_BASE value: hex 00-FF that the board's jumpers can produce
 * (its descriptor says the strap granularity and port span). */
static int parse_card_base(const char *card_id, const char *key,
                           const char *val, const char *path, int lineno,
                           uint8_t *out) {
    uint16_t v;
    if (!parse_hex16(val, &v) || v > 0xFF) {
        cfg_err(path, lineno, "bad %s '%s' (want hex 00-FF)\n", key, val);
        return 0;
    }
    const card_desc_t *d = card_desc_find(card_id);
    const char *why = d ? card_desc_base_problem(d, v) : NULL;
    if (why) {
        cfg_err(path, lineno, "bad %s %02X: %s\n", key, v, why);
        return 0;
    }
    *out = (uint8_t)v;
    return 1;
}

/* ---- Serial channel attachments (COMPANIONS.md section 4.1) ----------- */

static const char *const g_dev_names[] = {
    "none", "tek", "terminal", "plotter", "printer", "midi", "serial"
};
#define N_DEV_NAMES ((int)(sizeof g_dev_names / sizeof g_dev_names[0]))

const char *config_device_name(int dev) {
    return (dev >= 0 && dev < N_DEV_NAMES) ? g_dev_names[dev] : "none";
}

/* A <channel>_DEVICE value. */
static int parse_device(const char *key, const char *val,
                        const char *path, int lineno, int *out) {
    for (int i = 0; i < N_DEV_NAMES; i++)
        if (ieq(val, g_dev_names[i])) { *out = i; return 1; }
    cfg_err(path, lineno, "bad %s '%s' (use none, tek, terminal, plotter, "
            "printer, midi or serial)\n", key, val);
    return 0;
}

/* A <channel>_AUTOSTART value. */
static int parse_autostart(const char *key, const char *val,
                           const char *path, int lineno, int *out) {
    if (parse_on_off(val, out) == 0) return 1;
    cfg_err(path, lineno, "bad %s '%s' "
            "(use on/off, yes/no, true/false, 1/0)\n", key, val);
    return 0;
}

/* The two-channel serial card families. Instance names come from the
 * descriptors, so SIO2B / SIO88C etc. are whatever card_desc.c lists. */
static const struct { const char *id; cfg_uart_card_t *cards; } g_uart_fam[] = {
    { "SIO2",  g_config.sio2  },
    { "SIO88", g_config.sio88 },
};

/* Handle "<instance><suffix>" keys of the serial card families: the
 * instance name alone (on/off), _CHA, _CHB, _CHA_BAUD, _CHB_BAUD, _BASE.
 * Returns 1 if the key belongs here (setting *err on a bad value), 0 if
 * it is some other key. */
static int uart_instance_key(const char *key, const char *val,
                             const char *path, int lineno, int *err) {
    for (int f = 0; f < (int)(sizeof g_uart_fam / sizeof g_uart_fam[0]); f++) {
        const card_desc_t *d = card_desc_find(g_uart_fam[f].id);
        if (!d) continue;
        for (int i = 0; i < d->n_inst && i < CFG_UART_INSTANCES; i++) {
            const char *nm = d->inst[i].name;
            size_t n = strlen(nm);
            if (_strnicmp(key, nm, n) != 0) continue;
            const char *suf = key + n;
            cfg_uart_card_t *c = &g_uart_fam[f].cards[i];
            if (ieq(suf, "")) {
                if (parse_on_off(val, &c->enabled) != 0) {
                    cfg_err(path, lineno, "bad %s '%s' "
                            "(use on/off, yes/no, true/false, 1/0)\n", key, val);
                    *err = 1;
                }
            } else if (ieq(suf, "_CHA")) {
                free(c->cha_spec);
                c->cha_spec = dup_str(val);
            } else if (ieq(suf, "_CHB")) {
                free(c->chb_spec);
                c->chb_spec = dup_str(val);
            } else if (ieq(suf, "_CHA_BAUD")) {
                if (!parse_baud(key, val, path, lineno, &c->cha_baud)) *err = 1;
            } else if (ieq(suf, "_CHB_BAUD")) {
                if (!parse_baud(key, val, path, lineno, &c->chb_baud)) *err = 1;
            } else if (ieq(suf, "_CHA_DEVICE")) {
                if (!parse_device(key, val, path, lineno, &c->cha_att.device)) *err = 1;
            } else if (ieq(suf, "_CHB_DEVICE")) {
                if (!parse_device(key, val, path, lineno, &c->chb_att.device)) *err = 1;
            } else if (ieq(suf, "_CHA_AUTOSTART")) {
                if (!parse_autostart(key, val, path, lineno, &c->cha_att.autostart)) *err = 1;
            } else if (ieq(suf, "_CHB_AUTOSTART")) {
                if (!parse_autostart(key, val, path, lineno, &c->chb_att.autostart)) *err = 1;
            } else if (ieq(suf, "_BASE")) {
                if (parse_card_base(d->id, key, val, path, lineno, &c->base))
                    c->base_set = 1;
                else
                    *err = 1;
            } else {
                continue;       /* "SIO2" + "B_CHA": try the next instance */
            }
            return 1;
        }
    }
    return 0;
}

/* After parsing: every enabled serial card needs a base (SIO2C/SIO2D have
 * no default), and two cards of one family can't share a base - the
 * emulator models them as one board per base. Returns 0 if all is well. */
static int check_uart_instances(void) {
    int bad = 0;
    for (int f = 0; f < (int)(sizeof g_uart_fam / sizeof g_uart_fam[0]); f++) {
        const card_desc_t *d = card_desc_find(g_uart_fam[f].id);
        if (!d) continue;
        int seen[256];
        for (int p = 0; p < 256; p++) seen[p] = -1;
        for (int i = 0; i < d->n_inst && i < CFG_UART_INSTANCES; i++) {
            if (!g_uart_fam[f].cards[i].enabled) continue;
            int base = card_desc_effective_base(d, i);
            if (base < 0) {
                cfg_note(1, NULL, "%s is on but has no %s_BASE "
                        "(no default for this card)\n",
                        d->inst[i].name, d->inst[i].name);
                bad = 1;
                continue;
            }
            if (seen[base] >= 0) {
                cfg_note(1, NULL, "%s and %s are both at base %02X\n",
                        d->inst[seen[base]].name, d->inst[i].name, base);
                bad = 1;
            }
            seen[base] = i;
        }
    }
    return bad;
}

/* The TU-ART instance a TUARTxx / TUARTxx_CHA key names. */
static void tuart_fields(const char *key, int **en, char ***spec) {
    if (_strnicmp(key, "TUART0A", 7) == 0) { *en = &g_config.tuart0a_enabled; *spec = &g_config.tuart0a_spec; }
    else if (_strnicmp(key, "TUART1A", 7) == 0) { *en = &g_config.tuart1a_enabled; *spec = &g_config.tuart1a_spec; }
    else { *en = &g_config.tuart1b_enabled; *spec = &g_config.tuart1b_spec; }
}

int config_instance_base(const char *name) {
    for (int f = 0; f < (int)(sizeof g_uart_fam / sizeof g_uart_fam[0]); f++) {
        const card_desc_t *d = card_desc_find(g_uart_fam[f].id);
        int i = d ? card_desc_inst_index(d, name) : -1;
        if (i >= 0 && i < CFG_UART_INSTANCES)
            return g_uart_fam[f].cards[i].base_set ? g_uart_fam[f].cards[i].base : -1;
    }
    if (_stricmp(name, "DAZZLER") == 0)
        return g_config.dazzler_base_set ? g_config.dazzler_base : -1;
    /* These always hold a value (config_load seeds the defaults). */
    if (_stricmp(name, "D7A") == 0)        return g_config.d7a_port_base;
    if (_stricmp(name, "SOUND") == 0)      return g_config.sound_port;
    if (_stricmp(name, "SOUND_MIDI") == 0) return g_config.sound_midi_port;
    if (_stricmp(name, "PTR300") == 0)     return g_config.ptr300_port;
    if (_stricmp(name, "VDM") == 0)        return g_config.vdm_port;
    if (_stricmp(name, "VDM_KBD") == 0)    return g_config.vdm_kbd_port;
    if (_stricmp(name, "TARBELL") == 0)    return g_config.tarbell_base;
    if (_stricmp(name, "CUTS") == 0)       return g_config.cuts_port;
    return -1;
}

/* Append one "#:" line's text to g_config.welcome, with CRLF. */
static void welcome_add(const char *text) {
    size_t old = g_config.welcome ? strlen(g_config.welcome) : 0;
    size_t add = strlen(text);
    char *p = realloc(g_config.welcome, old + add + 3);
    if (!p) return;
    memcpy(p + old, text, add);
    memcpy(p + old + add, "\r\n", 3);
    g_config.welcome = p;
}

int config_load(const char *path) {
    free(g_config.welcome);
    g_config.welcome = NULL;
    g_config.control_port = 13760;  /* default; overridden by CNF */
    g_config.sound_port   = 0xB0;   /* default; overridden by CNF */
    g_config.ptr300_port  = 0xF6;   /* default; overridden by CNF */
    g_config.ptr300_enabled = -1;   /* no PTR300 key yet */
    g_config.frontpanel_enabled = 0;
    g_config.frontpanel_model   = 0;    /* imsai */
    g_config.frontpanel_port    = 0;    /* 13785 */
    g_config.frontpanel_fps     = 30;
    g_config.tuart0a_enabled = g_config.tuart1a_enabled = g_config.tuart1b_enabled = 0;
    g_disk_seq = 0;
    g_fif_order = g_dcdd_order = g_cfdc_order = g_tarbell_order = 0;
    g_config.fif_enabled     = 0;        /* off unless a FIF = line picks a backend */
    g_config.fif_specified   = 0;
    g_config.fif_backend     = FIF_BACKEND_INTERNAL; /* meaningful once specified */
    g_config.fif_local_diskmap = NULL;   /* default resolved at init if unset */
    g_config.fif_host        = NULL;     /* NULL = 127.0.0.1 */
    g_config.fif_port        = 0;        /* 0 = 13740 */
    /* Every card is OFF by default; a profile (or CPMEMU.CNF) must
     * explicitly enable what it needs. This keeps the shipped .cnf
     * files the single, complete source of truth for a machine's card
     * set, and avoids surprises from cards silently on. */
    g_config.mmu_enabled     = 0;
    g_config.rtc_enabled     = 0;
    g_config.dcdd_enabled    = 0;
    g_config.dazzler_enabled = 0;
    g_config.sound_enabled   = 0;
    g_config.sound_midi_enabled = 0;      /* opt-in: MIDI section unstuffed */
    g_config.sound_midi_port    = 0xB2;   /* B2 = ctrl/status, B3 = data */
    g_config.sound_midi_baud    = 31250;  /* MIDI rate; 0 = unthrottled */
    g_config.cpa_enabled     = 0;
    g_config.apu_enabled     = 0;
    for (int i = 0; i < CFG_UART_INSTANCES; i++) {
        g_config.sio2[i].enabled  = g_config.sio2[i].base_set  = 0;
        g_config.sio88[i].enabled = g_config.sio88[i].base_set = 0;
    }
    g_config.dazzler_base_set = 0;
    g_config.cfdc_enabled    = 0;
    g_config.tarbell_enabled = 0;        /* off by default; opt-in via TARBELL=on */
    g_config.tarbell_base    = 0xF8;
    g_config.tarbell_rom     = 1;        /* the boot PROM is fitted */
    g_config.wdi_enabled     = 0;        /* off by default; opt-in via WDI=on */
    g_config.sdi_enabled     = 0;        /* off by default; opt-in via SDI=on */
    g_config.sdi_host        = NULL;     /* no external display unless SDI_HOST set */
    g_config.sdi_port_tcp    = 0;        /* card code falls back to 13752 */
    g_config.sdi_48ktp       = 0;        /* 0 = SDI scans main memory (no 48KTP) */
    g_config.vio_enabled     = 0;        /* off by default; opt-in via VIO=on */
    g_config.vio_base        = 0xF000;   /* the firmware is assembled for F000 */
    g_config.vio_rom_path    = NULL;     /* NULL = <exe_dir>/rom/viofm1.hex */
    g_config.vio_host        = NULL;     /* no vio-display unless VIO_HOST set */
    g_config.vio_port_tcp    = 0;        /* card code falls back to 13758 */
    g_config.vdm_enabled     = 0;        /* off by default; opt-in via VDM=on */
    g_config.vdm_base        = 0xCC00;   /* the "standard" settings (MAN) */
    g_config.vdm_port        = 0xC8;
    g_config.vdm_video       = 0;        /* MAN's test settings: SW2, SW3, */
    g_config.vdm_cursor      = 0;        /* SW5, SW6 on */
    g_config.vdm_control     = 0;
    g_config.vdm_charset     = 0;        /* MCM6574 */
    g_config.vdm_kbd         = 1;        /* the keyboard comes with the card */
    g_config.vdm_kbd_port    = 0x04;     /* z80pack's 88-PIO at 04/05 */
    g_config.vdm_kbd_bs_del  = 0;        /* Backspace sends 08 */
    g_config.vdm_host        = NULL;     /* no vdm-display unless VDM_HOST set */
    g_config.vdm_port_tcp    = 0;        /* card code falls back to 13759 */
    g_config.cuts_enabled    = 0;        /* off by default; opt-in via CUTS=on */
    g_config.cuts_port       = 0xFA;     /* the factory setting (CMAN III-1) */
    g_config.cuts_fast       = 0;        /* real 1200 / 300 bps */
    g_config.d7a_enabled     = 0;        /* off by default; opt-in via CNF */
    g_config.d7a_port_base   = 0x18;     /* cromemcosim default wiring */
    g_config.d7a_host        = NULL;     /* card code falls back to 127.0.0.1 */
    g_config.d7a_port_tcp    = 0;        /* card code falls back to 13753 */
    g_config.d7a_dig_in_default = 0x00;

    int rc = parse_one(path, 0);
    if (rc == 1) {
        /* Top-level file not found - apply defaults for fields whose
         * "unset" value differs from zero. */
        g_config.disks_root = default_disks_root();
    }
    /* Enforce "only one disk controller" now that every file (and its
     * INCLUDEs) has been parsed. */
    resolve_disk_controllers();
    /* DISKVIEW only works with disk work done inside cpmemu (10.1). */
    if (g_config.diskview_enabled && config_diskview_blocked())
        cfg_note(0, NULL, "DISKVIEW is on but not used: %s\n",
                 config_diskview_blocked());
    /* A disk timing key that can't act (10.1). */
    if (g_config.fif_timing && config_fif_timing_blocked())
        cfg_note(0, NULL, "FIF_TIMING is on but not used: %s\n",
                 config_fif_timing_blocked());
    if (rc == 0 && check_uart_instances()) rc = -1;
    return rc;
}

/* DISK_DISPLAY.md 10.1: why the disk activity display can't be used with
 * this config, or NULL when it can. Checked whether DISKVIEW is on or not,
 * so the profile editor can grey the card out before it is switched on. */
const char *config_diskview_blocked(void) {
    int fif_int = g_config.fif_enabled && g_config.fif_backend == FIF_BACKEND_INTERNAL;
    if (fif_int || g_config.dcdd_enabled || g_config.cfdc_enabled || g_config.wdi_enabled ||
        g_config.tarbell_enabled)
        return NULL;
    if (g_config.fif_enabled)
        return "FIF = fdcserver: use fdcServer's own window and Timing switch";
    return "no disk controller (it needs FIF = internal, DCDD, CFDC or TARBELL)";
}

/* 10.1: FIF timing is cpmemu's only with FIF = internal. */
const char *config_fif_timing_blocked(void) {
    if (g_config.fif_enabled && g_config.fif_backend == FIF_BACKEND_FDCSERVER)
        return "FIF = fdcserver: use fdcServer's own Timing switch";
    if (!g_config.fif_enabled)
        return "no FIF is fitted";
    return NULL;
}

static int parse_one(const char *path, int depth) {
    if (depth > CONFIG_MAX_INCLUDE_DEPTH) {
        cfg_note(1, path, "include depth limit (%d) exceeded at '%s'\n",
                CONFIG_MAX_INCLUDE_DEPTH, path);
        return -1;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        return 1;
    }

    char line[1024];
    int lineno = 0;
    int had_error = 0;

    /* Track whether this specific file contains *only* DCDD-related
     * keys. If yes, MON> DCDD MOUNT/UNMOUNT may safely rewrite it
     * (wholesale rewrite would lose any other content). If mixed
     * (e.g. altair.cnf with DCDD entries alongside ROM= or [SIO88]),
     * persistence is disabled for that file. Pure-comments / empty
     * files count as DCDD-only - we still take the first one that
     * has any DCDD content. */
    int file_dcdd_keys = 0;
    int file_cfdc_keys = 0;
    int file_tarbell_keys = 0;
    int file_other_keys = 0;

    /* Active INI section as a key prefix (e.g. "SIO2_"). Empty when
     * outside any section. Updated when a "[name]" header is seen.
     * Bare keys inside a section get the prefix prepended before the
     * dispatch chain runs; fully-qualified keys (already starting with
     * the prefix) pass through unchanged so legacy flat CNFs still
     * parse correctly even when wrapped in a section header. */
    char section_prefix[64] = "";

    while (fgets(line, sizeof line, f)) {
        lineno++;
        char *s = trim(line);
        /* "#:" lines are the profile's welcome text: kept verbatim (one
         * space after the marker dropped), a bare "#:" is a blank line.
         * To anything else, older cpmemu included, they are comments. */
        if (s[0] == '#' && s[1] == ':') {
            welcome_add(s[2] == ' ' ? s + 3 : s + 2);
            continue;
        }
        if (*s == 0 || *s == '#' || *s == ';') continue;

        /* INCLUDE <relative-or-absolute path>: pull in another CNF
         * file as if its contents were spliced in here. Path is
         * resolved relative to this file's directory. Section prefix
         * carries through - included files inherit the parent's
         * active section unless they set their own. */
        if (starts_with_iword(s, "INCLUDE")) {
            char *arg = trim(s + 7);
            strip_inline_comment(arg);   /* allow "INCLUDE base.cnf  # note" */
            if (*arg == 0) {
                cfg_err(path, lineno, "INCLUDE needs a path\n");
                had_error = 1; continue;
            }
            char *resolved = resolve_path(path, arg);
            if (!resolved) {
                cfg_err(path, lineno, "cannot resolve INCLUDE path '%s'\n", arg);
                had_error = 1; continue;
            }
            int rc = parse_one(resolved, depth + 1);
            if (rc == 1) {
                cfg_err(path, lineno, "INCLUDE file not found: %s\n", resolved);
                had_error = 1;
            } else if (rc < 0) {
                had_error = 1;
            }
            free(resolved);
            continue;
        }

        /* Section header: [NAME] sets section_prefix to "NAME_".
         * [] (empty) clears it. Any text after the closing bracket on
         * the same line is treated as a comment-style trailing tag. */
        if (*s == '[') {
            char *close = strchr(s, ']');
            if (!close) {
                cfg_err(path, lineno, "unterminated [section]\n");
                had_error = 1; continue;
            }
            *close = 0;
            char *name = trim(s + 1);
            if (*name == 0) {
                section_prefix[0] = 0;
                continue;
            }
            size_t len = strlen(name);
            if (len + 2 > sizeof section_prefix) {
                cfg_err(path, lineno, "section name too long\n");
                had_error = 1; continue;
            }
            for (size_t i = 0; i < len; i++) {
                section_prefix[i] = (char)toupper((unsigned char)name[i]);
            }
            section_prefix[len]     = '_';
            section_prefix[len + 1] = 0;
            continue;
        }

        char *eq = strchr(s, '=');
        if (!eq) {
            cfg_err(path, lineno, "no '='\n");
            had_error = 1; continue;
        }
        *eq = 0;
        char *raw_key = trim(s);
        char *val     = trim(eq + 1);
        strip_inline_comment(val);   /* allow "KEY = value  # comment" */

        /* Apply the section prefix to bare keys. A key that already
         * starts with the active prefix passes through unchanged so
         * fully-qualified keys keep working inside or outside their
         * section (lenient — legacy CNFs survive section migration). */
        char key_buf[128];
        char *key;
        size_t plen = strlen(section_prefix);
        if (plen > 0) {
            int already_prefixed = 1;
            for (size_t i = 0; i < plen; i++) {
                if (toupper((unsigned char)raw_key[i]) != section_prefix[i]) {
                    already_prefixed = 0;
                    break;
                }
            }
            if (already_prefixed) {
                key = raw_key;
            } else {
                size_t klen = strlen(raw_key);
                if (plen + klen + 1 > sizeof key_buf) {
                    cfg_err(path, lineno, "key '%s' too long with section prefix\n", raw_key);
                    had_error = 1; continue;
                }
                memcpy(key_buf, section_prefix, plen);
                memcpy(key_buf + plen, raw_key, klen + 1);
                key = key_buf;
            }
        } else {
            key = raw_key;
        }

        if (g_key_obs) g_key_obs(key, val, path, lineno, section_prefix);
#ifndef _WIN32
        if (is_path_key(key)) plat_fix_path(val);
#endif

        /* Bucket the key for "is this file DCDD-only?" safety. The
         * persist function refuses to rewrite a file that mixes
         * [DCDD] entries with anything else. */
        if (ieq(key, "DCDD_PATH") || ieq(key, "DCDD_DRIVE_A") ||
            ieq(key, "DCDD_DRIVE_B") || ieq(key, "DCDD_DRIVE_C") ||
            ieq(key, "DCDD_DRIVE_D") || ieq(key, "DCDD_READONLY")) {
            file_dcdd_keys++;
        } else if (ieq(key, "CFDC_DISKS_DIR") || ieq(key, "CFDC_DRIVE_A") ||
                   ieq(key, "CFDC_DRIVE_B") || ieq(key, "CFDC_DRIVE_C") ||
                   ieq(key, "CFDC_DRIVE_D")) {
            file_cfdc_keys++;
        } else if (ieq(key, "TARBELL_DISKS_DIR") || ieq(key, "TARBELL_DRIVE_A") ||
                   ieq(key, "TARBELL_DRIVE_B") || ieq(key, "TARBELL_DRIVE_C") ||
                   ieq(key, "TARBELL_DRIVE_D")) {
            file_tarbell_keys++;
        } else {
            file_other_keys++;
        }

        if (ieq(key, "ROM")) {
            free(g_config.rom_path);
            g_config.rom_path = resolve_path(path, val);
        } else if (ieq(key, "AUTOSTART")) {
            uint16_t a;
            if (!parse_hex16(val, &a)) {
                cfg_err(path, lineno, "bad AUTOSTART value '%s'\n", val);
                had_error = 1; continue;
            }
            g_config.autostart = a;
            g_config.has_autostart = 1;
        } else if (ieq(key, "RAM_POWERON")) {
            if      (ieq(val, "zero"))   g_config.ram_poweron_random = 0;
            else if (ieq(val, "random")) g_config.ram_poweron_random = 1;
            else {
                cfg_err(path, lineno, "bad RAM_POWERON '%s' (use zero or random)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "RAM_SEED")) {
            char *end;
            unsigned long long n = strtoull(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || end == val || n > 2147483647ull) {
                cfg_err(path, lineno, "bad RAM_SEED '%s' (use 0-2147483647)\n", val);
                had_error = 1; continue;
            }
            g_config.ram_seed = (uint32_t)n;
            g_config.ram_seed_set = 1;
        } else if (ieq(key, "SWITCHES")) {
            uint16_t s;
            if (!parse_hex16(val, &s) || s > 0xFF) {
                cfg_err(path, lineno, "bad SWITCHES value '%s' "
                        "(want a 2-hex-digit byte 00-FF)\n", val);
                had_error = 1; continue;
            }
            g_config.startup_switches = (uint8_t)s;
            g_config.has_startup_switches = 1;
        } else if (ieq(key, "CONTROL_PORT")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 65535) {
                cfg_err(path, lineno, "bad CONTROL_PORT '%s'\n", val);
                had_error = 1; continue;
            }
            g_config.control_port = (uint16_t)n;
        } else if (ieq(key, "CPU")) {
            if      (ieq(val, "Z80"))       { g_config.cpu_personality = 0; g_config.cpu_trap_mode = 0; }
            else if (ieq(val, "8080"))      { g_config.cpu_personality = 1; g_config.cpu_trap_mode = 0; }
            else if (ieq(val, "8080-NOP"))  { g_config.cpu_personality = 1; g_config.cpu_trap_mode = 0; }
            else if (ieq(val, "8080-TRAP")) { g_config.cpu_personality = 1; g_config.cpu_trap_mode = 1; }
            else {
                cfg_err(path, lineno, "bad CPU '%s' "
                                "(want Z80, 8080, 8080-NOP, or 8080-TRAP)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "CPU_SPEED")) {
            /* Integer MHz, 0 = unlimited. */
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 1000) {
                cfg_err(path, lineno, "bad CPU_SPEED '%s' "
                                "(use 0=unlimited, else MHz 1-1000)\n", val);
                had_error = 1; continue;
            }
            g_config.cpu_speed_mhz = (int)n;
        } else if (ieq(key, "CATCHUP_MS")) {
            /* Throttle catch-up cap in ms. 0 = disabled (always catch up). */
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 60000) {
                cfg_err(path, lineno, "bad CATCHUP_MS '%s' "
                                "(use 0..60000; 0=disabled)\n", val);
                had_error = 1; continue;
            }
            g_config.catchup_cap_ms = (uint32_t)n;
        } else if (ieq(key, "VERBOSE")) {
            /* Startup chatter level. 0=quiet, 1=default, 2=extra. */
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 2) {
                cfg_err(path, lineno, "bad VERBOSE '%s' "
                                "(use 0=quiet, 1=default, 2=extra)\n", val);
                had_error = 1; continue;
            }
            g_config.verbose = (int)n;
        } else if (ieq(key, "DAZZLER_DISPLAY")) {
            /* Format: host:port (IPv4 host, decimal port). */
            char *colon = strrchr(val, ':');
            if (!colon || colon == val) {
                cfg_err(path, lineno, "DAZZLER_DISPLAY must be host:port\n");
                had_error = 1; continue;
            }
            *colon = 0;
            int portnum = atoi(colon + 1);
            if (portnum <= 0 || portnum > 65535) {
                cfg_err(path, lineno, "bad port '%s'\n", colon + 1);
                had_error = 1; continue;
            }
            free(g_config.dazzler_host);
            g_config.dazzler_host = dup_str(val);
            g_config.dazzler_port = (uint16_t)portnum;
        } else if (ieq(key, "FRONTPANEL")) {
            int v;
            if (parse_on_off(val, &v) != 0) {
                cfg_err(path, lineno, "bad FRONTPANEL '%s' "
                                "(use on/off, yes/no, true/false, 1/0)\n", val);
                had_error = 1; continue;
            }
            g_config.frontpanel_enabled = v;
        } else if (ieq(key, "FRONTPANEL_MODEL")) {
            if      (ieq(val, "imsai"))    g_config.frontpanel_model = 0;
            else if (ieq(val, "altair"))   g_config.frontpanel_model = 1;
            else if (ieq(val, "cromemco")) g_config.frontpanel_model = 2;
            else {
                cfg_err(path, lineno, "bad FRONTPANEL_MODEL '%s' "
                                "(use imsai, altair or cromemco)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "FRONTPANEL_DISPLAY")) {
            /* host:port, as DAZZLER_DISPLAY. */
            char *colon = strrchr(val, ':');
            int portnum = colon ? atoi(colon + 1) : 0;
            if (!colon || colon == val || portnum <= 0 || portnum > 65535) {
                cfg_err(path, lineno, "FRONTPANEL_DISPLAY must be host:port\n");
                had_error = 1; continue;
            }
            *colon = 0;
            free(g_config.frontpanel_host);
            g_config.frontpanel_host = dup_str(val);
            g_config.frontpanel_port = (uint16_t)portnum;
        } else if (ieq(key, "FRONTPANEL_FPS")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 10 || n > 60) {
                cfg_err(path, lineno, "bad FRONTPANEL_FPS '%s' (use 10-60)\n", val);
                had_error = 1; continue;
            }
            g_config.frontpanel_fps = (int)n;
        } else if (ieq(key, "DISKVIEW")) {
            int v;
            if (parse_on_off(val, &v) != 0) {
                cfg_err(path, lineno, "bad DISKVIEW '%s' "
                                "(use on/off, yes/no, true/false, 1/0)\n", val);
                had_error = 1; continue;
            }
            g_config.diskview_enabled = v;
        } else if (ieq(key, "FIF_TIMING")) {
            int v;
            if (parse_on_off(val, &v) != 0) {
                cfg_err(path, lineno, "bad %s '%s' "
                                "(use on/off, yes/no, true/false, 1/0)\n", key, val);
                had_error = 1; continue;
            }
            g_config.fif_timing = v;
        } else if (ieq(key, "DISKVIEW_DISPLAY")) {
            /* host:port, as FRONTPANEL_DISPLAY. */
            char *colon = strrchr(val, ':');
            int portnum = colon ? atoi(colon + 1) : 0;
            if (!colon || colon == val || portnum <= 0 || portnum > 65535) {
                cfg_err(path, lineno, "DISKVIEW_DISPLAY must be host:port\n");
                had_error = 1; continue;
            }
            *colon = 0;
            free(g_config.diskview_host);
            g_config.diskview_host = dup_str(val);
            g_config.diskview_port = (uint16_t)portnum;
        } else if (ieq(key, "SIO_BACKEND")) {
            /* Opaque string — io.c parses it. Copy as-is so typos
             * and syntax errors surface there with the full value. */
            free(g_config.sio_backend_spec);
            g_config.sio_backend_spec = dup_str(val);
        } else if (ieq(key, "CON_AUX")) {
            /* Opaque string — io.c parses it via io_pick_backend. */
            free(g_config.con_aux_spec);
            g_config.con_aux_spec = dup_str(val);
        } else if (uart_instance_key(key, val, path, lineno, &had_error)) {
            /* SIO2 / SIO2B..D / SIO88 / SIO88B..D and their _CHA, _CHB,
             * _CHA_BAUD, _CHB_BAUD, _BASE keys - handled above. */
        } else if (ieq(key, "TUART0A") || ieq(key, "TUART1A") || ieq(key, "TUART1B")) {
            /* on/off fits the card. Anything else is the older form, a
             * backend, which also fits it (off/none/disabled: not fitted). */
            int *en; char **spec;
            tuart_fields(key, &en, &spec);
            int v;
            if (parse_on_off(val, &v) == 0) {
                *en = v;
            } else if (ieq(val, "none") || ieq(val, "disabled")) {
                *en = 0;
            } else {
                free(*spec);
                *spec = dup_str(val);
                *en = 1;
            }
        } else if (ieq(key, "TUART0A_CHA") || ieq(key, "TUART1A_CHA") ||
                   ieq(key, "TUART1B_CHA")) {
            int *en; char **spec;
            tuart_fields(key, &en, &spec);
            free(*spec);
            *spec = dup_str(val);
        } else if (ieq(key, "TUART0A_CHA_DEVICE") || ieq(key, "TUART1A_CHA_DEVICE") ||
                   ieq(key, "TUART1B_CHA_DEVICE") ||
                   ieq(key, "TUART0A_CHA_AUTOSTART") || ieq(key, "TUART1A_CHA_AUTOSTART") ||
                   ieq(key, "TUART1B_CHA_AUTOSTART")) {
            int t = _strnicmp(key, "TUART0A", 7) == 0 ? 0
                  : _strnicmp(key, "TUART1A", 7) == 0 ? 1 : 2;
            cfg_chan_att_t *a = &g_config.tuart_att[t];
            int ok = (toupper((unsigned char)key[12]) == 'D')   /* TUARTxx_CHA_D... */
                   ? parse_device(key, val, path, lineno, &a->device)
                   : parse_autostart(key, val, path, lineno, &a->autostart);
            if (!ok) { had_error = 1; continue; }
        } else if (ieq(key, "DAZZLER_AUTOSTART") || ieq(key, "SDI_AUTOSTART") ||
                   ieq(key, "VIO_AUTOSTART") || ieq(key, "VDM_AUTOSTART") ||
                   ieq(key, "D7A_AUTOSTART") || ieq(key, "SOUND_AUTOSTART") ||
                   ieq(key, "FRONTPANEL_AUTOSTART") || ieq(key, "DISKVIEW_AUTOSTART")) {
            int *dst = ieq(key, "DAZZLER_AUTOSTART") ? &g_config.dazzler_autostart
                     : ieq(key, "SDI_AUTOSTART")     ? &g_config.sdi_autostart
                     : ieq(key, "VIO_AUTOSTART")     ? &g_config.vio_autostart
                     : ieq(key, "VDM_AUTOSTART")     ? &g_config.vdm_autostart
                     : ieq(key, "D7A_AUTOSTART")     ? &g_config.d7a_autostart
                     : ieq(key, "SOUND_AUTOSTART")   ? &g_config.sound_autostart
                     : ieq(key, "DISKVIEW_AUTOSTART") ? &g_config.diskview_autostart
                     :                                 &g_config.frontpanel_autostart;
            if (!parse_autostart(key, val, path, lineno, dst)) { had_error = 1; continue; }
        } else if (ieq(key, "SOUND_CART")) {
            /* The sound player's cartridge folder, resolved against the CNF
             * dir like ROM (..\carts\tetris from a profile). */
            free(g_config.sound_cart);
            g_config.sound_cart = resolve_path(path, val);
        } else if (ieq(key, "CFDC_DISKS_DIR")) {
            /* Resolved against the CNF dir (like FIF_DISKMAP / DCDD_PATH)
             * so a profile's "..\disks\CFDC" points into the package's own
             * disks/ folder, not the CWD's parent. */
            free(g_config.cfdc_disks_dir);
            g_config.cfdc_disks_dir = resolve_path(path, val);
        } else if (ieq(key, "TARBELL_DISKS_DIR")) {
            free(g_config.tarbell_disks_dir);
            g_config.tarbell_disks_dir = resolve_path(path, val);
        } else if (ieq(key, "TARBELL_DRIVE_A") || ieq(key, "TARBELL_DRIVE_B") ||
                   ieq(key, "TARBELL_DRIVE_C") || ieq(key, "TARBELL_DRIVE_D")) {
            int idx = (int)(toupper((unsigned char)key[14]) - 'A');
            free(g_config.tarbell_drive_path[idx]);
            g_config.tarbell_drive_path[idx] = dup_str(val);
        } else if (ieq(key, "TARBELL_BASE")) {
            if (!parse_card_base("TARBELL", key, val, path, lineno,
                                 &g_config.tarbell_base)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "TARBELL_ROM")) {
            if (parse_on_off(val, &g_config.tarbell_rom) != 0) {
                cfg_err(path, lineno, "bad TARBELL_ROM '%s' "
                        "(use on/off, yes/no, true/false, 1/0)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "WDI_DISKS_DIR")) {
            free(g_config.wdi_disks_dir);
            g_config.wdi_disks_dir = resolve_path(path, val);
        } else if (ieq(key, "SDI_HOST")) {
            /* IPv4 dotted-quad for the external sdi-display process. */
            free(g_config.sdi_host);
            g_config.sdi_host = dup_str(val);
        } else if (ieq(key, "SDI_PORT_TCP")) {
            int p = atoi(val);
            if (p <= 0 || p > 65535) {
                cfg_err(path, lineno, "bad SDI_PORT_TCP '%s'\n", val);
                had_error = 1; continue;
            }
            g_config.sdi_port_tcp = (uint16_t)p;
        } else if (ieq(key, "SDI_48KTP")) {
            int n = atoi(val);
            if (n < 0 || n > 2) {
                cfg_err(path, lineno, "bad SDI_48KTP '%s' "
                        "(0, 1, or 2 boards)\n", val);
                had_error = 1; continue;
            }
            g_config.sdi_48ktp = n;
        } else if (ieq(key, "VIO_BASE")) {
            uint16_t a;
            if (!parse_hex16(val, &a) || (a & 0x0FFF)) {
                cfg_err(path, lineno, "bad VIO_BASE '%s' "
                        "(a 4K boundary: 0000, 1000, ... F000)\n", val);
                had_error = 1; continue;
            }
            g_config.vio_base = a;
        } else if (ieq(key, "VDM_BASE")) {
            uint16_t a;
            if (!parse_hex16(val, &a) || (a & 0x03FF)) {
                cfg_err(path, lineno, "bad VDM_BASE '%s' "
                        "(a 1K boundary: 0000, 0400, ... FC00)\n", val);
                had_error = 1; continue;
            }
            g_config.vdm_base = a;
        } else if (ieq(key, "VDM_PORT")) {
            if (!parse_card_base("VDM", key, val, path, lineno,
                                 &g_config.vdm_port)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_KBD_PORT")) {
            if (!parse_card_base("VDM_KBD", key, val, path, lineno,
                                 &g_config.vdm_kbd_port)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_KBD_BACKSPACE")) {
            if      (ieq(val, "bs"))  g_config.vdm_kbd_bs_del = 0;
            else if (ieq(val, "del")) g_config.vdm_kbd_bs_del = 1;
            else {
                cfg_err(path, lineno, "bad VDM_KBD_BACKSPACE '%s' (use bs or del)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_KBD")) {
            if (parse_on_off(val, &g_config.vdm_kbd) != 0) {
                cfg_err(path, lineno, "bad VDM_KBD '%s' "
                        "(use on/off, yes/no, true/false, 1/0)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_VIDEO")) {
            if      (ieq(val, "normal"))  g_config.vdm_video = 0;
            else if (ieq(val, "reverse")) g_config.vdm_video = 1;
            else if (ieq(val, "off"))     g_config.vdm_video = 2;
            else {
                cfg_err(path, lineno, "bad VDM_VIDEO '%s' "
                        "(use normal, reverse or off)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_CURSOR")) {
            if      (ieq(val, "steady")) g_config.vdm_cursor = 0;
            else if (ieq(val, "blink"))  g_config.vdm_cursor = 1;
            else if (ieq(val, "off"))    g_config.vdm_cursor = 2;
            else {
                cfg_err(path, lineno, "bad VDM_CURSOR '%s' "
                        "(use steady, blink or off)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_CONTROL")) {
            if      (ieq(val, "show"))        g_config.vdm_control = 0;
            else if (ieq(val, "show-crvt"))   g_config.vdm_control = 1;
            else if (ieq(val, "blank-crvt"))  g_config.vdm_control = 2;
            else if (ieq(val, "cursor-only")) g_config.vdm_control = 3;
            else {
                cfg_err(path, lineno, "bad VDM_CONTROL '%s' "
                        "(use show, show-crvt, blank-crvt or cursor-only)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_CHARSET")) {
            if      (ieq(val, "6574")) g_config.vdm_charset = 0;
            else if (ieq(val, "6575")) g_config.vdm_charset = 1;
            else if (ieq(val, "6576")) g_config.vdm_charset = 2;
            else {
                cfg_err(path, lineno, "bad VDM_CHARSET '%s' "
                        "(use 6574, 6575 or 6576)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "VDM_HOST")) {
            /* IPv4 dotted-quad for the external vdm-display process. */
            free(g_config.vdm_host);
            g_config.vdm_host = dup_str(val);
        } else if (ieq(key, "VDM_PORT_TCP")) {
            int p = atoi(val);
            if (p <= 0 || p > 65535) {
                cfg_err(path, lineno, "bad VDM_PORT_TCP '%s'\n", val);
                had_error = 1; continue;
            }
            g_config.vdm_port_tcp = (uint16_t)p;
        } else if (ieq(key, "CUTS_PORT")) {
            if (!parse_card_base("CUTS", key, val, path, lineno,
                                 &g_config.cuts_port)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "CUTS_SPEED")) {
            if      (ieq(val, "real")) g_config.cuts_fast = 0;
            else if (ieq(val, "fast")) g_config.cuts_fast = 1;
            else {
                cfg_err(path, lineno, "bad CUTS_SPEED '%s' (use real or fast)\n", val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "CUTS_TAPE1") || ieq(key, "CUTS_TAPE2")) {
            int idx = key[9] - '1';
            free(g_config.cuts_tape[idx]);
            g_config.cuts_tape[idx] = ieq(val, "none") ? NULL : dup_str(val);
        } else if (ieq(key, "CUTS_TAPES")) {
            free(g_config.cuts_tapes_dir);
            g_config.cuts_tapes_dir = resolve_path(path, val);
        } else if (ieq(key, "VIO_HOST")) {
            /* IPv4 dotted-quad for the external vio-display process. */
            free(g_config.vio_host);
            g_config.vio_host = dup_str(val);
        } else if (ieq(key, "VIO_PORT_TCP")) {
            int p = atoi(val);
            if (p <= 0 || p > 65535) {
                cfg_err(path, lineno, "bad VIO_PORT_TCP '%s'\n", val);
                had_error = 1; continue;
            }
            g_config.vio_port_tcp = (uint16_t)p;
        } else if (ieq(key, "VIO_ROM")) {
            /* "none" = empty firmware socket; else a HEX file resolved
             * against this .cnf's folder, like ROM=. */
            free(g_config.vio_rom_path);
            g_config.vio_rom_path = ieq(val, "none") ? dup_str("none")
                                                     : resolve_path(path, val);
        } else if (ieq(key, "CFDC_DRIVE_A") || ieq(key, "CFDC_DRIVE_B") ||
                   ieq(key, "CFDC_DRIVE_C") || ieq(key, "CFDC_DRIVE_D")) {
            int idx = (int)(toupper((unsigned char)key[11]) - 'A');
            free(g_config.cfdc_drive_path[idx]);
            g_config.cfdc_drive_path[idx] = dup_str(val);
        } else if (ieq(key, "TUART0A_BAUD") || ieq(key, "TUART1A_BAUD") ||
                   ieq(key, "TUART1B_BAUD")) {
            int b;
            if (!parse_baud(key, val, path, lineno, &b)) {
                had_error = 1; continue;
            }
            if      (ieq(key, "TUART0A_BAUD")) g_config.tuart0a_baud = b;
            else if (ieq(key, "TUART1A_BAUD")) g_config.tuart1a_baud = b;
            else                               g_config.tuart1b_baud = b;
        } else if (ieq(key, "PTR300_BACKEND")) {
            free(g_config.ptr300_backend_spec);
            g_config.ptr300_backend_spec = dup_str(val);
        } else if (ieq(key, "PTR300_BASE") || ieq(key, "PTR300_PORT")) {
            if (!parse_card_base("PTR300", key, val, path, lineno,
                                 &g_config.ptr300_port)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "D7A_BASE") || ieq(key, "D7A_PORT_BASE")) {
            if (!parse_card_base("D7A", key, val, path, lineno,
                                 &g_config.d7a_port_base)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "DAZZLER_BASE")) {
            if (!parse_card_base("DAZZLER", key, val, path, lineno,
                                 &g_config.dazzler_base)) {
                had_error = 1; continue;
            }
            g_config.dazzler_base_set = 1;
        } else if (ieq(key, "D7A_HOST")) {
            free(g_config.d7a_host);
            g_config.d7a_host = dup_str(val);
        } else if (ieq(key, "D7A_PORT_TCP")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n <= 0 || n > 65535) {
                cfg_err(path, lineno, "bad D7A_PORT_TCP '%s' "
                                "(want 1-65535)\n", val);
                had_error = 1; continue;
            }
            g_config.d7a_port_tcp = (int)n;
        } else if (ieq(key, "D7A_DIG_IN_DEFAULT")) {
            uint16_t v;
            if (!parse_hex16(val, &v) || v > 0xFF) {
                cfg_err(path, lineno, "bad D7A_DIG_IN_DEFAULT '%s' "
                                "(want 1-2 hex digits, 00-FF)\n", val);
                had_error = 1; continue;
            }
            g_config.d7a_dig_in_default = (uint8_t)v;
        } else if (ieq(key, "PTR300_IDLE_MS")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 600000) {
                cfg_err(path, lineno, "bad PTR300_IDLE_MS '%s' "
                                "(want 0..600000 ms, 0=disabled)\n", val);
                had_error = 1; continue;
            }
            g_config.ptr300_idle_ms = (int)n;
        } else if (ieq(key, "DISKS_ROOT")) {
            free(g_config.disks_root);
            g_config.disks_root = resolve_path(path, val);
        } else if (ieq(key, "FIF_DISKMAP") || ieq(key, "FIF_LOCAL")) {
            /* Path to the diskmap.json served in-process by the internal FIF
             * backend. Resolved against the CNF dir. FIF_LOCAL is the legacy
             * alias. */
            free(g_config.fif_local_diskmap);
            g_config.fif_local_diskmap = resolve_path(path, val);
        } else if (ieq(key, "FIF_HOST")) {
            /* fdcserver backend: host of David McNaughton's fdcServer. */
            free(g_config.fif_host);
            g_config.fif_host = strdup(val);
        } else if (ieq(key, "FIF_PORT")) {
            /* fdcserver backend: TCP port of fdcServer. */
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 1 || n > 65535) {
                cfg_err(path, lineno, "bad FIF_PORT '%s' (1-65535)\n", val);
                had_error = 1; continue;
            }
            g_config.fif_port = (int)n;
        } else if (ieq(key, "SOUND_BASE") || ieq(key, "SOUND_PORT")) {
            if (!parse_card_base("SOUND", key, val, path, lineno,
                                 &g_config.sound_port)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "SOUND_HOST")) {
            free(g_config.sound_host);
            g_config.sound_host = dup_str(val);
        } else if (ieq(key, "SOUND_PORT_TCP")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n <= 0 || n > 65535) {
                cfg_err(path, lineno, "bad SOUND_PORT_TCP '%s' "
                                "(want 1..65535)\n", val);
                had_error = 1; continue;
            }
            g_config.sound_port_tcp = (uint16_t)n;
        } else if (ieq(key, "SOUND_MIDI_BASE") || ieq(key, "SOUND_MIDI_PORT")) {
            if (!parse_card_base("SOUND_MIDI", key, val, path, lineno,
                                 &g_config.sound_midi_port)) {
                had_error = 1; continue;
            }
        } else if (ieq(key, "SOUND_MIDI_BACKEND")) {
            free(g_config.sound_midi_backend_spec);
            g_config.sound_midi_backend_spec = dup_str(val);
        } else if (ieq(key, "SOUND_MIDI_BAUD")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 1000000) {
                cfg_err(path, lineno, "bad SOUND_MIDI_BAUD '%s' "
                                "(want 0..1000000; 0 = unthrottled)\n", val);
                had_error = 1; continue;
            }
            g_config.sound_midi_baud = (int)n;
        } else if (ieq(key, "DCDD_PATH")) {
            /* Directory prefix for bare DRIVE_X filenames. Resolved
             * relative to this CNF file's location once, stored as
             * an absolute path with trailing separator. */
            free(g_config.dcdd_path_prefix);
            char *resolved = resolve_path(path, val);
            if (resolved) {
                size_t n = strlen(resolved);
                if (n > 0 && resolved[n-1] != '\\' && resolved[n-1] != '/') {
                    char *with_sep = (char *)malloc(n + 2);
                    if (with_sep) {
                        memcpy(with_sep, resolved, n);
                        with_sep[n] = PLAT_SEP;
                        with_sep[n+1] = 0;
                        free(resolved);
                        resolved = with_sep;
                    }
                }
            }
            g_config.dcdd_path_prefix = resolved;
        } else if (ieq(key, "DCDD_DRIVE_A") ||
                   ieq(key, "DCDD_DRIVE_B") ||
                   ieq(key, "DCDD_DRIVE_C") ||
                   ieq(key, "DCDD_DRIVE_D")) {
            /* Drive letter is the last char of the 12-byte key
             * "DCDD_DRIVE_X" — index 11, NOT 10 (that's the second
             * underscore). Case-fold so DRIVE_a still works. */
            int idx = (int)toupper((unsigned char)key[11]) - 'A';
            if (idx < 0 || idx >= 4) {
                cfg_err(path, lineno, "bad DCDD drive letter in '%s'\n", key);
                had_error = 1; continue;
            }
            free(g_config.dcdd_drive_path[idx]);
            /* Bare filename (no separator) + DCDD_PATH set → join.
             * Otherwise resolve as a normal path relative to this CNF. */
            int bare = !strchr(val, '\\') && !strchr(val, '/') &&
                       !(val[0] && val[1] == ':');
            if (bare && g_config.dcdd_path_prefix) {
                size_t plen = strlen(g_config.dcdd_path_prefix);
                size_t vlen = strlen(val);
                char *full = (char *)malloc(plen + vlen + 1);
                if (full) {
                    memcpy(full, g_config.dcdd_path_prefix, plen);
                    memcpy(full + plen, val, vlen + 1);
                }
                g_config.dcdd_drive_path[idx] = full;
            } else {
                g_config.dcdd_drive_path[idx] = resolve_path(path, val);
            }
        } else if (ieq(key, "DCDD_READONLY")) {
            /* Comma-separated drive letters, e.g. "A,C". */
            uint8_t mask = 0;
            for (const char *p = val; *p; p++) {
                char c = (char)toupper((unsigned char)*p);
                if (c >= 'A' && c <= 'D') mask |= (uint8_t)(1u << (c - 'A'));
            }
            g_config.dcdd_readonly_mask = mask;
        } else if (ieq(key, "FIF")) {
            /* Disk-controller backend selector - exactly one of three values:
             *   internal    built-in in-process disk core (no server)
             *   fdcserver   David McNaughton's fdcServer over TCP
             *   off         no FIF disk controller
             * No aliases. No FIF line at all = no FIF, like any card. */
            if (ieq(val, "internal")) {
                g_config.fif_enabled = 1;
                g_config.fif_backend = FIF_BACKEND_INTERNAL;
            } else if (ieq(val, "fdcserver")) {
                g_config.fif_enabled = 1;
                g_config.fif_backend = FIF_BACKEND_FDCSERVER;
            } else if (ieq(val, "off")) {
                g_config.fif_enabled = 0;
            } else {
                cfg_err(path, lineno, "bad FIF '%s' "
                        "(use internal, fdcserver, or off)\n", val);
                had_error = 1; continue;
            }
            g_config.fif_specified = 1;
            g_fif_order = g_config.fif_enabled ? ++g_disk_seq : 0;
        } else if (ieq(key, "MMU")   ||
                   ieq(key, "RTC")     || ieq(key, "DCDD")  ||
                   ieq(key, "DAZZLER") || ieq(key, "SOUND") ||
                   ieq(key, "SOUND_MIDI") ||
                   ieq(key, "CPA")     || ieq(key, "APU")   ||
                   ieq(key, "PTR300")  ||
                   ieq(key, "CFDC")    || ieq(key, "WDI")   ||
                   ieq(key, "SDI")     || ieq(key, "VIO")   ||
                   ieq(key, "VDM")     || ieq(key, "TARBELL") ||
                   ieq(key, "CUTS")    ||
                   ieq(key, "CROMEMCO_BANK") ||
                   ieq(key, "D7A")) {
            int v;
            if (parse_on_off(val, &v) != 0) {
                cfg_err(path, lineno, "bad %s '%s' "
                                "(use on/off, yes/no, true/false, 1/0)\n", key, val);
                had_error = 1; continue;
            }
            if      (ieq(key, "MMU"))     g_config.mmu_enabled     = v;
            else if (ieq(key, "RTC"))     g_config.rtc_enabled     = v;
            else if (ieq(key, "DCDD"))    g_config.dcdd_enabled    = v;
            else if (ieq(key, "DAZZLER")) g_config.dazzler_enabled = v;
            else if (ieq(key, "SOUND_MIDI")) g_config.sound_midi_enabled = v;
            else if (ieq(key, "SOUND"))   g_config.sound_enabled   = v;
            else if (ieq(key, "CPA"))     g_config.cpa_enabled     = v;
            else if (ieq(key, "APU"))     g_config.apu_enabled     = v;
            else if (ieq(key, "PTR300"))  g_config.ptr300_enabled  = v;
            else if (ieq(key, "CFDC"))    g_config.cfdc_enabled    = v;
            else if (ieq(key, "WDI"))     g_config.wdi_enabled     = v;
            else if (ieq(key, "SDI"))     g_config.sdi_enabled     = v;
            else if (ieq(key, "VIO"))     g_config.vio_enabled     = v;
            else if (ieq(key, "VDM"))     g_config.vdm_enabled     = v;
            else if (ieq(key, "TARBELL")) g_config.tarbell_enabled = v;
            else if (ieq(key, "CUTS"))    g_config.cuts_enabled    = v;
            else if (ieq(key, "CROMEMCO_BANK")) g_config.cromemco_bank_enabled = v;
            else                          g_config.d7a_enabled     = v;

            /* Record parse order for the disk controllers (exclusivity). */
            if      (ieq(key, "DCDD")) g_dcdd_order = v ? ++g_disk_seq : 0;
            else if (ieq(key, "CFDC")) g_cfdc_order = v ? ++g_disk_seq : 0;
            else if (ieq(key, "TARBELL")) g_tarbell_order = v ? ++g_disk_seq : 0;
        } else {
            cfg_err(path, lineno, "unknown key '%s'\n", key);
            had_error = 1;
        }
    }

    fclose(f);
    if (!g_config.disks_root) {
        g_config.disks_root = default_disks_root();
    }

    /* After parsing this file: if it contained [DCDD] keys AND
     * nothing else, mark it as the runtime persistence target.
     * If the file mixes DCDD with other config (e.g. altair.cnf
     * with [DCDD] + ROM= + [SIO88] together), persistence stays
     * disabled - we won't risk clobbering the other content on
     * a wholesale rewrite. Last DCDD-pure file wins. */
    if (file_dcdd_keys > 0 && file_other_keys == 0 && file_cfdc_keys == 0 &&
        file_tarbell_keys == 0) {
        free(g_config.dcdd_state_file);
        g_config.dcdd_state_file = dup_str(path);
    } else if (file_dcdd_keys > 0) {
        cfg_note(0, path,
                "'%s' mixes [DCDD] entries with other config; "
                "MON> DCDD persistence disabled for this file (move "
                "[DCDD] entries into a dedicated DCDD.disks.cnf and "
                "INCLUDE it from this file).\n", path);
    }

    /* Same rule for CFDC: only a file that is nothing but CFDC disk keys
     * becomes the MON> CFDC persistence target. */
    if (file_cfdc_keys > 0 && file_other_keys == 0 && file_dcdd_keys == 0 &&
        file_tarbell_keys == 0) {
        free(g_config.cfdc_state_file);
        g_config.cfdc_state_file = dup_str(path);
    } else if (file_cfdc_keys > 0) {
        cfg_note(0, path,
                "'%s' mixes CFDC disk keys with other config; "
                "MON> CFDC persistence disabled for this file (move "
                "CFDC_DISKS_DIR / CFDC_DRIVE_* into a dedicated "
                "CFDC.disks.cnf and INCLUDE it from this file).\n", path);
    }

    /* And for the Tarbell: a TARBELL.disks.cnf of nothing but its disk
     * keys is what MON> TARBELL rewrites. */
    if (file_tarbell_keys > 0 && file_other_keys == 0 && file_dcdd_keys == 0 &&
        file_cfdc_keys == 0) {
        free(g_config.tarbell_state_file);
        g_config.tarbell_state_file = dup_str(path);
    } else if (file_tarbell_keys > 0) {
        cfg_note(0, path,
                "'%s' mixes Tarbell disk keys with other config; "
                "MON> TARBELL persistence disabled for this file (move "
                "TARBELL_DISKS_DIR / TARBELL_DRIVE_* into a dedicated "
                "TARBELL.disks.cnf and INCLUDE it from this file).\n", path);
    }

    return had_error ? -1 : 0;
}
