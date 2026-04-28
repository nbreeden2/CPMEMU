#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

cpmemu_config_t g_config;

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

static int ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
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

void config_free(void) {
    free(g_config.rom_path);
    free(g_config.dazzler_host);
    free(g_config.sio_backend_spec);
    free(g_config.sio2_cha_spec);
    free(g_config.sio2_chb_spec);
    free(g_config.sio2b_cha_spec);
    free(g_config.sio2b_chb_spec);
    free(g_config.sio88_cha_spec);
    free(g_config.sio88_chb_spec);
    free(g_config.sio88b_cha_spec);
    free(g_config.sio88b_chb_spec);
    free(g_config.ptr300_backend_spec);
    free(g_config.disks_root);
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

int config_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        /* Still set defaults for fields whose "unset" value differs
         * from zero. */
        g_config.control_port = 13760;
        g_config.sound_port   = 0x80;
        g_config.ptr300_port  = 0xF6;
        g_config.disks_root = default_disks_root();
        return 1;
    }
    g_config.control_port = 13760;  /* default; overridden by CNF */
    g_config.sound_port   = 0x80;   /* default; overridden by CNF */
    g_config.ptr300_port  = 0xF6;   /* default; overridden by CNF */

    char line[1024];
    int lineno = 0;
    int had_error = 0;

    while (fgets(line, sizeof line, f)) {
        lineno++;
        char *s = trim(line);
        if (*s == 0 || *s == '#' || *s == ';') continue;

        char *eq = strchr(s, '=');
        if (!eq) {
            fprintf(stderr, "CPMEMU.CNF line %d: no '='\n", lineno);
            had_error = 1; continue;
        }
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);

        if (ieq(key, "ROM")) {
            free(g_config.rom_path);
            g_config.rom_path = resolve_path(path, val);
        } else if (ieq(key, "AUTOSTART")) {
            uint16_t a;
            if (!parse_hex16(val, &a)) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad AUTOSTART value '%s'\n", lineno, val);
                had_error = 1; continue;
            }
            g_config.autostart = a;
            g_config.has_autostart = 1;
        } else if (ieq(key, "CONTROL_PORT")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 65535) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad CONTROL_PORT '%s'\n",
                        lineno, val);
                had_error = 1; continue;
            }
            g_config.control_port = (uint16_t)n;
        } else if (ieq(key, "CPU")) {
            if      (ieq(val, "Z80"))       { g_config.cpu_personality = 0; g_config.cpu_trap_mode = 0; }
            else if (ieq(val, "8080"))      { g_config.cpu_personality = 1; g_config.cpu_trap_mode = 0; }
            else if (ieq(val, "8080-NOP"))  { g_config.cpu_personality = 1; g_config.cpu_trap_mode = 0; }
            else if (ieq(val, "8080-TRAP")) { g_config.cpu_personality = 1; g_config.cpu_trap_mode = 1; }
            else {
                fprintf(stderr, "CPMEMU.CNF line %d: bad CPU '%s' "
                                "(want Z80, 8080, 8080-NOP, or 8080-TRAP)\n",
                        lineno, val);
                had_error = 1; continue;
            }
        } else if (ieq(key, "CPU_SPEED")) {
            /* Integer MHz, 0 = unlimited. */
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 1000) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad CPU_SPEED '%s' "
                                "(use 0=unlimited, else MHz 1-1000)\n",
                        lineno, val);
                had_error = 1; continue;
            }
            g_config.cpu_speed_mhz = (int)n;
        } else if (ieq(key, "DAZZLER_DISPLAY")) {
            /* Format: host:port (IPv4 host, decimal port). */
            char *colon = strrchr(val, ':');
            if (!colon || colon == val) {
                fprintf(stderr, "CPMEMU.CNF line %d: DAZZLER_DISPLAY must be host:port\n", lineno);
                had_error = 1; continue;
            }
            *colon = 0;
            int portnum = atoi(colon + 1);
            if (portnum <= 0 || portnum > 65535) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad port '%s'\n", lineno, colon + 1);
                had_error = 1; continue;
            }
            free(g_config.dazzler_host);
            g_config.dazzler_host = dup_str(val);
            g_config.dazzler_port = (uint16_t)portnum;
        } else if (ieq(key, "SIO_BACKEND")) {
            /* Opaque string — io.c parses it. Copy as-is so typos
             * and syntax errors surface there with the full value. */
            free(g_config.sio_backend_spec);
            g_config.sio_backend_spec = dup_str(val);
        } else if (ieq(key, "SIO2_CHA")) {
            free(g_config.sio2_cha_spec);
            g_config.sio2_cha_spec = dup_str(val);
        } else if (ieq(key, "SIO2_CHB")) {
            free(g_config.sio2_chb_spec);
            g_config.sio2_chb_spec = dup_str(val);
        } else if (ieq(key, "SIO2B_CHA")) {
            free(g_config.sio2b_cha_spec);
            g_config.sio2b_cha_spec = dup_str(val);
        } else if (ieq(key, "SIO2B_CHB")) {
            free(g_config.sio2b_chb_spec);
            g_config.sio2b_chb_spec = dup_str(val);
        } else if (ieq(key, "SIO88_CHA")) {
            free(g_config.sio88_cha_spec);
            g_config.sio88_cha_spec = dup_str(val);
        } else if (ieq(key, "SIO88_CHB")) {
            free(g_config.sio88_chb_spec);
            g_config.sio88_chb_spec = dup_str(val);
        } else if (ieq(key, "SIO88B_CHA")) {
            free(g_config.sio88b_cha_spec);
            g_config.sio88b_cha_spec = dup_str(val);
        } else if (ieq(key, "SIO88B_CHB")) {
            free(g_config.sio88b_chb_spec);
            g_config.sio88b_chb_spec = dup_str(val);
        } else if (ieq(key, "SIO2_CHA_BAUD")  || ieq(key, "SIO2_CHB_BAUD")  ||
                   ieq(key, "SIO2B_CHA_BAUD") || ieq(key, "SIO2B_CHB_BAUD") ||
                   ieq(key, "SIO88_CHA_BAUD") || ieq(key, "SIO88_CHB_BAUD") ||
                   ieq(key, "SIO88B_CHA_BAUD")|| ieq(key, "SIO88B_CHB_BAUD")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 1000000) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad %s '%s' "
                                "(want 0..1000000, 0=unthrottled)\n",
                        lineno, key, val);
                had_error = 1; continue;
            }
            int b = (int)n;
            if      (ieq(key, "SIO2_CHA_BAUD"))   g_config.sio2_cha_baud   = b;
            else if (ieq(key, "SIO2_CHB_BAUD"))   g_config.sio2_chb_baud   = b;
            else if (ieq(key, "SIO2B_CHA_BAUD"))  g_config.sio2b_cha_baud  = b;
            else if (ieq(key, "SIO2B_CHB_BAUD"))  g_config.sio2b_chb_baud  = b;
            else if (ieq(key, "SIO88_CHA_BAUD"))  g_config.sio88_cha_baud  = b;
            else if (ieq(key, "SIO88_CHB_BAUD"))  g_config.sio88_chb_baud  = b;
            else if (ieq(key, "SIO88B_CHA_BAUD")) g_config.sio88b_cha_baud = b;
            else                                  g_config.sio88b_chb_baud = b;
        } else if (ieq(key, "PTR300_BACKEND")) {
            free(g_config.ptr300_backend_spec);
            g_config.ptr300_backend_spec = dup_str(val);
        } else if (ieq(key, "PTR300_PORT")) {
            uint16_t p;
            if (!parse_hex16(val, &p) || p > 0xFF) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad PTR300_PORT '%s' "
                                "(want 1-2 hex digits, 00-FF)\n",
                        lineno, val);
                had_error = 1; continue;
            }
            g_config.ptr300_port = (uint8_t)p;
        } else if (ieq(key, "PTR300_IDLE_MS")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n < 0 || n > 600000) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad PTR300_IDLE_MS '%s' "
                                "(want 0..600000 ms, 0=disabled)\n",
                        lineno, val);
                had_error = 1; continue;
            }
            g_config.ptr300_idle_ms = (int)n;
        } else if (ieq(key, "DISKS_ROOT")) {
            free(g_config.disks_root);
            g_config.disks_root = resolve_path(path, val);
        } else if (ieq(key, "SOUND_PORT")) {
            uint16_t p;
            if (!parse_hex16(val, &p) || p > 0xFF) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad SOUND_PORT '%s' "
                                "(want 1-2 hex digits, 00-FF)\n",
                        lineno, val);
                had_error = 1; continue;
            }
            g_config.sound_port = (uint8_t)p;
        } else if (ieq(key, "SOUND_HOST")) {
            free(g_config.sound_host);
            g_config.sound_host = dup_str(val);
        } else if (ieq(key, "SOUND_PORT_TCP")) {
            char *end;
            long n = strtol(val, &end, 10);
            while (*end == ' ' || *end == '\t') end++;
            if (*end != 0 || n <= 0 || n > 65535) {
                fprintf(stderr, "CPMEMU.CNF line %d: bad SOUND_PORT_TCP '%s' "
                                "(want 1..65535)\n",
                        lineno, val);
                had_error = 1; continue;
            }
            g_config.sound_port_tcp = (uint16_t)n;
        } else {
            fprintf(stderr, "CPMEMU.CNF line %d: unknown key '%s'\n", lineno, key);
            had_error = 1;
        }
    }

    fclose(f);
    if (!g_config.disks_root) {
        g_config.disks_root = default_disks_root();
    }
    return had_error ? -1 : 0;
}
