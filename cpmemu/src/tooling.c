/* tooling.c - cpmemu --dump-schema / --dump-default-cnf / --dry-run /
 * --show-companions.
 *
 * PROFILE_EDITOR.md section 8. Everything here is read-only: the card
 * descriptors (card_desc.c) and the real CNF parser (config.c) are the
 * sources; nothing starts the CPU, opens a socket or calls card init.
 *
 * The dry run has to know which cards a config would install without
 * installing them, so card_installed() below restates io_init's rules
 * (and main.c's for the Dazzler). tests\config\dryrun_check.py compares
 * its port map with the live MON> CARDS of every shipped profile. */

#include "tooling.h"
#include "card_desc.h"
#include "companions.h"
#include "config.h"
#include "hex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"

/* ====================================================================== */
/* Small helpers                                                           */
/* ====================================================================== */

static void jstr(const char *s) {
    if (!s) { fputs("null", stdout); return; }
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') { putchar('\\'); putchar(*p); }
        else if (*p == '\n') fputs("\\n", stdout);
        else if (*p == '\t') fputs("\\t", stdout);
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}

static void jhex2(int v) {
    if (v < 0) fputs("null", stdout); else printf("\"%02X\"", v);
}

static const char *decode_name(decode_t d) {
    switch (d) {
    case DECODE_FULL:    return "full";
    case DECODE_BLOCK16: return "block16";
    case DECODE_BLOCK8:  return "block8";
    case DECODE_BLOCK4:  return "block4";
    default:             return "none";
    }
}

static const char *type_name(key_type_t t) {
    switch (t) {
    case KT_BOOL:     return "bool";
    case KT_ENUM:     return "enum";
    case KT_INT:      return "int";
    case KT_HEX8:     return "hex8";
    case KT_HEX16:    return "hex16";
    case KT_STRING:   return "string";
    case KT_PATH:     return "path";
    case KT_HOST:     return "host";
    case KT_HOSTPORT: return "hostport";
    case KT_BACKEND:  return "backend";
    default:          return "drives";
    }
}

static const char *rw_name(uint8_t rw) {
    return rw == PR_R ? "R" : rw == PR_W ? "W" : "RW";
}

/* Ports instance `i` of `d` implements at `base`: out[p] = 1 always,
 * 2 only when `optional` is set (e.g. the SDI's 48KTP port). Roles too. */
static void inst_ports(const card_desc_t *d, int i, int base, int optional,
                       uint8_t out[256], const char *role[256]) {
    if (base < 0) return;
    for (int r = 0; r < d->n_ports; r++) {
        const port_role_t *pr = &d->ports[r];
        if (pr->inst_mask && !(pr->inst_mask & (1u << i))) continue;
        if ((pr->flags & PR_OPTIONAL) && !optional) continue;
        int n = pr->count ? pr->count : 1;
        for (int k = 0; k < n; k++) {
            int p = (base + pr->offset + k) & 0xFF;
            out[p] = (pr->flags & PR_OPTIONAL) ? 2 : 1;
            if (role) role[p] = pr->role;
        }
    }
}

/* "02-05 08" for the ports set in `set`. */
static void port_ranges(const uint8_t set[256], char *buf, size_t n) {
    size_t o = 0;
    buf[0] = 0;
    for (int p = 0; p < 256; p++) {
        if (!set[p]) continue;
        int q = p;
        while (q + 1 < 256 && set[q + 1]) q++;
        int w = (q > p) ? snprintf(buf + o, n - o, "%s%02X-%02X", o ? " " : "", p, q)
                        : snprintf(buf + o, n - o, "%s%02X", o ? " " : "", p);
        if (w < 0 || (size_t)w >= n - o) break;
        o += (size_t)w;
        p = q;
    }
}

/* Whole decoded block for a block-decoded card, else just its own ports. */
static void decoded_block(const card_desc_t *d, int base, uint8_t out[256]) {
    int size = d->decode == DECODE_BLOCK16 ? 16 : d->decode == DECODE_BLOCK8 ? 8 :
               d->decode == DECODE_BLOCK4 ? 4 : 0;
    if (!size || base < 0) return;
    int start = base & ~(size - 1);
    for (int k = 0; k < size; k++) out[(start + k) & 0xFF] = 1;
}

/* ====================================================================== */
/* --dump-schema                                                           */
/* ====================================================================== */

static void dump_key(const key_desc_t *k) {
    printf("        {\"key\": "); jstr(k->key);
    printf(", \"type\": \"%s\", \"default\": ", type_name(k->type));
    jstr(k->def);
    if (k->choices) {
        printf(", \"choices\": [");
        const char *s = k->choices;
        int first = 1;
        while (*s) {
            const char *e = strchr(s, '|');
            size_t len = e ? (size_t)(e - s) : strlen(s);
            char item[64];
            if (len >= sizeof item) len = sizeof item - 1;
            memcpy(item, s, len); item[len] = 0;
            printf("%s", first ? "" : ", "); jstr(item);
            first = 0;
            s += len + (e ? 1 : 0);
            if (!e) break;
        }
        printf("]");
    }
    if (k->type == KT_INT || k->type == KT_HEX8 || k->type == KT_HEX16)
        printf(", \"min\": %ld, \"max\": %ld", k->min, k->max);
    printf(", \"flags\": [");
    const char *fl[] = { "enable", "required", "relative_to_cnf", "alias", "global_only" };
    int first = 1;
    for (int b = 0; b < 5; b++)
        if (k->flags & (1u << b)) { printf("%s\"%s\"", first ? "" : ", ", fl[b]); first = 0; }
    printf("]");
    if (k->alias_of) { printf(", \"alias_of\": "); jstr(k->alias_of); }
    printf(", \"per_instance\": %s", strchr(k->key, '@') ? "true" : "false");
    printf(", \"help\": "); jstr(k->help);
    if (k->suggest) { printf(", \"suggest\": "); jstr(k->suggest); }
    printf("}");
}

int tooling_dump_schema(void) {
    printf("{\n  \"cpmemu_version\": "); jstr(CPMEMU_VERSION);
    printf(",\n  \"schema_version\": 1,\n");
    printf("  \"key_note\": \"'@' in a key is the instance name (SIO2B_CHA)\",\n");
    printf("  \"cards\": [\n");
    for (int c = 0; c < card_desc_count(); c++) {
        const card_desc_t *d = card_desc_at(c);
        printf("    {\n      \"id\": "); jstr(d->id);
        printf(", \"title\": "); jstr(d->title);
        printf(", \"maker\": "); jstr(d->maker);
        printf(",\n      \"s100_name\": "); jstr(d->s100_name);
        printf(", \"decode\": \"%s\", \"base_step\": %d", decode_name(d->decode),
               d->base_step);
        printf(", \"share_group\": "); jstr(d->share_group);
        printf(",\n      \"verified\": "); jstr(d->verified && *d->verified ? d->verified : NULL);
        printf(", \"notes\": "); jstr(d->notes);
        printf(",\n      \"max_instances\": %d, \"instances\": [", d->n_inst);
        for (int i = 0; i < d->n_inst; i++) {
            uint8_t set[256] = { 0 };
            char pr[128];
            inst_ports(d, i, d->inst[i].base, 0, set, NULL);  /* no optional */
            port_ranges(set, pr, sizeof pr);
            printf("%s\n        {\"name\": ", i ? "," : ""); jstr(d->inst[i].name);
            printf(", \"base_default\": "); jhex2(d->inst[i].base);
            printf(", \"ports_at_default\": "); jstr(d->inst[i].base >= 0 && d->n_ports ? pr : NULL);
            /* Editor-only starting values for when this instance is switched on. */
            printf(", \"start\": {");
            int sf = 1;
            for (int s = 0; s < card_desc_start_count(); s++) {
                const card_start_t *st = card_desc_start_at(s);
                if (_stricmp(st->inst, d->inst[i].name) != 0) continue;
                printf("%s", sf ? "" : ", "); jstr(st->key); printf(": "); jstr(st->value);
                sf = 0;
            }
            printf("}}");
        }
        printf("]");
        if (d->base_step >= 4) {
            printf(",\n      \"base_choices\": [");
            int first = 1;
            for (int b = 0; b < 256; b++)
                if (!card_desc_base_problem(d, b)) {
                    printf("%s\"%02X\"", first ? "" : ", ", b);
                    first = 0;
                }
            printf("]");
        }
        printf(",\n      \"ports\": [");
        for (int r = 0; r < d->n_ports; r++) {
            const port_role_t *pr = &d->ports[r];
            printf("%s\n        {\"offset\": \"%02X\", \"count\": %d, \"rw\": \"%s\", \"role\": ",
                   r ? "," : "", pr->offset, pr->count ? pr->count : 1, rw_name(pr->rw));
            jstr(pr->role);
            printf(", \"optional\": %s, \"shared\": %s",
                   (pr->flags & PR_OPTIONAL) ? "true" : "false",
                   (pr->flags & PR_SHARED) ? "true" : "false");
            if (pr->inst_mask) {
                printf(", \"instances\": [");
                int first = 1;
                for (int i = 0; i < d->n_inst; i++)
                    if (pr->inst_mask & (1u << i)) {
                        printf("%s", first ? "" : ", "); jstr(d->inst[i].name);
                        first = 0;
                    }
                printf("]");
            }
            printf("}");
        }
        printf("],\n      \"keys\": [\n");
        for (int k = 0; k < d->n_keys; k++) {
            dump_key(&d->keys[k]);
            printf("%s\n", k + 1 < d->n_keys ? "," : "");
        }
        printf("      ]\n    }%s\n", c + 1 < card_desc_count() ? "," : "");
    }
    printf("  ],\n  \"rules\": [\n");
    printf("    {\"kind\": \"exclusive\", \"cards\": [\"FIF\", \"DCDD\", \"CFDC\", \"TARBELL\"], "
           "\"note\": \"one disk controller at a time; the last one enabled wins\"},\n");
    printf("    {\"kind\": \"requires\", \"card\": \"SOUND_MIDI\", \"needs\": \"SOUND\"},\n");
    printf("    {\"kind\": \"replaces\", \"card\": \"CROMEMCO_BANK\", \"replaces\": \"MMU\", "
           "\"note\": \"both use port 40h; CROMEMCO_BANK wins\"},\n");
    printf("    {\"kind\": \"suppressed_by\", \"card\": \"SIO\", "
           "\"by\": [\"SIO2\", \"SIO88\", \"TUART\", \"VDM_KBD\"], "
           "\"note\": \"the legacy console only installs when no serial card (or "
           "VDM keyboard, unless SIO_BACKEND is set) does\"},\n");
    printf("    {\"kind\": \"global_only\", \"key\": \"CON_AUX\"},\n");
    printf("    {\"kind\": \"needs_internal_disk\", \"card\": \"DISKVIEW\", "
           "\"note\": \"only with FIF = internal, DCDD, CFDC or TARBELL; the dry-run's "
           "\\\"blocked\\\" list gives the reason for a given profile\"},\n");
    printf("    {\"kind\": \"base_required\", \"instances\": "
           "[\"SIO2C\", \"SIO2D\", \"SIO88C\", \"SIO88D\"]}\n");
    printf("  ]\n}\n");
    return 0;
}

/* ====================================================================== */
/* --dump-default-cnf                                                      */
/* ====================================================================== */

/* The machine default.cnf configures (PROFILE_EDITOR §9): the minimal
 * console machine plus the IMSAI front panel, which cpmemu starts. `cmd` is
 * the "#>" start-command line the profile editor writes under the key
 * (COMPANIONS.md section 9), so --dry-run finds it up to date. */
static const struct { const char *key, *val, *cmd; } k_machine[] = {
    { "ROM",                  "../rom/memon80.hex",             NULL },
    { "CPU_SPEED",            "4",                              NULL },
    { "FIF",                  "internal",                       NULL },
    { "FIF_DISKMAP",          "../disks/FIF/diskmap.json",      NULL },
    { "SIO2",                 "on",                             NULL },
    { "SIO2_CHA",             "cmd",                            NULL },
    { "SIO2_CHA_BAUD",        "9600",                           NULL },
    { "FRONTPANEL",           "on", "frontpanel-display.exe --port 13785" },
    { "FRONTPANEL_AUTOSTART", "on",                             NULL },
};

static int machine_index(const char *key) {
    for (size_t i = 0; i < sizeof k_machine / sizeof k_machine[0]; i++)
        if (_stricmp(k_machine[i].key, key) == 0) return (int)i;
    return -1;
}

static void value_hint(const key_desc_t *k, char *buf, size_t n) {
    switch (k->type) {
    case KT_BOOL:     snprintf(buf, n, "on | off"); break;
    case KT_ENUM: {
        size_t o = 0;
        for (const char *s = k->choices; *s && o + 4 < n; s++) {
            if (*s == '|') { memcpy(buf + o, " | ", 3); o += 3; }
            else buf[o++] = *s;
        }
        buf[o] = 0;
        break;
    }
    case KT_INT:      snprintf(buf, n, "%ld-%ld", k->min, k->max); break;
    case KT_HEX8:     snprintf(buf, n, "hex %02lX-%02lX", k->min, k->max); break;
    case KT_HEX16:    snprintf(buf, n, "hex 0000-FFFF"); break;
    case KT_PATH:     snprintf(buf, n, (k->flags & KF_REL_CNF)
                               ? "path, relative to this file" : "path"); break;
    case KT_HOST:     snprintf(buf, n, "IPv4 host"); break;
    case KT_HOSTPORT: snprintf(buf, n, "host:port"); break;
    case KT_BACKEND:  snprintf(buf, n, "serial backend, see the top of this file"); break;
    case KT_DRIVES:   snprintf(buf, n, "drive letters, e.g. A,C"); break;
    default:          snprintf(buf, n, "text"); break;
    }
}

/* One key: help comment, then the key line - active if the machine sets
 * it or it is a card's on/off switch, else commented out. `inst_base` is
 * the instance's default base, shown for its _BASE key (-1 = none). */
static void cnf_key(const key_desc_t *k, const char *name, int inst_base) {
    if (k->flags & KF_ALIAS) {
        printf("#   (%s is an older name for %s.)\n", name, k->alias_of);
        return;
    }
    char hint[160];
    value_hint(k, hint, sizeof hint);
    printf("# %s  [%s]\n", k->help, hint);
    int mi = machine_index(name);
    if (mi >= 0) {
        printf("%s = %s\n", name, k_machine[mi].val);
        if (k_machine[mi].cmd) printf("#> %s\n", k_machine[mi].cmd);
    } else if ((k->flags & KF_ENABLE) && k->type == KT_BOOL)
        printf("# %s = on\n", name);        /* cards are off unless listed */
    else {
        char def[16];
        const char *dv = k->def;
        size_t n = strlen(name);
        if (!dv && inst_base >= 0 && n > 5 && _stricmp(name + n - 5, "_BASE") == 0) {
            snprintf(def, sizeof def, "%02X", inst_base);
            dv = def;
        }
        if (dv) printf("# %s = %s\n", name, dv);
        else    printf("# %s =\n", name);
    }
}

static int block_size(decode_t d) {
    return d == DECODE_BLOCK16 ? 16 : d == DECODE_BLOCK8 ? 8 : d == DECODE_BLOCK4 ? 4 : 0;
}

int tooling_dump_default_cnf(void) {
    printf(
"# default.cnf - every CPMEMU setting, generated by \"cpmemu --dump-default-cnf\"\n"
"# (CPMEMU %s). Do not edit by hand: build.bat regenerates it and fails if\n"
"# this copy differs. Copy it to a new name to make your own profile.\n"
"#\n"
"# The machine it sets up is the minimal console machine: the built-in FIF\n"
"# disk core, an IMSAI SIO-2 with channel A on the cpmemu window, and the\n"
"# IMSAI front panel, which cpmemu starts (frontpanel-display). Every card\n"
"# is off unless the profile switches it on, so a profile only needs the\n"
"# cards it fits and their settings.\n"
"#     cpmemu --profile default\n"
"# At MON> type GO F800, then BO, to boot CP/M.\n"
"#\n"
"# Lines starting with # are comments; remove the # to use a setting\n"
"# (for a card, its \"# NAME = on\" line fits it).\n"
"# Booleans take on/off, yes/no, true/false or 1/0. Hex values may be\n"
"# written 18 or 0x18. INCLUDE <file> pulls in another file; [NAME] starts a\n"
"# section whose keys get the NAME_ prefix ([SIO2] CHA = cmd is SIO2_CHA).\n"
"# Lines starting with #: are the welcome text, shown before the first\n"
"# MON> prompt (MON> WELCOME shows it again).\n"
"#\n"
"# Serial backends (any channel, printer or relay):\n"
"#   cmd                      the cpmemu window\n"
"#   tcp-listen:PORT          wait for a connection on 127.0.0.1:PORT\n"
"#   tcp:HOST:PORT            connect out\n"
"#   com:COMn[:baud[,DPS]]    a host serial port\n"
"#   modem:[opts]             Hayes modem emulation\n"
"#   file:PATH                write to a file\n"
"#   midi:[index]             a host MIDI device\n"
"#   vio:                     the IMSAI VIO keyboard\n"
"#   off                      nothing\n"
"\n"
"#: **************************************************************\n"
"#: * default - IMSAI 8080 with the FIF disk controller\n"
"#: *\n"
"#: * To boot CP/M:\n"
"#: *   At MON> type: GO F800\n"
"#: *   At >    type: BO\n"
"#: * To return to the MON> prompt press: <Ctrl>\\\n"
"#: * To exit CPMEMU type QUIT at MON>\n"
"#: *   (on Windows <Ctrl><Break> also works)\n"
"#: * Monitor help at the MON> prompt:\n"
"#: *   Type HELP\n"
"#: *   Press <F1> - it is context sensitive: CARDS<F1>\n"
"#: * WELCOME at MON> shows this text again.\n"
"#: **************************************************************\n"
        , CPMEMU_VERSION);

    for (int c = 0; c < card_desc_count(); c++) {
        const card_desc_t *d = card_desc_at(c);
        printf("\n# ===== %s", d->title);
        if (strcmp(d->maker, "emulator") != 0) printf(" (%s)", d->maker);
        printf(" =====\n");
        if (d->n_ports) {
            if (d->n_inst == 1 && d->inst[0].base >= 0) {
                uint8_t set[256] = { 0 };
                char pr[128];
                inst_ports(d, 0, d->inst[0].base, 0, set, NULL);
                port_ranges(set, pr, sizeof pr);
                printf("# Ports: %s", pr);
                if (d->base_step) printf(" (moves with the base)");
                printf("\n");
            }
            int bs = block_size(d->decode);
            if (bs) printf("# Decodes a%s %d-port block.\n", bs == 8 ? "n" : "", bs);
        }
        if (d->notes) printf("# %s\n", d->notes);

        /* Card-wide keys first, then each instance's '@' keys. */
        for (int k = 0; k < d->n_keys; k++)
            if (!strchr(d->keys[k].key, '@'))
                cnf_key(&d->keys[k], d->keys[k].key,
                        d->n_inst == 1 ? d->inst[0].base : -1);
        int has_inst_keys = 0;
        for (int k = 0; k < d->n_keys; k++)
            if (strchr(d->keys[k].key, '@')) has_inst_keys = 1;
        if (!has_inst_keys) continue;
        for (int i = 0; i < d->n_inst; i++) {
            printf("# --- %s", d->inst[i].name);
            if (d->inst[i].base >= 0) {
                uint8_t set[256] = { 0 };
                char pr[128];
                inst_ports(d, i, d->inst[i].base, 0, set, NULL);
                port_ranges(set, pr, sizeof pr);
                printf(": ports %s", pr);
            } else {
                printf(": no default address - set %s_BASE", d->inst[i].name);
            }
            printf(" ---\n");
            for (int k = 0; k < d->n_keys; k++) {
                const char *t = d->keys[k].key;
                const char *at = strchr(t, '@');
                if (!at) continue;
                char name[96];
                snprintf(name, sizeof name, "%.*s%s%s", (int)(at - t), t,
                         d->inst[i].name, at + 1);
                cnf_key(&d->keys[k], name, d->inst[i].base);
            }
        }
    }
    return 0;
}

/* ====================================================================== */
/* --dry-run                                                               */
/* ====================================================================== */

typedef struct { char *key, *val, *file, *section; int line; } key_rec_t;
typedef struct { int is_error; char *file; int line; char *msg; } diag_rec_t;

static key_rec_t  *g_keys;  static int g_nkeys, g_capkeys;
static diag_rec_t *g_diags; static int g_ndiags, g_capdiags;

static char *sdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void on_key(const char *key, const char *val, const char *file,
                   int line, const char *section) {
    if (g_nkeys == g_capkeys) {
        g_capkeys = g_capkeys ? g_capkeys * 2 : 64;
        g_keys = (key_rec_t *)realloc(g_keys, (size_t)g_capkeys * sizeof *g_keys);
        if (!g_keys) exit(3);
    }
    key_rec_t *r = &g_keys[g_nkeys++];
    r->key = sdup(key); r->val = sdup(val); r->file = sdup(file);
    r->line = line; r->section = sdup(section);
}

static void add_diag(int is_error, const char *file, int line, const char *msg) {
    if (g_ndiags == g_capdiags) {
        g_capdiags = g_capdiags ? g_capdiags * 2 : 16;
        g_diags = (diag_rec_t *)realloc(g_diags, (size_t)g_capdiags * sizeof *g_diags);
        if (!g_diags) exit(3);
    }
    diag_rec_t *r = &g_diags[g_ndiags++];
    r->is_error = is_error; r->file = sdup(file); r->line = line; r->msg = sdup(msg);
}

static void on_diag(int is_error, const char *file, int line, const char *msg) {
    add_diag(is_error, file, line, msg);
}

static int spec_explicit_off(const char *s) {
    return s && *s && (_stricmp(s, "off") == 0 || _stricmp(s, "none") == 0 ||
                       _stricmp(s, "disabled") == 0);
}
static int spec_off(const char *s) { return !s || !*s || spec_explicit_off(s); }

static int uart_installed(const char *id, int i) {
    const cfg_uart_card_t *c = strcmp(id, "SIO2") == 0 ? &g_config.sio2[i]
                                                       : &g_config.sio88[i];
    /* Switched on = fitted, channels or not (io_init). */
    return i < CFG_UART_INSTANCES && c->enabled &&
           card_desc_effective_base(card_desc_find(id), i) >= 0;
}

static int tuart_on(const char *inst) {
    if (_stricmp(inst, "TUART0A") == 0) return g_config.tuart0a_enabled;
    if (_stricmp(inst, "TUART1A") == 0) return g_config.tuart1a_enabled;
    return g_config.tuart1b_enabled;
}

/* Would io_init / main install instance i of card d under g_config?
 * Mirrors io.c io_init() and main.c's Dazzler install. */
static int card_installed(const card_desc_t *d, int i) {
    const char *id = d->id;
    if (!strcmp(id, "SIO2") || !strcmp(id, "SIO88")) return uart_installed(id, i);
    if (!strcmp(id, "TUART"))    return tuart_on(d->inst[i].name);
    if (!strcmp(id, "SIO")) {
        for (int k = 0; k < CFG_UART_INSTANCES; k++)
            if (uart_installed("SIO2", k) || uart_installed("SIO88", k)) return 0;
        if (g_config.tuart0a_enabled || g_config.tuart1a_enabled ||
            g_config.tuart1b_enabled) return 0;
        if (g_config.vdm_enabled && g_config.vdm_kbd &&
            !g_config.sio_backend_spec) return 0;     /* io.c: the VDM keyboard */
        return !spec_explicit_off(g_config.sio_backend_spec);
    }
    if (!strcmp(id, "FIF"))      return g_config.fif_enabled;
    if (!strcmp(id, "CPA"))      return g_config.cpa_enabled || g_config.frontpanel_enabled;
    if (!strcmp(id, "FRONTPANEL")) return g_config.frontpanel_enabled;
    if (!strcmp(id, "DISKVIEW"))
        return g_config.diskview_enabled && !config_diskview_blocked();
    if (!strcmp(id, "DCDD"))     return g_config.dcdd_enabled;
    if (!strcmp(id, "CFDC"))     return g_config.cfdc_enabled;
    if (!strcmp(id, "TARBELL"))  return g_config.tarbell_enabled;
    if (!strcmp(id, "WDI"))      return g_config.wdi_enabled;
    if (!strcmp(id, "DAZZLER"))  return g_config.dazzler_enabled;
    if (!strcmp(id, "SDI"))      return g_config.sdi_enabled;
    if (!strcmp(id, "VIO"))      return g_config.vio_enabled;
    if (!strcmp(id, "VDM"))      return g_config.vdm_enabled;
    if (!strcmp(id, "VDM_KBD"))  return g_config.vdm_enabled && g_config.vdm_kbd;
    if (!strcmp(id, "CUTS"))     return g_config.cuts_enabled;
    if (!strcmp(id, "CROMEMCO_BANK")) return g_config.cromemco_bank_enabled;
    if (!strcmp(id, "MMU"))      return g_config.mmu_enabled && !g_config.cromemco_bank_enabled;
    if (!strcmp(id, "RTC"))      return g_config.rtc_enabled;
    if (!strcmp(id, "D7A"))      return g_config.d7a_enabled;
    if (!strcmp(id, "APU"))      return g_config.apu_enabled;
    if (!strcmp(id, "SOUND"))    return g_config.sound_enabled;
    if (!strcmp(id, "SOUND_MIDI"))
        return g_config.sound_enabled && g_config.sound_midi_enabled &&
               !spec_explicit_off(g_config.sound_midi_backend_spec);
    if (!strcmp(id, "PTR300"))
        return g_config.ptr300_enabled == 1 ||
               (g_config.ptr300_enabled == -1 && !spec_off(g_config.ptr300_backend_spec));
    return 0;
}

/* Optional ports that are live under this config. */
static int optional_live(const card_desc_t *d) {
    return !strcmp(d->id, "SDI") && g_config.sdi_48ktp > 0;
}

#define MAX_ON_PORT 8
typedef struct {
    const card_desc_t *d;
    int inst;
    const char *role;   /* NULL = decoded only */
} port_user_t;

static port_user_t g_port[256][MAX_ON_PORT];
static int         g_nport[256];

static void put_port(int p, const card_desc_t *d, int i, const char *role) {
    for (int k = 0; k < g_nport[p]; k++)
        if (g_port[p][k].d == d && g_port[p][k].inst == i) {
            if (role) g_port[p][k].role = role;
            return;
        }
    if (g_nport[p] < MAX_ON_PORT)
        g_port[p][g_nport[p]++] = (port_user_t){ d, i, role };
}

/* Implementing users of port p as "A and B", plus whether they all share
 * one share group (no warning then). */
static int implementers(int p, char *names, size_t n) {
    int count = 0, shared = 1;
    const char *group = NULL;
    names[0] = 0;
    for (int k = 0; k < g_nport[p]; k++) {
        const port_user_t *u = &g_port[p][k];
        if (!u->role) continue;
        const char *nm = u->d->inst[u->inst].name;
        size_t o = strlen(names);
        snprintf(names + o, n - o, "%s%s", count ? " and " : "", nm);
        count++;
        /* Shared by design only if the port's role is PR_SHARED in a group. */
        int role_shared = 0;
        for (int r = 0; r < u->d->n_ports; r++)
            if (u->d->ports[r].role == u->role && (u->d->ports[r].flags & PR_SHARED))
                role_shared = 1;
        if (!role_shared || !u->d->share_group) shared = 0;
        else if (group && strcmp(group, u->d->share_group) != 0) shared = 0;
        else group = u->d->share_group;
    }
    return count > 1 && !shared ? count : 0;
}

/* ====================================================================== */
/* Companions (COMPANIONS.md section 5)                                     */
/* ====================================================================== */

/* One warning per _AUTOSTART that is on but can't start its companion. */
static void autostart_warnings(const companion_t *c, int n) {
    for (int i = 0; i < n; i++) {
        if (!c[i].autostart_key || c[i].startable) continue;
        char m[512];
        snprintf(m, sizeof m, "%s is on, but %s can't be started: %s", c[i].key,
                 c[i].program ? c[i].program : "the companion", c[i].reason);
        add_diag(0, NULL, 0, m);
    }
}

/* The "#>" command comments the profile editor writes under each card's
 * on/off line (COMPANIONS.md section 9): warn about one that no longer
 * matches, and - once a profile has any - about a companion without one.
 * Reads the top file and every file a key came from. */
/* A start command as compared with a "#>" line: the program name without
 * ".exe" and every \ read as /. Profiles are shared by Windows and Linux
 * and keep the Windows spelling (LINUX_PORT.md section 6.4); this makes
 * the check agree on both. */
static void cmd_canon(const char *in, char *out, size_t n) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < n; i++) {
        if ((in[i] == '.' && _strnicmp(in + i, ".exe", 4) == 0) &&
            (in[i + 4] == ' ' || in[i + 4] == 0)) { i += 3; continue; }
        out[o++] = in[i] == '\\' ? '/' : in[i];
    }
    out[o] = 0;
}

static void command_comment_warnings(const companion_t *c, int n, const char *top) {
    const char *files[32];
    int nf = 0;
    files[nf++] = top;
    for (int k = 0; k < g_nkeys && nf < 32; k++) {
        const char *f = g_keys[k].file;
        int seen = !f;
        for (int i = 0; i < nf && !seen; i++) seen = _stricmp(files[i], f) == 0;
        if (!seen) files[nf++] = f;
    }

    char want[COMP_MAX][800];
    int  found[COMP_MAX] = { 0 }, nwant = 0, any = 0;
    int  idx[COMP_MAX];
    for (int i = 0; i < n && nwant < COMP_MAX; i++)
        if (c[i].program && c[i].args[0]) {
            companions_command(&c[i], want[nwant], sizeof want[nwant]);
            idx[nwant++] = i;
        }

    for (int i = 0; i < nf; i++) {
        FILE *fp = fopen(files[i], "r");
        if (!fp) continue;
        char line[1024];
        int ln = 0;
        while (fgets(line, sizeof line, fp)) {
            ln++;
            char *t = line;
            while (*t == ' ' || *t == '\t') t++;
            if (t[0] != '#' || t[1] != '>') continue;
            t += 2;
            while (*t == ' ' || *t == '\t') t++;
            size_t len = strlen(t);
            while (len && (t[len - 1] == '\n' || t[len - 1] == '\r' ||
                           t[len - 1] == ' ' || t[len - 1] == '\t')) t[--len] = 0;
            any = 1;
            int match = -1, same_prog = -1;
            for (int w = 0; w < nwant; w++) {
                char ct[1024], cw[800], cp[96];
                cmd_canon(t, ct, sizeof ct);
                cmd_canon(want[w], cw, sizeof cw);
                cmd_canon(c[idx[w]].program, cp, sizeof cp);
                if (strcmp(ct, cw) == 0) { match = w; break; }
                size_t pl = strlen(cp);
                if (same_prog < 0 && _strnicmp(ct, cp, pl) == 0 &&
                    (ct[pl] == ' ' || !ct[pl]) && !found[w]) same_prog = w;
            }
            char m[1200];
            if (match >= 0) { found[match] = 1; continue; }
            if (same_prog >= 0)
                snprintf(m, sizeof m, "\"#> %s\" is out of date; the command is now: %s "
                         "(the profile editor rewrites #> lines on save)", t, want[same_prog]);
            else
                snprintf(m, sizeof m, "\"#> %s\" is not a companion of this profile "
                         "(the profile editor rewrites #> lines on save)", t);
            add_diag(0, files[i], ln, m);
        }
        fclose(fp);
    }
    if (!any) return;            /* a profile the editor hasn't written yet */
    for (int w = 0; w < nwant; w++)
        if (!found[w]) {
            char m[1000];
            snprintf(m, sizeof m, "no \"#> %s\" line for %s (the profile editor adds it "
                     "on save)", want[w], c[idx[w]].program);
            add_diag(0, top, 0, m);
        }
}

/* The companions as a JSON array, its rows indented four spaces. */
static void companions_json(const companion_t *c, int n) {
    printf("[");
    for (int i = 0; i < n; i++) {
        char cmd[800];
        companions_command(&c[i], cmd, sizeof cmd);
        printf("%s\n    {\"id\": ", i ? "," : ""); jstr(c[i].id);
        printf(", \"channel\": "); jstr(c[i].channel[0] ? c[i].channel : NULL);
        printf(", \"program\": "); jstr(c[i].program);
        printf(", \"args\": "); jstr(c[i].program ? c[i].args : NULL);
        printf(", \"command\": "); jstr(c[i].program ? cmd : NULL);
        printf(",\n     \"host\": "); jstr(c[i].host);
        printf(", \"port\": %d, \"connects_to_cpmemu\": %s", c[i].port,
               c[i].connects_in ? "true" : "false");
        printf(", \"autostart_key\": "); jstr(c[i].key);
        printf(", \"autostart\": %s, \"startable\": %s, \"starts\": %s",
               c[i].autostart_key ? "true" : "false",
               c[i].startable ? "true" : "false",
               COMPANION_AUTOSTARTS(&c[i]) ? "true" : "false");
        printf(", \"reason\": "); jstr(c[i].startable ? NULL : c[i].reason);
        printf("}");
    }
    printf("%s]", n ? "\n  " : "");
}

int tooling_show_companions(const char *cnf_path, int is_profile, int json) {
    /* Parser messages still go to stderr; stdout is only the list. */
    int rc = config_load(cnf_path);
    int code = rc < 0 ? 2 : 0;
    if (rc == 1 && is_profile) {
        fprintf(stderr, "config: profile not found: %s\n", cnf_path);
        return 2;
    }

    companion_t c[COMP_MAX];
    int n = companions_resolve(c, COMP_MAX);

    if (json) {
        printf("{\n  \"cpmemu_version\": "); jstr(CPMEMU_VERSION);
        printf(",\n  \"config\": "); jstr(cnf_path);
        printf(",\n  \"exit_code\": %d,\n  \"companions\": ", code);
        companions_json(c, n);
        printf("\n}\n");
        return code;
    }

    if (n == 0) printf("No companion programs.\n");
    for (int i = 0; i < n; i++) {
        if (c[i].startable) {
            char cmd[800];
            companions_command(&c[i], cmd, sizeof cmd);
            printf("%-52s %s", cmd, c[i].autostart_key ? "autostart" : "manual");
            if (c[i].channel[0]) printf("   (%s)", c[i].channel);
            printf("\n");
        } else {
            printf("%s", c[i].program ? c[i].program : c[i].id);
            if (c[i].channel[0]) printf(" (%s)", c[i].channel);
            printf(": not started - %s\n", c[i].reason);
        }
    }
    return code;
}

int tooling_dry_run(const char *cnf_path, int is_profile) {
    config_set_observers(on_key, on_diag);
    int rc = config_load(cnf_path);
    config_set_observers(NULL, NULL);

    int code = 0;
    if (rc < 0) {
        code = 2;
    } else if (rc == 1) {
        if (is_profile) {
            add_diag(1, cnf_path, 0, "profile not found");
            code = 2;
        } else {
            add_diag(0, cnf_path, 0, "no CPMEMU.CNF here; built-in defaults apply");
        }
    }

    /* FIF internal backend: the real start-up loads the diskmap and stops
     * (exit 2) when it can't. Check the same file the same way main.c
     * picks it - FIF_DISKMAP, else diskmap.json in the current folder -
     * without opening any disk. */
    if (g_config.fif_enabled && g_config.fif_backend == FIF_BACKEND_INTERNAL) {
        const char *dm = g_config.fif_local_diskmap
                         ? g_config.fif_local_diskmap : "diskmap.json";
        FILE *f = fopen(dm, "rb");
        if (!f) {
            char m[700];
            snprintf(m, sizeof m, "FIF diskmap cannot be loaded: %s "
                     "(set FIF_DISKMAP, or use FIF = fdcserver)", dm);
            add_diag(1, NULL, 0, m);
            if (code == 0) code = 2;
        } else {
            fclose(f);
        }
    }

    /* ROM: the real start-up loads it and stops on failure. */
    int rom_ok = 0;
    hex_result_t rom = { 0 };
    if (g_config.rom_path) {
        if (hex_load(g_config.rom_path, HEX_MODE_ROM, NULL, &rom) != 0 || !rom.any_loaded) {
            char m[600];
            snprintf(m, sizeof m, "ROM cannot be loaded: %s", g_config.rom_path);
            add_diag(1, NULL, 0, m);
            if (code == 0) code = 2;
        } else {
            rom_ok = 1;
        }
    } else {
        add_diag(0, NULL, 0, "no ROM: 64K RAM, and GO F800 will not boot CP/M");
    }

    /* Port map. */
    memset(g_nport, 0, sizeof g_nport);
    for (int c = 0; c < card_desc_count(); c++) {
        const card_desc_t *d = card_desc_at(c);
        if (!d->n_ports) continue;
        for (int i = 0; i < d->n_inst; i++) {
            if (!card_installed(d, i)) continue;
            int base = card_desc_effective_base(d, i);
            uint8_t impl[256] = { 0 }, dec[256] = { 0 };
            const char *role[256] = { 0 };
            inst_ports(d, i, base, optional_live(d), impl, role);
            decoded_block(d, base, dec);
            for (int p = 0; p < 256; p++) {
                if (impl[p])      put_port(p, d, i, role[p]);
                else if (dec[p])  put_port(p, d, i, NULL);
            }
        }
    }
    /* Overlap warnings, one per run of ports with the same implementers. */
    for (int p = 0; p < 256; p++) {
        char names[256];
        if (!implementers(p, names, sizeof names)) continue;
        int q = p;
        char next[256];
        while (q + 1 < 256 && implementers(q + 1, next, sizeof next) &&
               strcmp(next, names) == 0) q++;
        char m[400];
        if (q > p)
            snprintf(m, sizeof m, "ports %02X-%02X decoded by %s (reads wire-AND, "
                     "writes reach every card)", p, q, names);
        else
            snprintf(m, sizeof m, "port %02X decoded by %s (reads wire-AND, "
                     "writes reach every card)", p, names);
        add_diag(0, NULL, 0, m);
        p = q;
    }

    /* Companion programs (COMPANIONS.md): an _AUTOSTART that can't act. */
    companion_t comp[COMP_MAX];
    int ncomp = companions_resolve(comp, COMP_MAX);
    autostart_warnings(comp, ncomp);
    command_comment_warnings(comp, ncomp, cnf_path);

    /* ---- JSON ---- */
    printf("{\n  \"cpmemu_version\": "); jstr(CPMEMU_VERSION);
    printf(",\n  \"config\": "); jstr(cnf_path);
    printf(",\n  \"exit_code\": %d,\n  \"keys\": [", code);
    for (int k = 0; k < g_nkeys; k++) {
        printf("%s\n    {\"key\": ", k ? "," : ""); jstr(g_keys[k].key);
        printf(", \"value\": "); jstr(g_keys[k].val);
        printf(", \"file\": "); jstr(g_keys[k].file);
        printf(", \"line\": %d, \"section\": ", g_keys[k].line);
        jstr(g_keys[k].section && *g_keys[k].section ? g_keys[k].section : NULL);
        printf("}");
    }
    printf("\n  ],\n  \"cards\": [");
    int first = 1;
    for (int c = 0; c < card_desc_count(); c++) {
        const card_desc_t *d = card_desc_at(c);
        if (!d->n_ports) continue;
        for (int i = 0; i < d->n_inst; i++) {
            if (!card_installed(d, i)) continue;
            int base = card_desc_effective_base(d, i);
            uint8_t impl[256] = { 0 };
            char pr[160];
            inst_ports(d, i, base, optional_live(d), impl, NULL);
            port_ranges(impl, pr, sizeof pr);
            printf("%s\n    {\"card\": ", first ? "" : ","); jstr(d->id);
            printf(", \"instance\": "); jstr(d->inst[i].name);
            printf(", \"s100_name\": ");
            jstr(d->inst[i].s100_name ? d->inst[i].s100_name : d->s100_name);
            printf(", \"base\": "); jhex2(base);
            printf(", \"ports\": "); jstr(pr);
            printf("}");
            first = 0;
        }
    }
    printf("\n  ],\n  \"ports\": [");
    first = 1;
    for (int p = 0; p < 256; p++) {
        if (!g_nport[p]) continue;
        printf("%s\n    {\"port\": \"%02X\", \"users\": [", first ? "" : ",", p);
        for (int k = 0; k < g_nport[p]; k++) {
            const port_user_t *u = &g_port[p][k];
            printf("%s{\"instance\": ", k ? ", " : ""); jstr(u->d->inst[u->inst].name);
            printf(", \"role\": ");
            jstr(u->role ? u->role : "decoded, not used (reads FF)");
            printf(", \"implemented\": %s}", u->role ? "true" : "false");
        }
        printf("]}");
        first = 0;
    }
    printf("\n  ],\n  \"memory\": [");
    first = 1;
#define MEM(s, e, what) do { printf("%s\n    {\"start\": \"%04X\", \"end\": \"%04X\", \"what\": ", \
                              first ? "" : ",", (unsigned)(s), (unsigned)(e)); \
                              jstr(what); printf("}"); first = 0; } while (0)
    if (rom_ok) {
        /* The ROM entry also names its image file. */
        printf("%s\n    {\"start\": \"%04X\", \"end\": \"%04X\", \"what\": ",
               first ? "" : ",", (unsigned)rom.first_addr, (unsigned)rom.last_addr);
        jstr("ROM (first to last byte loaded; read-only)");
        printf(", \"file\": ");
        jstr(g_config.rom_path);
        printf("}");
        first = 0;
    }
    if (g_config.cromemco_bank_enabled)
        MEM(0xC000, 0xDFFF, "Cromemco boot-ROM overlay until the first OUT 40h; "
                            "64K banks then selected one-hot by OUT 40h");
    if (g_config.sdi_enabled && g_config.sdi_48ktp > 0)
        MEM(0x4000, 0xFFFF, g_config.sdi_48ktp > 1
            ? "48KTP dual-port RAM, 2 boards (OUT 40h,20h / 40h bank in a page)"
            : "48KTP dual-port RAM, 1 board (OUT 40h,20h banks it in)");
    if (g_config.vio_enabled) {
        MEM(g_config.vio_base, g_config.vio_base + 0x07FF,
            "IMSAI VIO screen RAM (top byte also the command port)");
        MEM(g_config.vio_base + 0x0800, g_config.vio_base + 0x0FFF,
            "IMSAI VIO firmware ROM (VIO_ROM)");
    }
    if (g_config.vdm_enabled)
        MEM(g_config.vdm_base, g_config.vdm_base + 0x03FF,
            "ProcTech VDM-1 screen RAM (16 lines of 64)");
    if (g_config.tarbell_enabled && g_config.tarbell_rom)
        MEM(0x0000, 0x001F,
            "Tarbell 1011D boot ROM (after power-on and reset, until a read above 001F)");
    if (g_config.mmu_enabled && !g_config.cromemco_bank_enabled)
        MEM(0x0000, 0xFFFF, "Z80pack MMU: banks selected by OUT 40h (binary)");
#undef MEM
    printf("\n  ],\n  \"companions\": ");
    companions_json(comp, ncomp);
    /* Cards this config would refuse even if switched on, with why: the
     * profile editor greys their "Fit this card" switch (DISK_DISPLAY 10.1). */
    /* Keys (switches on another card) likewise: FIF_TIMING. */
    printf(",\n  \"blocked\": [");
    int nb = 0;
    if (config_diskview_blocked()) {
        printf("\n    {\"card\": \"DISKVIEW\", \"key\": null, \"reason\": ");
        jstr(config_diskview_blocked());
        printf("}");
        nb++;
    }
    if (g_config.fif_enabled && config_fif_timing_blocked()) {
        printf("%s\n    {\"card\": \"FIF\", \"key\": \"FIF_TIMING\", \"reason\": ", nb ? "," : "");
        jstr(config_fif_timing_blocked());
        printf("}");
        nb++;
    }
    printf("%s]", nb ? "\n  " : "");
    printf(",\n  \"errors\": [");
    first = 1;
    for (int pass = 1; pass >= 0; pass--) {
        if (pass == 0) { printf("\n  ],\n  \"warnings\": ["); first = 1; }
        for (int k = 0; k < g_ndiags; k++) {
            if (g_diags[k].is_error != pass) continue;
            printf("%s\n    {\"file\": ", first ? "" : ","); jstr(g_diags[k].file);
            printf(", \"line\": %d, \"message\": ", g_diags[k].line);
            jstr(g_diags[k].msg);
            printf("}");
            first = 0;
        }
    }
    printf("\n  ]\n}\n");
    return code;
}
