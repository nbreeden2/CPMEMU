/* main_tk.c — CPMEMUTK turnkey driver: headless, scriptable CP/M-in-a-box.
 *
 * Replaces main.c's interactive entry for the turnkey build. Boots CP/M from
 * local .unpacked disks (FIF=local, no fdcServer), then drives a build script
 * over the emulated console and returns an exit code to the calling .BAT:
 *
 *     cpmemutk --script build.tks [--log out.log]
 *
 * Script syntax — RAW MODE (one statement per line; # or ; full-line comments):
 *     M80 =PGM1                a BARE line is a CP/M command, sent verbatim
 *     .CHECK No Fatal error    last command's output MUST contain this, else fail
 *     .CHECKNOT ?              last command's output must NOT contain this
 *     .WARN warnings [: msg]   advisory: note (non-fatal) if output contains it
 *     .EXIST B:NAME [: msg]    assert a file is present on a DIR drive (else fail 66)
 *     .EXISTNOT B:NAME [: msg] assert a file is ABSENT (clean-build guard)
 *     .MOUNT B: path           mount a .unpacked dir / .dsk image on a drive
 *     .UNMOUNT B:              detach a drive
 *     .RELOAD [B:|all]         re-scan a drive (or the whole diskmap) after host edits
 *     .SAVE                    write the current mounts back to diskmap.json
 *     .GET B:NAME [dest]       copy a file off a DIR drive to the host
 *     .PUT hostpath B:[NAME]   copy a host file onto a DIR drive (+auto .RELOAD)
 *     .IF needle / .IFNOT needle        branch on the last output (block form)
 *     .IFEXIST B:NAME / .IFNOTEXIST     branch on a file's presence
 *       ... .ELSE ... .ENDIF            (blocks nest; .ELSE optional)
 *     .LABEL name / .GOTO name          jumps (for retry loops; STEP_BUDGET-guarded)
 *     .EXPECT glob / .EXPECTNOT glob    like .CHECK but with * and ? wildcards
 *     .CAPTURE name marker     grab rest-of-line after marker into $name
 *     .PRINT message           echo to the runner's stderr + log ($name expands)
 *   $name (set by .CAPTURE) expands in commands, .CHECK/.EXPECT, and .PRINT.
 *   CLI: --report FILE.xml|.tap (JUnit/TAP), --warnings-as-errors.
 *     .TIMEOUT 90              per-command timeout in seconds (default 60)
 *     .EXIT n                  stop and exit with code n
 *     .COMMAND text            explicit command form (rarely needed)
 *   Control verbs are dot-prefixed; their arg is the rest of the line (or a
 *   "quoted" span). End of script with no .EXIT -> exit 0; failure -> code or 1.
 *
 * Interactive-tool guard: M80/L80/DDT drop to a lone '*' prompt on a missing
 * file / bad command. That is NOT a CCP prompt, so the driver recognizes a
 * stable start-of-line '*' as "command done" and advances — letting a
 * .CHECKNOT "*" fail fast (exit 1) instead of hanging to the timeout.
 *
 * The model: cpu_step() blocks inside tty_rx whenever CP/M reads the console,
 * spinning the idle hook (~1ms). That idle-hook fire IS the "CP/M is waiting
 * at a prompt" signal, so the whole script engine lives in the idle hook —
 * single-threaded, no locks. A TX tap (tty_set_tx_tap) captures every console
 * byte for prompt detection, CHECK, and the log.
 *
 * LOCAL USE ONLY: the turnkey build links the local-use-only fifc disk core.
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>

#include "config.h"
#include "memory.h"
#include "hex.h"
#include "tty.h"
#include "s100.h"
#include "card_desc.h"
#include "io.h"
#include "fif.h"
#include "cpu.h"
#include "imsai_vio.h"
#ifdef FIF_LOCAL
#include "fif_local_glue.h"
#endif

/* ---- symbols main.c exported that other objects still reference --------- */
static volatile int g_stop = 0;
void speed_session_reset(void) { /* turnkey runs unthrottled — no-op */ }
void emulator_request_exit(void) { g_stop = 1; tty_request_stop(); }

/* ---- console capture (current command's output) + log ------------------ */
static char  *cap = NULL;
static size_t cap_len = 0, cap_cap = 0;
static FILE  *g_log = NULL;
static int    g_echo = 1;          /* also mirror CP/M output to stdout */

static int    g_warn_count = 0;    /* .WARN advisory hits (non-fatal) */

static void cap_reset(void) { cap_len = 0; }
static void cap_tap(uint8_t b) {
    if (cap_len + 1 >= cap_cap) {
        size_t nc = cap_cap ? cap_cap * 2 : 65536;
        if (nc > 64u * 1024 * 1024) return;   /* runaway guard: stop growing */
        char *n = realloc(cap, nc);
        if (!n) return;
        cap = n; cap_cap = nc;
    }
    cap[cap_len++] = (char)b;
    if (g_log) fputc(b, g_log);
}

/* ---- CP/M prompt detection --------------------------------------------- */
/* CCP prompt: capture ends with "<A-P>[digits]>" at start-of-line. */
static int ends_with_cpm_prompt(void) {
    if (cap_len < 2 || cap[cap_len - 1] != '>') return 0;
    long j = (long)cap_len - 2;
    while (j >= 0 && cap[j] >= '0' && cap[j] <= '9') j--;   /* user-area digits */
    if (j < 0) return 0;
    if (!(cap[j] >= 'A' && cap[j] <= 'P')) return 0;        /* drive letter */
    return (j == 0) || cap[j - 1] == '\n' || cap[j - 1] == '\r';
}

/* Interactive-tool prompt: capture ends with a lone start-of-line '*'.
 * M80/L80/DDT drop here on a missing file / bad command / no args and WAIT.
 * It is NOT a CCP prompt, so the script must recognize it or the build would
 * hang to TIMEOUT. Honored only when stable (see prev_cap_len in tk_pump). */
static size_t prev_cap_len = 0;
static int ends_with_star_prompt(void) {
    if (cap_len < 1 || cap[cap_len - 1] != '*') return 0;
    return (cap_len == 1) || cap[cap_len - 2] == '\n' || cap[cap_len - 2] == '\r';
}

/* substring search in the command output, skipping the echoed command line
 * (everything up to and including the first newline). */
static int output_contains(const char *needle) {
    size_t start = 0;
    while (start < cap_len && cap[start] != '\n') start++;
    if (start < cap_len) start++;                            /* past the echo */
    size_t nl = strlen(needle);
    if (nl == 0 || start + nl > cap_len) return 0;
    for (size_t i = start; i + nl <= cap_len; i++)
        if (memcmp(cap + i, needle, nl) == 0) return 1;
    return 0;
}

/* Glob match of the whole text[0..len) against pat: '*' = any run (incl. '\n'),
 * '?' = any single char. Classic iterative matcher with '*' backtracking. */
static int glob_full(const char *pat, const char *txt, size_t len) {
    const char *t = txt, *tend = txt + len;
    const char *p = pat, *star = NULL, *ss = NULL;
    while (t < tend) {
        if      (*p == '?')             { p++; t++; }
        else if (*p == '*')             { star = p++; ss = t; }
        else if (*p && *p == *t)        { p++; t++; }
        else if (star)                  { p = star + 1; t = ++ss; }
        else                            return 0;
    }
    while (*p == '*') p++;
    return *p == 0;
}

/* True if the command output (past the echoed line) contains a region matching
 * the glob `pat` (implicitly anchored *pat* so it can match anywhere). */
static int output_glob(const char *pat) {
    size_t start = 0;
    while (start < cap_len && cap[start] != '\n') start++;
    if (start < cap_len) start++;
    char gp[1100];
    snprintf(gp, sizeof gp, "*%s*", pat);
    return glob_full(gp, cap + start, cap_len - start);
}

/* ---- script model ------------------------------------------------------ */
typedef enum { OP_COMMAND, OP_CHECK, OP_CHECKNOT, OP_WARN,
               OP_EXIST, OP_EXISTNOT, OP_MOUNT, OP_UNMOUNT, OP_RELOAD,
               OP_SAVE, OP_GET, OP_PUT,
               OP_LABEL, OP_GOTO, OP_IF, OP_IFNOT, OP_IFEXIST, OP_IFNOTEXIST,
               OP_ELSE, OP_ENDIF, OP_CAPTURE, OP_EXPECT, OP_EXPECTNOT,
               OP_PRINT, OP_TIMEOUT, OP_EXIT } op_t;
/* num: OP_TIMEOUT/OP_EXIT -> value; OP_GOTO -> resolved label index;
 * the OP_IF-family and OP_ELSE -> matching ELSE/ENDIF index (skip target). */
typedef struct { op_t op; char *arg; char *arg2; int num; } instr_t;

/* runaway-loop backstop for .GOTO: total instruction dispatches across the run. */
#define STEP_BUDGET 1000000L
static long g_steps = 0;

static instr_t *prog = NULL;
static int       prog_n = 0;
static int       ip = 0;

static int       g_exit_code = 0;
static int       g_timeout_s = 60;
static char      g_last_cmd[256] = "(boot)";

/* runtime phase */
typedef enum { PH_BOOT, PH_RUN, PH_PROMPT } phase_t;
static phase_t   phase = PH_BOOT;
static int       boot_sent = 0;
static DWORD     cmd_deadline = 0;

/* ---- CI report (E3): one entry per assertion result + any failure ------ */
typedef struct { char *name; char *cmd; int status; DWORD ms; } rep_t;  /* 0 pass,1 fail,2 warn */
static rep_t      *g_rep = NULL;
static int         g_rep_n = 0, g_rep_cap = 0;
static const char *g_report_path = NULL;
static int         g_werror = 0;        /* --warnings-as-errors */
static DWORD       g_cmd_start = 0;     /* tick the current command was injected */
static DWORD       g_last_cmd_ms = 0;   /* elapsed of the most recent command     */

static char *dupz(const char *s);       /* defined later (with the loader) */

static void rep_add(int status, const char *name) {
    if (g_rep_n >= g_rep_cap) {
        int nc = g_rep_cap ? g_rep_cap * 2 : 32;
        rep_t *n = realloc(g_rep, (size_t)nc * sizeof *n);
        if (!n) return;
        g_rep = n; g_rep_cap = nc;
    }
    g_rep[g_rep_n].name   = dupz(name);
    g_rep[g_rep_n].cmd    = dupz(g_last_cmd);
    g_rep[g_rep_n].status = status;
    g_rep[g_rep_n].ms     = g_last_cmd_ms;
    g_rep_n++;
}
static void rep_pass(const char *fmt, ...) {
    char nm[512]; va_list ap; va_start(ap, fmt);
    vsnprintf(nm, sizeof nm, fmt, ap); va_end(ap);
    rep_add(0, nm);
}

static void tk_die(int code, const char *fmt, ...) {
    char msg[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "cpmemutk: %s\n", msg);
    if (g_log) fprintf(g_log, "\n[cpmemutk] %s\n", msg);
    rep_add(1, msg);                    /* capture the failure in the report */
    g_exit_code = code;
    g_stop = 1;
    tty_request_stop();
}

static void inject_line(const char *s) {
    for (const char *p = s; *p; p++) tty_inject((uint8_t)*p);
    tty_inject('\r');
}

/* ---- host file helpers (.GET/.PUT) ------------------------------------ */
static const char *base_name(const char *p) {
    const char *b = p;
    for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}
static int copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    FILE *out = fopen(dst, "wb");
    if (!out) { fclose(in); return -2; }
    char buf[8192]; size_t n; int rc = 0;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) { rc = -3; break; }
    fclose(in); fclose(out);
    return rc;
}

/* Evaluate a "B:NAME" existence spec for .IFEXIST/.IFNOTEXIST: returns 1 if
 * present, 0 if absent, or -1 after calling tk_die on a bad/non-DIR drive
 * (the caller must then return). Shares A's directory accessor. */
static int eval_exist(const char *spec, const char *verb) {
    char drive = 0; const char *name = NULL;
    if (spec[0] && spec[1] == ':') { drive = spec[0]; name = spec + 2; }
    if (!drive || !name || !*name) {
        tk_die(2, ".%s needs B:NAME (got \"%s\")", verb, spec); return -1;
    }
    int present;
#ifdef FIF_LOCAL
    present = fif_local_file_exists(drive, 0, name);
#else
    present = -1;
#endif
    if (present < 0) {
        tk_die(66, ".%s %s: drive %c is not a mounted directory disk", verb, spec, drive);
        return -1;
    }
    return present;
}

/* ---- capture variables (E2): $name set by .CAPTURE, expanded at use ----- */
typedef struct { char *name; char *val; } var_t;
static var_t g_vars[64];
static int   g_nvars = 0;

static const char *var_get(const char *name) {
    for (int i = 0; i < g_nvars; i++)
        if (!strcmp(g_vars[i].name, name)) return g_vars[i].val;
    return NULL;
}
static void var_set(const char *name, const char *val) {
    for (int i = 0; i < g_nvars; i++)
        if (!strcmp(g_vars[i].name, name)) { free(g_vars[i].val); g_vars[i].val = dupz(val); return; }
    if (g_nvars < 64) { g_vars[g_nvars].name = dupz(name); g_vars[g_nvars].val = dupz(val); g_nvars++; }
}

/* Copy `in` to `out`, replacing $name tokens (name = [A-Za-z_][A-Za-z0-9_]*)
 * with their captured value. Unknown vars and a bare '$' are left literal. */
static void expand(const char *in, char *out, size_t outsz) {
    size_t o = 0;
    const char *p = in;
    while (*p && o < outsz - 1) {
        if (*p == '$' && (isalpha((unsigned char)p[1]) || p[1] == '_')) {
            const char *q = p + 1;
            char nm[64]; size_t n = 0;
            while ((isalnum((unsigned char)*q) || *q == '_') && n < sizeof nm - 1) nm[n++] = *q++;
            nm[n] = 0;
            const char *v = var_get(nm);
            if (v) { for (; *v && o < outsz - 1; v++) out[o++] = *v; p = q; continue; }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
}

/* Execute non-COMMAND verbs until the next COMMAND (which we inject + wait on)
 * or EXIT/end-of-script. Called only when CP/M is at the CCP prompt. */
static void advance_script(void) {
    while (ip < prog_n) {
        if (++g_steps > STEP_BUDGET) {
            tk_die(125, "script step budget (%ld) exceeded - runaway .GOTO loop?", STEP_BUDGET);
            return;
        }
        instr_t *in = &prog[ip];
        switch (in->op) {
        case OP_COMMAND: {
            char cmd[1024]; expand(in->arg, cmd, sizeof cmd);
            snprintf(g_last_cmd, sizeof g_last_cmd, "%s", cmd);
            cap_reset();
            inject_line(cmd);
            ip++;
            phase = PH_RUN;
            g_cmd_start = GetTickCount();
            cmd_deadline = g_cmd_start + (DWORD)g_timeout_s * 1000;
            return;
        }
        case OP_CHECK: {
            char nd[1024]; expand(in->arg, nd, sizeof nd);
            if (!output_contains(nd)) {
                tk_die(g_exit_code ? g_exit_code : 1,
                       "CHECK failed after `%s`: output missing \"%s\"", g_last_cmd, nd);
                return;
            }
            rep_pass("CHECK %s", nd);
            ip++; break;
        }
        case OP_CHECKNOT: {
            char nd[1024]; expand(in->arg, nd, sizeof nd);
            if (output_contains(nd)) {
                tk_die(g_exit_code ? g_exit_code : 1,
                       "CHECKNOT failed after `%s`: output contains \"%s\"", g_last_cmd, nd);
                return;
            }
            rep_pass("CHECKNOT %s", nd);
            ip++; break;
        }
        case OP_EXPECT: {
            char pat[1024]; expand(in->arg, pat, sizeof pat);
            if (!output_glob(pat)) {
                tk_die(g_exit_code ? g_exit_code : 1,
                       "EXPECT failed after `%s`: no match for glob \"%s\"", g_last_cmd, pat);
                return;
            }
            rep_pass("EXPECT %s", pat);
            ip++; break;
        }
        case OP_EXPECTNOT: {
            char pat[1024]; expand(in->arg, pat, sizeof pat);
            if (output_glob(pat)) {
                tk_die(g_exit_code ? g_exit_code : 1,
                       "EXPECTNOT failed after `%s`: glob \"%s\" matched", g_last_cmd, pat);
                return;
            }
            rep_pass("EXPECTNOT %s", pat);
            ip++; break;
        }
        case OP_WARN:
            /* advisory: note (don't fail) if the last command's output
             * contains the needle. Counts toward the end-of-run summary. */
            if (output_contains(in->arg)) {
                const char *m = in->arg2 ? in->arg2 : in->arg;
                if (g_werror) {
                    tk_die(g_exit_code ? g_exit_code : 1,
                           "WARN (as error) after `%s`: %s", g_last_cmd, m);
                    return;
                }
                g_warn_count++;
                fprintf(stderr, "cpmemutk: WARNING after `%s`: %s\n", g_last_cmd, m);
                if (g_log) fprintf(g_log, "[cpmemutk] WARNING after `%s`: %s\n", g_last_cmd, m);
                rep_pass("WARN %s", in->arg);   /* recorded as a warn (status set below) */
                g_rep[g_rep_n - 1].status = 2;
            }
            ip++; break;
        case OP_EXIST:
        case OP_EXISTNOT: {
            /* explicit drive required: "B:NAME". Query the live FIF directory. */
            char drive = 0; const char *fname = NULL;
            if (in->arg[0] && in->arg[1] == ':') { drive = in->arg[0]; fname = in->arg + 2; }
            const char *vn = (in->op == OP_EXIST) ? "EXIST" : "EXISTNOT";
            if (!drive || !fname || !*fname) {
                tk_die(2, ".%s needs an explicit drive: `.%s B:NAME` (got \"%s\")",
                       vn, vn, in->arg);
                return;
            }
            int present;
#ifdef FIF_LOCAL
            present = fif_local_file_exists(drive, 0, fname);   /* user 0 */
#else
            present = -1;
#endif
            if (present < 0) {
                tk_die(66, ".%s %s: drive %c is not a mounted directory disk",
                       vn, in->arg, drive);
                return;
            }
            if (in->op == OP_EXIST && !present) {
                if (in->arg2) tk_die(66, "%s", in->arg2);
                else tk_die(66, "EXIST failed: %s not found on drive %c (user 0)",
                            in->arg, drive);
                return;
            }
            if (in->op == OP_EXISTNOT && present) {
                if (in->arg2) tk_die(66, "%s", in->arg2);
                else tk_die(66, "EXISTNOT failed: %s present on drive %c (expected absent)",
                            in->arg, drive);
                return;
            }
            rep_pass("%s %s", vn, in->arg);
            ip++; break;
        }
        case OP_MOUNT: {
            char letter = in->arg[0];
            const char *path = in->arg2 ? in->arg2 : "";
            int r;
#ifdef FIF_LOCAL
            r = fif_local_mount(letter, path, 0);
#else
            r = -1;
#endif
            if (r != 0) {
                const char *why = (r == -1) ? "bad drive letter"
                                : (r == -2) ? "path not found"
                                : (r == -3) ? "mount failed (won't fit / can't scan)"
                                            : "FIF=local not active";
                tk_die(66, ".MOUNT %c: %s -> %s", letter, path, why);
                return;
            }
            fprintf(stderr, "cpmemutk: mounted %c: <- %s\n", letter, path);
            if (g_log) fprintf(g_log, "[cpmemutk] mounted %c: <- %s\n", letter, path);
            ip++; break;
        }
        case OP_UNMOUNT: {
            char letter = in->arg[0];
            int r;
#ifdef FIF_LOCAL
            r = fif_local_unmount(letter);
#else
            r = -1;
#endif
            if (r != 0) { tk_die(66, ".UNMOUNT %c: bad drive letter", letter); return; }
            fprintf(stderr, "cpmemutk: unmounted %c:\n", letter);
            ip++; break;
        }
        case OP_RELOAD: {
            int r;
            if (!in->arg || !in->arg[0] ||
                !strcmp(in->arg, "all") || !strcmp(in->arg, "ALL")) {
#ifdef FIF_LOCAL
                r = fif_local_reload_all();
#else
                r = -1;
#endif
                if (r < 0) { tk_die(66, ".RELOAD all: cannot reload diskmap"); return; }
                fprintf(stderr, "cpmemutk: reloaded all (%d drive(s))\n", r);
            } else {
                char letter = in->arg[0];
#ifdef FIF_LOCAL
                r = fif_local_reload(letter);
#else
                r = -1;
#endif
                if (r != 0) {
                    const char *why = (r == -2) ? "nothing mounted"
                                    : (r == -3) ? "re-mount failed" : "bad drive letter";
                    tk_die(66, ".RELOAD %c: %s", letter, why);
                    return;
                }
                fprintf(stderr, "cpmemutk: reloaded %c:\n", letter);
            }
            ip++; break;
        }
        case OP_SAVE: {
            int r;
#ifdef FIF_LOCAL
            r = fif_local_save();
#else
            r = -1;
#endif
            if (r != 0) { tk_die(66, ".SAVE: cannot write diskmap"); return; }
            fprintf(stderr, "cpmemutk: saved diskmap\n");
            ip++; break;
        }
        case OP_GET: {
            char drive = 0; const char *name = NULL;
            if (in->arg[0] && in->arg[1] == ':') { drive = in->arg[0]; name = in->arg + 2; }
            if (!drive || !name || !*name) {
                tk_die(2, ".GET needs B:NAME (got \"%s\")", in->arg); return;
            }
            int present;
#ifdef FIF_LOCAL
            present = fif_local_file_exists(drive, 0, name);
#else
            present = -1;
#endif
            if (present < 0) {
                tk_die(66, ".GET %s: drive %c is not a mounted directory disk", in->arg, drive);
                return;
            }
            if (!present) {
                tk_die(66, ".GET %s: not found on drive %c (user 0)", in->arg, drive);
                return;
            }
            char src[600]; src[0] = 0;
#ifdef FIF_LOCAL
            fif_local_host_path(drive, 0, name, src, sizeof src);
#endif
            char dst[700];
            if (!in->arg2 || !in->arg2[0]) {
                snprintf(dst, sizeof dst, "%s", base_name(src));
            } else {
                size_t L = strlen(in->arg2);
                char last = in->arg2[L - 1];
                if (last == '/' || last == '\\')
                    snprintf(dst, sizeof dst, "%s%s", in->arg2, base_name(src));
                else
                    snprintf(dst, sizeof dst, "%s", in->arg2);
            }
            int rc = copy_file(src, dst);
            if (rc != 0) { tk_die(66, ".GET %s -> %s failed (rc %d)", in->arg, dst, rc); return; }
            fprintf(stderr, "cpmemutk: got %s -> %s\n", in->arg, dst);
            ip++; break;
        }
        case OP_PUT: {
            if (!in->arg2 || !in->arg2[0] || in->arg2[1] != ':') {
                tk_die(2, ".PUT needs a destination drive B: (got \"%s\")",
                       in->arg2 ? in->arg2 : "");
                return;
            }
            char drive = in->arg2[0];
            const char *rn = in->arg2 + 2;                  /* "" if just "B:" */
            const char *destname = (rn && *rn) ? rn : base_name(in->arg);
            char dst[700]; int hp;
#ifdef FIF_LOCAL
            hp = fif_local_host_path(drive, 0, destname, dst, sizeof dst);
#else
            hp = -1;
#endif
            if (hp != 0) {
                tk_die(66, ".PUT -> %c: drive is not a mounted directory disk", drive);
                return;
            }
            int rc = copy_file(in->arg, dst);
            if (rc != 0) {
                tk_die(66, ".PUT %s -> %c:%s failed (rc %d)", in->arg, drive, destname, rc);
                return;
            }
            /* refresh so CP/M sees the new file (safe only if it hasn't logged
             * the drive in yet — else the [B1] disk-change halt). */
            int rl;
#ifdef FIF_LOCAL
            rl = fif_local_reload(drive);
#else
            rl = -1;
#endif
            if (rl != 0) {
                tk_die(66, ".PUT %s: reload of %c failed (rc %d)", in->arg, drive, rl);
                return;
            }
            fprintf(stderr, "cpmemutk: put %s -> %c:%s\n", in->arg, drive, destname);
            ip++; break;
        }
        case OP_LABEL:
            ip++; break;
        case OP_GOTO:
            ip = in->num;          /* the matching .LABEL (a no-op on next step) */
            break;
        case OP_IF:
            ip = output_contains(in->arg) ? ip + 1 : in->num + 1;
            break;
        case OP_IFNOT:
            ip = !output_contains(in->arg) ? ip + 1 : in->num + 1;
            break;
        case OP_IFEXIST: {
            int r = eval_exist(in->arg, "IFEXIST");
            if (r < 0) return;
            ip = r ? ip + 1 : in->num + 1;
            break;
        }
        case OP_IFNOTEXIST: {
            int r = eval_exist(in->arg, "IFNOTEXIST");
            if (r < 0) return;
            ip = !r ? ip + 1 : in->num + 1;
            break;
        }
        case OP_ELSE:
            ip = in->num + 1;      /* only reached by then-body fall-through -> past ENDIF */
            break;
        case OP_ENDIF:
            ip++; break;
        case OP_CAPTURE: {
            /* arg = var name, arg2 = marker. Capture the rest of the line that
             * follows the first occurrence of marker in the last output. */
            if (!in->arg || !in->arg[0] || !in->arg2) {
                tk_die(2, ".CAPTURE needs: .CAPTURE name marker"); return;
            }
            size_t start = 0;
            while (start < cap_len && cap[start] != '\n') start++;   /* skip echo line */
            if (start < cap_len) start++;
            size_t ml = strlen(in->arg2); long pos = -1;
            for (size_t i = start; ml && i + ml <= cap_len; i++)
                if (memcmp(cap + i, in->arg2, ml) == 0) { pos = (long)(i + ml); break; }
            if (pos < 0) {
                tk_die(g_exit_code ? g_exit_code : 1,
                       ".CAPTURE %s: marker \"%s\" not found in output of `%s`",
                       in->arg, in->arg2, g_last_cmd);
                return;
            }
            char val[512]; size_t o = 0;
            for (long i = pos; i < (long)cap_len && cap[i] != '\r' && cap[i] != '\n'
                               && o < sizeof val - 1; i++)
                val[o++] = cap[i];
            val[o] = 0;
            char *s = val; while (*s == ' ' || *s == '\t') s++;
            size_t vl = strlen(s);
            while (vl > 0 && (s[vl-1] == ' ' || s[vl-1] == '\t')) s[--vl] = 0;
            var_set(in->arg, s);
            fprintf(stderr, "cpmemutk: captured $%s = \"%s\"\n", in->arg, s);
            if (g_log) fprintf(g_log, "[cpmemutk] captured $%s = \"%s\"\n", in->arg, s);
            ip++; break;
        }
        case OP_PRINT: {
            char msg[1024]; expand(in->arg, msg, sizeof msg);
            fprintf(stderr, "%s\n", msg);
            if (g_log) fprintf(g_log, "[cpmemutk] %s\n", msg);
            ip++; break;
        }
        case OP_TIMEOUT:
            g_timeout_s = in->num > 0 ? in->num : 60;
            ip++; break;
        case OP_EXIT:
            g_exit_code = in->num;
            g_stop = 1; tty_request_stop();
            return;
        }
    }
    /* fell off the end with no EXIT */
    g_exit_code = 0;
    g_stop = 1; tty_request_stop();
}

/* The script engine. Driven from two places (CP/M reads the console either by
 * blocking in tty_rx -> idle hook, OR by busy-polling the SIO status register
 * -> we call this between CPU batches). Both are gated by prompt detection, so
 * calling it often is harmless/idempotent. */
static void tk_pump(void) {
    if (g_stop) return;

    switch (phase) {
    case PH_BOOT:
        if (!boot_sent) {                     /* MEMON/80 is at its prompt */
            boot_sent = 1;
            cap_reset();
            inject_line("BO");
            phase = PH_RUN;
            cmd_deadline = GetTickCount() + 30000;   /* 30s to reach A> */
        }
        break;
    case PH_RUN:
        if (ends_with_cpm_prompt()) {
            phase = PH_PROMPT;                 /* command finished (CCP prompt) */
            g_last_cmd_ms = GetTickCount() - g_cmd_start;
        } else if (ends_with_star_prompt() && cap_len == prev_cap_len) {
            phase = PH_PROMPT;                 /* tool stranded at its '*' prompt
                                                * (stable = no new output since the
                                                * previous pump) — let the script's
                                                * .CHECKNOT "*" / .CHECK catch it */
            g_last_cmd_ms = GetTickCount() - g_cmd_start;
        } else if ((long)(GetTickCount() - cmd_deadline) > 0) {
            tk_die(g_exit_code ? g_exit_code : 124,
                   "TIMEOUT (%ds) waiting for prompt after `%s`", g_timeout_s, g_last_cmd);
        }
        break;
    case PH_PROMPT:
        advance_script();
        break;
    }
    prev_cap_len = cap_len;     /* track output growth for the stability guard */
}

/* ---- arg parsing + script loader --------------------------------------- */
static char *dupz(const char *s) { char *p = malloc(strlen(s) + 1); if (p) strcpy(p, s); return p; }

/* The argument is the rest of the line. If it starts with a double-quote the
 * quoted span is taken (preserving leading/trailing spaces); otherwise the
 * whole remaining line is taken with surrounding whitespace trimmed. */
static char *rest_of_line(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    char buf[1024]; size_t o = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && o < sizeof buf - 1) buf[o++] = *p++;
    } else {
        while (*p && *p != '\r' && *p != '\n' && o < sizeof buf - 1) buf[o++] = *p++;
        while (o > 0 && (buf[o-1] == ' ' || buf[o-1] == '\t')) o--;  /* trim trailing ws */
    }
    buf[o] = 0;
    return dupz(buf);
}

/* Split "target [ : message]" on the first " : " (space-colon-space, so a
 * drive colon in "B:NAME" is never mistaken for the separator). *t gets the
 * trimmed target, *m the trimmed message or NULL. */
static void parse_target_msg(const char *p, char **t, char **m) {
    while (*p == ' ' || *p == '\t') p++;
    const char *sep = NULL;
    for (const char *q = p; *q && *q != '\r' && *q != '\n'; q++)
        if (q[0] == ' ' && q[1] == ':' && q[2] == ' ') { sep = q; break; }
    const char *tend = sep ? sep : p + strcspn(p, "\r\n");
    while (tend > p && (tend[-1] == ' ' || tend[-1] == '\t')) tend--;
    char buf[1024]; size_t tl = (size_t)(tend - p);
    if (tl >= sizeof buf) tl = sizeof buf - 1;
    memcpy(buf, p, tl); buf[tl] = 0;
    *t = dupz(buf);
    if (sep) {
        const char *ms = sep + 3;
        while (*ms == ' ' || *ms == '\t') ms++;
        size_t ml = strcspn(ms, "\r\n");
        while (ml > 0 && (ms[ml-1] == ' ' || ms[ml-1] == '\t')) ml--;
        if (ml >= sizeof buf) ml = sizeof buf - 1;
        memcpy(buf, ms, ml); buf[ml] = 0;
        *m = dupz(buf);
    } else *m = NULL;
}

/* Split the rest-of-line into up to two whitespace-separated tokens ("quoted"
 * spans preserved). *a = first token (or ""), *b = second token (or NULL). */
static void split2(const char *p, char **a, char **b) {
    char *toks[2] = { NULL, NULL };
    int n = 0;
    while (*p && n < 2) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\r' || *p == '\n') break;
        char buf[600]; size_t o = 0;
        if (*p == '"') {
            p++;
            while (*p && *p != '"' && o < sizeof buf - 1) buf[o++] = *p++;
            if (*p == '"') p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n'
                   && o < sizeof buf - 1) buf[o++] = *p++;
        }
        buf[o] = 0; toks[n++] = dupz(buf);
    }
    *a = toks[0] ? toks[0] : dupz("");
    *b = toks[1];
}

static int load_script(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cpmemutk: cannot open script %s\n", path); return -1; }
    char line[1100];
    int cap_lines = 16;
    prog = malloc(sizeof(instr_t) * cap_lines);
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        /* blank line or full-line comment */
        if (*p == '#' || *p == ';' || *p == '\0' || *p == '\r' || *p == '\n') continue;

        if (prog_n >= cap_lines) { cap_lines *= 2; prog = realloc(prog, sizeof(instr_t) * cap_lines); }
        instr_t *in = &prog[prog_n];
        in->arg = NULL; in->arg2 = NULL; in->num = 0;

        if (*p != '.') {
            /* RAW MODE: a bare line is a CP/M command, sent verbatim. */
            in->op = OP_COMMAND;
            in->arg = rest_of_line(p);
            prog_n++;
            continue;
        }

        /* dotted control verb: .CHECK .CHECKNOT .PRINT .COMMAND .TIMEOUT .EXIT */
        p++;                                   /* past the '.' */
        char verb[16]; int vi = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && vi < 15) verb[vi++] = *p++;
        verb[vi] = 0;
        for (int i = 0; verb[i]; i++) if (verb[i] >= 'a' && verb[i] <= 'z') verb[i] -= 32;

        if      (!strcmp(verb, "CHECK"))    { in->op = OP_CHECK;    in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "CHECKNOT")) { in->op = OP_CHECKNOT; in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "EXPECT"))   { in->op = OP_EXPECT;   in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "EXPECTNOT")){ in->op = OP_EXPECTNOT; in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "WARN"))     { in->op = OP_WARN;     parse_target_msg(p, &in->arg, &in->arg2); }
        else if (!strcmp(verb, "EXIST"))    { in->op = OP_EXIST;    parse_target_msg(p, &in->arg, &in->arg2); }
        else if (!strcmp(verb, "EXISTNOT")) { in->op = OP_EXISTNOT; parse_target_msg(p, &in->arg, &in->arg2); }
        else if (!strcmp(verb, "MOUNT"))    { in->op = OP_MOUNT;    split2(p, &in->arg, &in->arg2); }
        else if (!strcmp(verb, "UNMOUNT"))  { in->op = OP_UNMOUNT;  in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "RELOAD"))   { in->op = OP_RELOAD;   in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "SAVE"))     { in->op = OP_SAVE; }
        else if (!strcmp(verb, "GET"))      { in->op = OP_GET;      split2(p, &in->arg, &in->arg2); }
        else if (!strcmp(verb, "PUT"))      { in->op = OP_PUT;      split2(p, &in->arg, &in->arg2); }
        else if (!strcmp(verb, "LABEL"))    { in->op = OP_LABEL;    in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "GOTO"))     { in->op = OP_GOTO;     in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "IF"))       { in->op = OP_IF;       in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "IFNOT"))    { in->op = OP_IFNOT;    in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "IFEXIST"))  { in->op = OP_IFEXIST;  in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "IFNOTEXIST")){ in->op = OP_IFNOTEXIST; in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "ELSE"))     { in->op = OP_ELSE; }
        else if (!strcmp(verb, "ENDIF"))    { in->op = OP_ENDIF; }
        else if (!strcmp(verb, "CAPTURE"))  { in->op = OP_CAPTURE;  split2(p, &in->arg, &in->arg2); }
        else if (!strcmp(verb, "PRINT"))    { in->op = OP_PRINT;    in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "COMMAND"))  { in->op = OP_COMMAND;  in->arg = rest_of_line(p); }
        else if (!strcmp(verb, "TIMEOUT"))  { in->op = OP_TIMEOUT;  in->num = atoi(p); }
        else if (!strcmp(verb, "EXIT"))     { in->op = OP_EXIT;     in->num = atoi(p); }
        else { fprintf(stderr, "cpmemutk: unknown control verb '.%s'\n", verb); fclose(f); return -1; }
        prog_n++;
    }
    fclose(f);

    /* Link .IF/.ELSE/.ENDIF blocks: each .IF* and .ELSE gets num = the index
     * of its matching .ELSE/.ENDIF (the skip target). */
    int stk[64], ssp = 0;
    for (int i = 0; i < prog_n; i++) {
        switch (prog[i].op) {
        case OP_IF: case OP_IFNOT: case OP_IFEXIST: case OP_IFNOTEXIST:
            if (ssp >= 64) { fprintf(stderr, "cpmemutk: .IF nesting too deep\n"); return -1; }
            stk[ssp++] = i; break;
        case OP_ELSE:
            if (ssp == 0) { fprintf(stderr, "cpmemutk: .ELSE without .IF\n"); return -1; }
            if (prog[stk[ssp-1]].op == OP_ELSE) {
                fprintf(stderr, "cpmemutk: a second .ELSE in one .IF block\n"); return -1;
            }
            prog[stk[ssp-1]].num = i;     /* .IF* skips to this .ELSE */
            stk[ssp-1] = i;               /* .ELSE now awaits its .ENDIF */
            break;
        case OP_ENDIF:
            if (ssp == 0) { fprintf(stderr, "cpmemutk: .ENDIF without .IF\n"); return -1; }
            prog[stk[--ssp]].num = i;      /* .IF-no-else or .ELSE skips to here */
            break;
        default: break;
        }
    }
    if (ssp != 0) { fprintf(stderr, "cpmemutk: %d unclosed .IF block(s)\n", ssp); return -1; }

    /* Resolve .GOTO -> .LABEL index. */
    for (int i = 0; i < prog_n; i++) {
        if (prog[i].op != OP_GOTO) continue;
        int found = -1;
        for (int j = 0; j < prog_n; j++)
            if (prog[j].op == OP_LABEL && !strcmp(prog[j].arg, prog[i].arg)) { found = j; break; }
        if (found < 0) {
            fprintf(stderr, "cpmemutk: .GOTO to undefined label '%s'\n", prog[i].arg);
            return -1;
        }
        prog[i].num = found;
    }
    return 0;
}

/* ---- CI report writer (E3) --------------------------------------------- */
static void xml_escape(const char *s, char *out, size_t outsz) {
    size_t o = 0;
    for (; *s && o + 7 < outsz; s++) {
        switch (*s) {
        case '&': memcpy(out + o, "&amp;",  5); o += 5; break;
        case '<': memcpy(out + o, "&lt;",   4); o += 4; break;
        case '>': memcpy(out + o, "&gt;",   4); o += 4; break;
        case '"': memcpy(out + o, "&quot;", 6); o += 6; break;
        default:  out[o++] = *s; break;
        }
    }
    out[o] = 0;
}

static void write_report(void) {
    if (!g_report_path) return;
    FILE *f = fopen(g_report_path, "wb");
    if (!f) { fprintf(stderr, "cpmemutk: cannot open report %s\n", g_report_path); return; }

    int fails = 0; double total = 0;
    for (int i = 0; i < g_rep_n; i++) {
        if (g_rep[i].status == 1) fails++;
        total += g_rep[i].ms / 1000.0;
    }
    size_t L = strlen(g_report_path);
    int tap = (L >= 4 && !strcmp(g_report_path + L - 4, ".tap"));

    if (tap) {
        fprintf(f, "TAP version 13\n1..%d\n", g_rep_n);
        for (int i = 0; i < g_rep_n; i++) {
            fprintf(f, "%s %d - %s", g_rep[i].status == 1 ? "not ok" : "ok", i + 1, g_rep[i].name);
            if (g_rep[i].cmd && g_rep[i].cmd[0]) fprintf(f, " (%s)", g_rep[i].cmd);
            if (g_rep[i].status == 2) fprintf(f, " # warning");
            fputc('\n', f);
        }
    } else {
        fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
        fprintf(f, "<testsuite name=\"cpmemutk\" tests=\"%d\" failures=\"%d\" errors=\"0\""
                   " skipped=\"0\" time=\"%.3f\">\n", g_rep_n, fails, total);
        for (int i = 0; i < g_rep_n; i++) {
            char nm[1100], cm[300];
            xml_escape(g_rep[i].name, nm, sizeof nm);
            xml_escape(g_rep[i].cmd ? g_rep[i].cmd : "", cm, sizeof cm);
            fprintf(f, "  <testcase name=\"%s\" classname=\"%s\" time=\"%.3f\"",
                    nm, cm, g_rep[i].ms / 1000.0);
            if (g_rep[i].status == 1)
                fprintf(f, ">\n    <failure message=\"%s\">%s</failure>\n  </testcase>\n", nm, nm);
            else if (g_rep[i].status == 2)
                fprintf(f, ">\n    <system-out>warning</system-out>\n  </testcase>\n");
            else
                fprintf(f, "/>\n");
        }
        fprintf(f, "</testsuite>\n");
    }
    fclose(f);
    fprintf(stderr, "cpmemutk: wrote report %s (%d test(s), %d failure(s))\n",
            g_report_path, g_rep_n, fails);
}

/* ---- init (mirrors main.c) --------------------------------------------- */
int main(int argc, char **argv) {
    const char *script_path = NULL, *log_path = NULL;
    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--script") && i+1 < argc) script_path = argv[++i];
        else if (!strcmp(argv[i], "--log")    && i+1 < argc) log_path = argv[++i];
        else if (!strcmp(argv[i], "--report") && i+1 < argc) g_report_path = argv[++i];
        else if (!strcmp(argv[i], "--warnings-as-errors") ||
                 !strcmp(argv[i], "--werror"))               g_werror = 1;
        else if (!strcmp(argv[i], "--quiet"))                g_echo = 0;
        else { fprintf(stderr, "usage: %s --script FILE [--log FILE] [--report FILE.xml|.tap]"
                               " [--warnings-as-errors] [--quiet]\n", argv[0]); return 2; }
    }
    if (!script_path) { fprintf(stderr, "cpmemutk: --script FILE required\n"); return 2; }

    fprintf(stderr, "CPMEMUTK turnkey driver\n");
    mem_rom_clear();
    g_config.control_port   = 0;        /* no control listener in turnkey */
    g_config.catchup_cap_ms = 100;
    g_config.verbose        = 1;

    /* load CPMEMU.CNF next to the exe (build-tk installs tk.cnf as it) */
    char cnf[MAX_PATH];
    if (config_path_next_to_exe(cnf, sizeof cnf) == 0) {
        int rc = config_load(cnf);
        if (rc < 0) { fprintf(stderr, "config: errors in %s\n", cnf); return 2; }
        if (rc == 0) fprintf(stderr, "config: loaded %s\n", cnf);
    }
    /* A build tool wants its disks fast: real-drive timing stays off. */
    if (g_config.fif_timing)
        fprintf(stderr, "cpmemutk: FIF_TIMING ignored (disks run at full speed)\n");

    if (g_config.rom_path) {
        hex_result_t r;
        if (hex_load(g_config.rom_path, HEX_MODE_ROM, NULL, &r) != 0 || !r.any_loaded) {
            fprintf(stderr, "ROM load failed: %s\n", g_config.rom_path); return 2;
        }
        fprintf(stderr, "ROM: %s %04X-%04X\n", g_config.rom_path, r.first_addr, r.last_addr);
    }

    if (load_script(script_path) != 0) return 2;
    if (log_path) { g_log = fopen(log_path, "wb"); if (!g_log) fprintf(stderr, "cpmemutk: cannot open log %s\n", log_path); }

    if (tty_init() != 0) return 3;
    if (!g_echo) tty_set_tx_tap(cap_tap);     /* quiet: capture only, no stdout mirror */
    else         tty_set_tx_tap(cap_tap);     /* (tty_tx still writes stdout) */
    tty_set_idle_hook(tk_pump);

    s100_init();
    io_init();
    if (g_config.vio_enabled) {
        char err[512];
        if (imsai_vio_init(err, sizeof err) != 0) {
            fprintf(stderr, "%s", err); return 2;
        }
    }
    (void)s100_check_overlaps();              /* warn on port overlaps */
    (void)card_desc_check_registered();       /* descriptor vs bus */
    (void)fif_init("127.0.0.1", 13740);       /* harmless probe; FIF=local overrides */
#ifdef FIF_LOCAL
    if (g_config.fif_local_diskmap) {
        int nm = fif_local_enable(g_config.fif_local_diskmap);
        fprintf(stderr, "fif: LOCAL mode - %d drive(s) from %s\n", nm, g_config.fif_local_diskmap);
    } else {
        fprintf(stderr, "cpmemutk: WARNING no FIF_LOCAL in CNF (no local disks)\n");
    }
#endif

    cpu_personality = (g_config.cpu_personality == 1) ? PERS_8080 : PERS_Z80;
    cpu_trap_mode   = (g_config.cpu_trap_mode == 1)   ? TRAP_TRAP : TRAP_NOP;

    if (!g_config.has_autostart) {
        fprintf(stderr, "cpmemutk: WARNING no AUTOSTART in CNF; expected the boot ROM entry\n");
        cpu_reset(0xF800);
    } else {
        cpu_reset(g_config.autostart);
    }
    fprintf(stderr, "cpmemutk: booting + running %s ...\n", script_path);

    /* run loop: cpu_step blocks in tty_rx -> tk_pump drives the script */
    while (!g_stop) {
        for (int i = 0; i < 4096 && !g_stop; i++) {
            cpu_step();
            if (cpu.halted) { tk_die(70, "CPU HALTED unexpectedly at %04X", cpu.pc); break; }
        }
        s100_tick_all();
        tk_pump();        /* drive the script between batches (CONST busy-poll case) */
        /* safety net: timeout even if the CPU is busy-looping (idle hook idle) */
        if (phase == PH_RUN && (long)(GetTickCount() - cmd_deadline) > 0)
            tk_die(g_exit_code ? g_exit_code : 124,
                   "TIMEOUT (%ds, cpu busy) after `%s`", g_timeout_s, g_last_cmd);
    }

    if (g_warn_count > 0) {
        fprintf(stderr, "cpmemutk: %d warning(s)\n", g_warn_count);
        if (g_log) fprintf(g_log, "[cpmemutk] %d warning(s)\n", g_warn_count);
    }
    write_report();
    if (g_log) fclose(g_log);
    s100_shutdown_all();
    fif_shutdown();
    config_free();
    fprintf(stderr, "cpmemutk: exit %d\n", g_exit_code);
    return g_exit_code;
}
