/* companions.c - which companion programs a config has, and how to start
 * each one (COMPANIONS.md sections 3-5).
 *
 * Arguments follow each program's own command line:
 *   dazzler-display.exe PORT        sdi-display.exe PORT
 *   vio-display.exe PORT
 *   vdm-display.exe PORT
 *   d7a-player.exe PORT             frontpanel-display.exe --port PORT
 *   disk-display.exe --port PORT
 *   sound-player.exe --cart DIR --port PORT --exit-on-disconnect
 *   tek-display.exe --connect PORT  (it connects to cpmemu's tcp-listen)
 * The display/player programs listen; cpmemu connects to them and retries,
 * so they may start before or after cpmemu. Tek is the other way round. */

#include "companions.h"
#include "config.h"
#include "card_desc.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

static int host_is_local(const char *h) {
    return !h || !*h || _stricmp(h, "127.0.0.1") == 0 ||
           _stricmp(h, "localhost") == 0;
}

static companion_t *add(companion_t *out, int *n, int max, const char *id,
                        const char *program, const char *key) {
    if (*n >= max) return NULL;
    companion_t *c = &out[(*n)++];
    memset(c, 0, sizeof *c);
    c->id = id;
    c->program = program;
    snprintf(c->key, sizeof c->key, "%s", key);
    c->startable = program != NULL;
    return c;
}

static void not_startable(companion_t *c, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->reason, sizeof c->reason, fmt, ap);
    va_end(ap);
    c->startable = 0;
}

/* A card's companion that cpmemu connects to: check the host is this
 * machine. `host_key` names the setting, for the reason text. */
static void check_host(companion_t *c, const char *host, const char *host_key) {
    c->host = host ? host : "127.0.0.1";
    if (!host_is_local(host))
        not_startable(c, "%s is %s: start %s on that machine", host_key, host,
                      c->program);
}

/* `path` as the companion should be given it: relative to cpmemu.exe's
 * folder (where the companions run) when it is inside it, else absolute.
 * Quoted when it has a space. */
static void path_arg(const char *path, char *buf, size_t n) {
    char full[MAX_PATH], exe[MAX_PATH];
    const char *show = path;
    if (GetFullPathNameA(path, sizeof full, full, NULL)) {
        show = full;
        DWORD len = GetModuleFileNameA(NULL, exe, sizeof exe);
        char *sep = NULL;
        for (char *p = exe; len && *p; p++) if (*p == '\\' || *p == '/') sep = p;
        if (sep) {
            size_t dl = (size_t)(sep - exe) + 1;     /* keep the separator */
            if (_strnicmp(full, exe, dl) == 0 && full[dl]) show = full + dl;
        }
    }
    if (strchr(show, ' ')) snprintf(buf, n, "\"%s\"", show);
    else                   snprintf(buf, n, "%s", show);
}

/* A serial channel with a device attached. */
static void add_channel(companion_t *out, int *n, int max, const char *inst,
                        const char *ch, const char *spec,
                        const cfg_chan_att_t *att) {
    char key[32], label[24];
    if (ch) {
        snprintf(key, sizeof key, "%s_%s_AUTOSTART", inst, ch);
        snprintf(label, sizeof label, "%s %s", inst, ch);
    } else {                                    /* TU-ART: one channel */
        snprintf(key, sizeof key, "%s_CHA_AUTOSTART", inst);
        snprintf(label, sizeof label, "%s", inst);
    }

    companion_t *c;
    if (att->device == CFG_DEV_TEK) {
        c = add(out, n, max, "TEK", "tek-display" PLAT_EXE, key);
    } else if (att->device == CFG_DEV_PLOTTER) {
        c = add(out, n, max, "PLOTTER", NULL, key);
        if (c) snprintf(c->reason, sizeof c->reason, "no plotter program yet");
    } else {
        return;          /* terminal, printer, ...: no companion program */
    }
    if (!c) return;
    snprintf(c->channel, sizeof c->channel, "%s", label);
    c->autostart_key = att->autostart;
    c->connects_in = 1;
    c->host = "127.0.0.1";
    if (!c->program) return;

    if (spec && _strnicmp(spec, "tcp-listen:", 11) == 0) {
        int port = atoi(spec + 11);
        if (port > 0 && port <= 65535) {
            c->port = port;
            snprintf(c->args, sizeof c->args, "--connect %d", port);
            return;
        }
    }
    if (!spec || !*spec || _stricmp(spec, "off") == 0 || _stricmp(spec, "none") == 0)
        not_startable(c, "%s has no backend; tek-display needs tcp-listen:PORT", label);
    else if (_strnicmp(spec, "com:", 4) == 0)
        not_startable(c, "%s is %s, a real terminal: nothing to start", label, spec);
    else
        not_startable(c, "tek-display needs a tcp-listen:PORT backend, not %s", spec);
}

int companions_resolve(companion_t *out, int max) {
    int n = 0;
    companion_t *c;

    if (g_config.dazzler_enabled &&
        (c = add(out, &n, max, "DAZZLER", "dazzler-display" PLAT_EXE, "DAZZLER_AUTOSTART"))) {
        c->autostart_key = g_config.dazzler_autostart;
        if (!g_config.dazzler_host) {
            not_startable(c, "DAZZLER_DISPLAY is not set, so the card has no display");
        } else {
            c->port = g_config.dazzler_port;
            snprintf(c->args, sizeof c->args, "%d", c->port);
            check_host(c, g_config.dazzler_host, "DAZZLER_DISPLAY");
        }
    }

    if (g_config.sdi_enabled &&
        (c = add(out, &n, max, "SDI", "sdi-display" PLAT_EXE, "SDI_AUTOSTART"))) {
        c->autostart_key = g_config.sdi_autostart;
        if (!g_config.sdi_host) {
            not_startable(c, "SDI_HOST is not set, so the card has no display");
        } else {
            c->port = g_config.sdi_port_tcp ? g_config.sdi_port_tcp : 13752;
            snprintf(c->args, sizeof c->args, "%d", c->port);
            check_host(c, g_config.sdi_host, "SDI_HOST");
        }
    }

    if (g_config.vdm_enabled &&
        (c = add(out, &n, max, "VDM", "vdm-display" PLAT_EXE, "VDM_AUTOSTART"))) {
        c->autostart_key = g_config.vdm_autostart;
        if (!g_config.vdm_host) {
            not_startable(c, "VDM_HOST is not set, so the card has no display");
        } else {
            c->port = g_config.vdm_port_tcp ? g_config.vdm_port_tcp : 13759;
            snprintf(c->args, sizeof c->args, "%d", c->port);
            check_host(c, g_config.vdm_host, "VDM_HOST");
        }
    }

    if (g_config.vio_enabled &&
        (c = add(out, &n, max, "VIO", "vio-display" PLAT_EXE, "VIO_AUTOSTART"))) {
        c->autostart_key = g_config.vio_autostart;
        if (!g_config.vio_host) {
            not_startable(c, "VIO_HOST is not set, so the card has no display");
        } else {
            c->port = g_config.vio_port_tcp ? g_config.vio_port_tcp : 13758;
            snprintf(c->args, sizeof c->args, "%d", c->port);
            check_host(c, g_config.vio_host, "VIO_HOST");
        }
    }

    if (g_config.d7a_enabled &&
        (c = add(out, &n, max, "D7A", "d7a-player" PLAT_EXE, "D7A_AUTOSTART"))) {
        c->autostart_key = g_config.d7a_autostart;
        c->port = g_config.d7a_port_tcp ? g_config.d7a_port_tcp : 13753;
        snprintf(c->args, sizeof c->args, "%d", c->port);
        check_host(c, g_config.d7a_host, "D7A_HOST");
    }

    if (g_config.sound_enabled &&
        (c = add(out, &n, max, "SOUND", "sound-player" PLAT_EXE, "SOUND_AUTOSTART"))) {
        c->autostart_key = g_config.sound_autostart;
        c->port = g_config.sound_port_tcp ? g_config.sound_port_tcp : 13751;
        if (!g_config.sound_cart) {
            not_startable(c, "SOUND_CART is not set, so the player has no cartridge");
        } else {
            char cart[MAX_PATH + 2];
            path_arg(g_config.sound_cart, cart, sizeof cart);
            snprintf(c->args, sizeof c->args, "--cart %s --port %d --exit-on-disconnect",
                     cart, c->port);
            check_host(c, g_config.sound_host, "SOUND_HOST");
            if (c->startable &&
                GetFileAttributesA(g_config.sound_cart) == INVALID_FILE_ATTRIBUTES)
                not_startable(c, "SOUND_CART %s does not exist", g_config.sound_cart);
        }
    }

    if (g_config.frontpanel_enabled &&
        (c = add(out, &n, max, "FRONTPANEL", "frontpanel-display" PLAT_EXE,
                 "FRONTPANEL_AUTOSTART"))) {
        c->autostart_key = g_config.frontpanel_autostart;
        c->port = g_config.frontpanel_port ? g_config.frontpanel_port : 13785;
        snprintf(c->args, sizeof c->args, "--port %d", c->port);
        check_host(c, g_config.frontpanel_host, "FRONTPANEL_DISPLAY");
    }

    if (g_config.diskview_enabled &&
        (c = add(out, &n, max, "DISKVIEW", "disk-display" PLAT_EXE, "DISKVIEW_AUTOSTART"))) {
        c->autostart_key = g_config.diskview_autostart;
        c->port = g_config.diskview_port ? g_config.diskview_port : 13795;
        snprintf(c->args, sizeof c->args, "--port %d", c->port);
        check_host(c, g_config.diskview_host, "DISKVIEW_DISPLAY");
        if (config_diskview_blocked())
            not_startable(c, "%s", config_diskview_blocked());
    }

    /* Serial channels on fitted cards. */
    static const struct { const char *id; cfg_uart_card_t *cards; } fam[] = {
        { "SIO2",  g_config.sio2  },
        { "SIO88", g_config.sio88 },
    };
    for (int f = 0; f < 2; f++) {
        const card_desc_t *d = card_desc_find(fam[f].id);
        if (!d) continue;
        for (int i = 0; i < d->n_inst && i < CFG_UART_INSTANCES; i++) {
            cfg_uart_card_t *u = &fam[f].cards[i];
            if (!u->enabled || card_desc_effective_base(d, i) < 0) continue;
            add_channel(out, &n, max, d->inst[i].name, "CHA", u->cha_spec, &u->cha_att);
            add_channel(out, &n, max, d->inst[i].name, "CHB", u->chb_spec, &u->chb_att);
        }
    }
    static const char *tuart_names[3] = { "TUART0A", "TUART1A", "TUART1B" };
    const int   tuart_on[3]   = { g_config.tuart0a_enabled, g_config.tuart1a_enabled,
                                  g_config.tuart1b_enabled };
    const char *tuart_spec[3] = { g_config.tuart0a_spec, g_config.tuart1a_spec,
                                  g_config.tuart1b_spec };
    for (int t = 0; t < 3; t++)
        if (tuart_on[t])
            add_channel(out, &n, max, tuart_names[t], NULL, tuart_spec[t],
                        &g_config.tuart_att[t]);
    return n;
}

void companions_command(const companion_t *c, char *buf, unsigned n) {
    snprintf(buf, n, "%s%s%s", c->program ? c->program : c->id,
             c->args[0] ? " " : "", c->args);
}
