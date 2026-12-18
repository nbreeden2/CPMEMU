/*
 * frontpanel-display - graphical IMSAI 8080 / Altair 8800 / Cromemco Z-1
 * front panel for cpmemu (FRONT_PANEL.md).
 *
 * It loads a panel (panel.conf + textures + switch sounds) through
 * z80pack's FrontPanel library, ported to SDL3. Normally it listens on
 * 127.0.0.1:13785 for cpmemu: cpmemu's HELLO names the model to show and
 * its LIGHTS frames set every light's brightness. Switch presses and the
 * toggle word go back to cpmemu, which runs the machine; cpmemu moves the
 * sense-switch toggles and the POWER switch (FRONT_PANEL.md section 11).
 * --demo animates the lights against a pretend machine instead.
 *
 *   frontpanel-display.exe [--port N] [--size W] [--3d] [--no-sound]
 *                          [--verbose] [--demo [--model imsai|altair|cromemco]]
 *
 * cpmemu-authored code is public domain. The FrontPanel library (src/fp)
 * keeps John Kichury's and Thomas Eberhardt's notice; see src/fp/COPYING.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#endif
#include "plat.h"   /* ../common: POSIX stand-ins on Linux */

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "winpos.h"   /* ../common: reopen where last left */
#include "fp/frontpanel.h"
#include "fp/lpanel.h"
#include "compat/SDL_mixer.h"
#include <SDL3/SDL_opengl.h>

#define DEFAULT_PORT  13785
#define DEFAULT_WIDTH 800

extern Lpanel_t *panel;          /* the library's one panel (lp_main.c) */

/* ------------------------------------------------------------ models */

typedef struct {
    const char *name;            /* --model / HELLO name */
    const char *title;           /* window title */
    int         has_3d;
    int         has_run;         /* RUN light */
    int         has_datout;      /* programmed-output lights */
    int         has_prot;        /* PROT light (Altair) */
    int         upside_down;     /* Altair: STOP up / RUN down, POWER on = down */
    const char *ctl[8];          /* momentary / toggle control switches */
} model_t;

static const model_t g_models[] = {
    { "imsai",    "IMSAI 8080",   1, 1, 1, 0, 0,
      { "SW_EXAMINE", "SW_DEPOSIT", "SW_RESET", "SW_RUN", "SW_STEP", "SW_PWR", NULL } },
    { "altair",   "Altair 8800",  0, 0, 0, 1, 1,
      { "SW_EXAMINE", "SW_DEPOSIT", "SW_RESET", "SW_RUN", "SW_STEP", "SW_PWR",
        "SW_PROTECT", NULL } },
    { "cromemco", "Cromemco Z-1", 1, 1, 1, 0, 0,
      { "SW_EXAMINE", "SW_DEPOSIT", "SW_RESET", "SW_RUN", "SW_STEP", "SW_PWR", NULL } },
};

static const model_t *find_model(const char *name) {
    for (size_t i = 0; i < sizeof g_models / sizeof g_models[0]; i++)
        if (SDL_strcasecmp(g_models[i].name, name) == 0) return &g_models[i];
    return NULL;
}

/* ------------------------------------------------------------ lights
 * One float (0..1) per light, in the LIGHTS frame order of FRONT_PANEL
 * §11: A0-A15, D0-D7, S0-S7, DATOUT0-7, RUN, WAIT, INTE, HOLD, PROT. */

enum { L_ADDR = 0, L_DATA = 16, L_STAT = 24, L_DOUT = 32,
       L_RUN = 40, L_WAIT, L_INTE, L_HOLD, L_PROT, L_COUNT };

static float    g_light[L_COUNT];
static uint8_t  g_power   = 1;     /* bound as the panel's power flag */
static uint8_t  g_runflag = 0;     /* bound as the panel's run flag */
static uint64_t g_clock   = 0;     /* bound sim clock (unused by fv lights) */
static uint16_t g_toggles = 0;     /* SW_00..SW_15 */
static int      g_quit    = 0;

static void bind_lights(const model_t *m) {
    fp_ignoreBindErrors(1);        /* a model may lack a group (no DATOUT) */
    fp_bindLightfv("LED_ADDR_{00-15}",  &g_light[L_ADDR]);
    fp_bindLightfv("LED_DATA_{00-07}",  &g_light[L_DATA]);
    fp_bindLightfv("LED_STATUS_{00-07}", &g_light[L_STAT]);
    if (m->has_datout) fp_bindLightfv("LED_DATOUT_{00-07}", &g_light[L_DOUT]);
    if (m->has_run)    fp_bindLightfv("LED_RUN",  &g_light[L_RUN]);
    fp_bindLightfv("LED_WAIT", &g_light[L_WAIT]);
    fp_bindLightfv("LED_INTEN", &g_light[L_INTE]);
    fp_bindLightfv("LED_HOLD", &g_light[L_HOLD]);
    if (m->has_prot)   fp_bindLightfv("LED_PROT", &g_light[L_PROT]);
    fp_ignoreBindErrors(0);
}

/* ------------------------------------------------------------ demo
 * A pretend machine: a small loop at 0100 that reads, writes and calls,
 * plus a "kill the bit" rotation on the programmed-output lights. Each
 * frame simulates a few thousand bus cycles and turns them into the same
 * duty-cycle brightness cpmemu will send (FRONT_PANEL §6.2). The run,
 * examine, deposit and power switches act on the pretend machine so the
 * whole panel can be tried without cpmemu. */

enum { ST_INTA = 0x01, ST_WO = 0x02, ST_STACK = 0x04, ST_HLTA = 0x08,
       ST_OUT = 0x10, ST_M1 = 0x20, ST_INP = 0x40, ST_MEMR = 0x80 };

static int      g_demo       = 0;
static int      g_verbose    = 0;      /* --verbose: log switches with cpmemu too */
static int      g_demo_run   = 1;
static uint16_t g_demo_pc    = 0x0100;
static uint8_t  g_demo_mem[65536];
static uint8_t  g_demo_dout  = 0xFE;   /* active low: one lit bit */
static uint64_t g_demo_ticks = 0;

static void demo_init(void) {
    for (int i = 0; i < 65536; i++) g_demo_mem[i] = (uint8_t)((i * 37) ^ (i >> 8));
}

static void demo_add(uint32_t *cnt, uint32_t *n, uint16_t a, uint8_t d, uint8_t s) {
    for (int b = 0; b < 16; b++) if (a & (1u << b)) cnt[L_ADDR + b]++;
    for (int b = 0; b < 8;  b++) if (d & (1u << b)) cnt[L_DATA + b]++;
    for (int b = 0; b < 8;  b++) if (s & (1u << b)) cnt[L_STAT + b]++;
    (*n)++;
}

static void demo_frame(void) {
    memset(g_light, 0, sizeof g_light);
    if (!g_power) return;                         /* everything dark */

    /* programmed output: rotate the lit bit four times a second */
    Uint64 now = SDL_GetTicks();
    if (g_demo_run && now - g_demo_ticks >= 250) {
        g_demo_ticks = now;
        g_demo_dout = (uint8_t)((g_demo_dout << 1) | (g_demo_dout >> 7));
    }
    for (int b = 0; b < 8; b++)
        g_light[L_DOUT + b] = (g_demo_dout & (1u << b)) ? 0.0f : 1.0f;

    g_light[L_INTE] = 1.0f;
    if (!g_demo_run) {
        /* stopped: next fetch at PC, WAIT lit (FRONT_PANEL §6.1) */
        uint8_t d = g_demo_mem[g_demo_pc];
        for (int b = 0; b < 16; b++) g_light[L_ADDR + b] = (g_demo_pc >> b) & 1;
        for (int b = 0; b < 8;  b++) g_light[L_DATA + b] = (d >> b) & 1;
        uint8_t s = ST_M1 | ST_MEMR | ST_WO;
        for (int b = 0; b < 8;  b++) g_light[L_STAT + b] = (s >> b) & 1;
        g_light[L_WAIT] = 1.0f;
        return;
    }

    uint32_t cnt[L_COUNT] = {0}, n = 0;
    for (int i = 0; i < 2000; i++) {
        uint16_t pc = (uint16_t)(0x0100 + (i % 24));
        demo_add(cnt, &n, pc, g_demo_mem[pc], ST_M1 | ST_MEMR | ST_WO);     /* fetch */
        if (i % 3 == 0)                                                      /* read */
            demo_add(cnt, &n, (uint16_t)(0x2000 + (i & 0xFF)), (uint8_t)i, ST_MEMR | ST_WO);
        if (i % 5 == 0)                                                      /* write */
            demo_add(cnt, &n, (uint16_t)(0x3000 + (i & 0x3F)), (uint8_t)(i >> 2), 0);
        if (i % 11 == 0) {                                                   /* call */
            demo_add(cnt, &n, 0xFF00, 0x01, ST_STACK);
            demo_add(cnt, &n, 0xFEFF, (uint8_t)pc, ST_STACK);
        }
        if (i % 17 == 0)                                                     /* OUT FF */
            demo_add(cnt, &n, 0xFFFF, g_demo_dout, ST_OUT);
    }
    for (int i = 0; i < L_DOUT; i++) g_light[i] = (float)cnt[i] / (float)n;
    g_light[L_RUN] = 1.0f;
}

/* ------------------------------------------------------------ switches */

static const char *pos_name(int state) {
    switch (state) {
    case FP_SW_UP:     return "up";
    case FP_SW_DOWN:   return "down";
    case FP_SW_CENTER: return "centre";
    default:           return "?";
    }
}

static const model_t *g_model;

/* Wire ids for the control switches (FRONT_PANEL.md section 11). */
static int switch_id(const char *name) {
    static const char *const ids[] = { NULL, "SW_EXAMINE", "SW_DEPOSIT", "SW_RESET",
                                       "SW_RUN", "SW_STEP", "SW_PWR", "SW_PROTECT" };
    for (int i = 1; i < 8; i++) if (strcmp(name, ids[i]) == 0) return i;
    return 0;
}

static void net_send_switch(int id, int pos);   /* the cpmemu link, below */

static void on_switch(int state, int which) {
    const char *name = g_model->ctl[which];
    if (g_demo || g_verbose) {           /* quiet with cpmemu unless -v */
        printf("switch %-10s %s\n", name, pos_name(state));
        fflush(stdout);
    }
    if (!g_demo) {                       /* cpmemu runs the machine */
        int id = switch_id(name);
        if (id) net_send_switch(id, state);
        return;
    }

    /* The pretend machine reads the switches the IMSAI way up. */
    if (g_model->upside_down && state != FP_SW_CENTER &&
        (strcmp(name, "SW_RUN") == 0 || strcmp(name, "SW_PWR") == 0))
        state = (state == FP_SW_UP) ? FP_SW_DOWN : FP_SW_UP;
    if (g_model->upside_down && strcmp(name, "SW_STEP") == 0 && state == FP_SW_DOWN)
        return;                          /* Altair SINGLE STEP: up only */
    if (strcmp(name, "SW_PWR") == 0) {
        g_power = (state == FP_SW_UP);
        if (g_power) { g_demo_run = 0; g_demo_pc = 0; }   /* power-on: stopped at 0000 */
        return;
    }
    if (!g_power) return;
    if (strcmp(name, "SW_RUN") == 0) {
        if (state == FP_SW_UP)   g_demo_run = 1;
        if (state == FP_SW_DOWN) g_demo_run = 0;
    } else if (g_demo_run) {
        return;                              /* the rest need a stopped machine */
    } else if (strcmp(name, "SW_EXAMINE") == 0) {
        if (state == FP_SW_UP)   g_demo_pc = g_toggles;
        if (state == FP_SW_DOWN) g_demo_pc++;
    } else if (strcmp(name, "SW_DEPOSIT") == 0) {
        if (state == FP_SW_DOWN) g_demo_pc++;
        if (state != FP_SW_CENTER) g_demo_mem[g_demo_pc] = (uint8_t)g_toggles;
    } else if (strcmp(name, "SW_STEP") == 0) {
        if (state != FP_SW_CENTER) g_demo_pc++;
    } else if (strcmp(name, "SW_RESET") == 0) {
        if (state == FP_SW_CENTER) g_demo_pc = 0;
    }
    g_runflag = (uint8_t)g_demo_run;
}

static uint8_t g_pwr_sw = 1;     /* POWER toggle position, bound so cpmemu can move it */

/* Put the POWER toggle where "on" (or "off") is for this model: up on
 * the IMSAI and Z-1, down on the Altair. */
static void set_pwr_toggle(void) {
    g_pwr_sw = (uint8_t)(g_model->upside_down ? !g_power : g_power);
    fp_sampleSwitches();
}

static void bind_switches(const model_t *m) {
    fp_bindSwitch16("SW_{00-15}", &g_toggles, &g_toggles, 1);
    fp_bindSwitch8("SW_PWR", &g_pwr_sw, &g_pwr_sw, 1);
    for (int i = 0; m->ctl[i]; i++)
        fp_addSwitchCallback(m->ctl[i], on_switch, i);
}

static void on_quit(void) { g_quit = 1; }

/* ------------------------------------------------------------ test script
 * --test-script FILE drives the panel without touching the real mouse or
 * screen: clicks are SDL events handed straight to the library, and shots
 * read back the panel's own GL frame. One command per line:
 *   click X Y [MS]   left button down at window pixel X,Y, up MS later (150)
 *   wait MS          let frames run
 *   shot FILE.bmp    save the next frame
 *   quit             exit (also at end of file) */

static FILE  *g_script;
static Uint64 g_script_wake;
static int    g_up_pending, g_up_x, g_up_y;
static char   g_shot_path[512];

static void push_button(int down, int x, int y) {
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    ev.button.windowID = SDL_GetWindowID(panel->window);
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.down = down ? true : false;
    ev.button.x = (float)x;
    ev.button.y = (float)y;
    fp_procEvent(&ev);
}

static void script_step(Uint64 now) {
    if (!g_script || now < g_script_wake) return;
    if (g_up_pending) {
        push_button(0, g_up_x, g_up_y);
        g_up_pending = 0;
        g_script_wake = now + 250;          /* let the switch settle */
        return;
    }
    char line[600];
    while (fgets(line, sizeof line, g_script)) {
        int x, y, ms = 150;
        char path[512];
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        if (sscanf(line, "click %d %d %d", &x, &y, &ms) >= 2) {
            push_button(1, x, y);
            g_up_pending = 1; g_up_x = x; g_up_y = y;
            g_script_wake = now + (Uint64)ms;
            return;
        }
        if (sscanf(line, "wait %d", &ms) == 1) { g_script_wake = now + (Uint64)ms; return; }
        if (strncmp(line, "shot ", 5) == 0) {          /* the rest of the line: paths may hold spaces */
            SDL_strlcpy(path, line + 5, sizeof path);
            size_t n = strlen(path);
            while (n && (path[n - 1] == '\n' || path[n - 1] == '\r' || path[n - 1] == ' ')) path[--n] = 0;
            SDL_strlcpy(g_shot_path, path, sizeof g_shot_path);
            return;
        }
        if (strncmp(line, "quit", 4) == 0) break;
        fprintf(stderr, "test-script: ignored line: %s", line);
    }
    g_quit = 1;
}

/* Read back the frame just drawn (before the swap) into a BMP. */
static void save_shot(const char *path) {
    int w = panel->window_xsize, h = panel->window_ysize;
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ABGR8888);
    if (!s) return;
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    uint8_t *tmp = (uint8_t *)malloc((size_t)w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    for (int y = 0; y < h; y++)                         /* GL rows are bottom-up */
        memcpy((uint8_t *)s->pixels + (size_t)y * s->pitch,
               tmp + (size_t)(h - 1 - y) * w * 4, (size_t)w * 4);
    free(tmp);
    if (SDL_SaveBMP(s, path)) printf("test-script: saved %s (%dx%d)\n", path, w, h);
    else fprintf(stderr, "test-script: can't save %s: %s\n", path, SDL_GetError());
    fflush(stdout);
    SDL_DestroySurface(s);
}

/* ------------------------------------------------------------ main */

static void try_attach_parent_console(void) {
#ifdef _WIN32
    /* Keep an output handle we were given (redirected to a file or a
     * pipe); only borrow the parent's console when we have none. */
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h != NULL && h != INVALID_HANDLE_VALUE) return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
#endif
}

static void usage(void) {
    printf("usage: frontpanel-display [--port N] [--size W] [--3d] [--no-sound]\n"
           "                          [--verbose] [--demo [--model imsai|altair|cromemco]]\n"
           "  --port N    TCP port cpmemu connects to (default %d)\n"
           "  --size W    window width in pixels (default %d)\n"
           "  --3d        the 3D model, where the panel has one (imsai, cromemco)\n"
           "  --no-sound  no switch clicks\n"
           "  --verbose   log every switch to the console (always on with --demo)\n"
           "  --demo      animate the lights locally, log switches; no cpmemu\n"
           "  --model M   the panel to show (default imsai); with cpmemu the\n"
           "              profile's FRONTPANEL_MODEL takes over when it connects\n",
           DEFAULT_PORT, DEFAULT_WIDTH);
}

/* ------------------------------------------------------------ panel load
 * (Re)load a model: the library holds one panel, so a different model
 * means tearing it down and opening a fresh window. */

static char g_base[1024];
static int  g_width, g_want_3d, g_port;
static int  g_loaded = 0;
static winpos_t g_wp;                  /* window place memory */

static void set_title(const char *state) {
    char title[160];
    SDL_snprintf(title, sizeof title, "%s front panel - %s", g_model->title, state);
    SDL_SetWindowTitle(panel->window, title);
}

static int load_panel(const model_t *m) {
    if (g_loaded) { winpos_close(&g_wp); fp_quit(); g_loaded = 0; }
    g_model = m;
    int use_3d = g_want_3d && m->has_3d;
    char root[1200];
    SDL_snprintf(root, sizeof root, "%spanels/%s/%s", g_base, m->name, use_3d ? "3d" : "2d");
    if (!fp_init2(root, "panel.conf", g_width)) {
        fprintf(stderr, "frontpanel-display: can't load %s/panel.conf\n", root);
        return 0;
    }
    fp_addQuitCallback(on_quit);
    fp_bindSimclock(&g_clock);
    fp_bindRunFlag(&g_runflag);
    fp_bindPowerFlag(&g_power);
    bind_lights(m);
    bind_switches(m);
    set_pwr_toggle();                  /* POWER on: up, or down on the Altair */
    fp_openWindow();
    /* Keep the panel's shape when the window is dragged larger or
     * smaller: lock the aspect ratio to the size the panel opened at. */
    if (panel->window_ysize > 0) {
        float r = (float)panel->window_xsize / (float)panel->window_ysize;
        SDL_SetWindowAspectRatio(panel->window, r, r);
    }
    /* Reopen at the size and place this panel's window last had. Each
     * model (and 2D/3D) has its own shape, so each keeps its own place. */
    {
        char wpkey[32];
        SDL_snprintf(wpkey, sizeof wpkey, "%d-%s%s", g_port, m->name, use_3d ? "-3d" : "");
        winpos_open(&g_wp, "frontpanel-display", wpkey, g_script != NULL);
        winpos_apply(&g_wp, panel->window);
    }
    g_loaded = 1;
    printf("frontpanel-display: %s panel%s\n", m->title, use_3d ? " (3D)" : "");
    fflush(stdout);
    return 1;
}

/* ------------------------------------------------------------ cpmemu link
 * We listen on 127.0.0.1:port; cpmemu connects (and reconnects). Frames
 * are [type u8][length u16 LE][payload] (FRONT_PANEL.md section 11):
 *   0x01 HELLO   version u8, model name
 *   0x02 LIGHTS  45 brightness bytes (A0-15, D0-7, S0-7, DATOUT0-7,
 *                RUN, WAIT, INTE, HOLD, PROT) */

#define NET_PROTO 1
enum { T_HELLO = 0x01, T_LIGHTS = 0x02, T_SWITCH_SET = 0x03, T_POWER = 0x04,
       R_HELLO = 0x81, R_TOGGLES = 0x82, R_SWITCH = 0x83 };

static SOCKET   g_listen = INVALID_SOCKET;
static SOCKET   g_peer   = INVALID_SOCKET;
static uint8_t  g_rx[4096];
static int      g_rx_len = 0;
static const model_t *g_want_model = NULL;   /* HELLO asked for a reload */
static uint16_t g_sent_toggles = 0;          /* last toggle word cpmemu has */

static void net_send(uint8_t type, const uint8_t *payload, int len) {
    if (g_peer == INVALID_SOCKET) return;
    uint8_t f[16];
    f[0] = type;
    f[1] = (uint8_t)(len & 0xFF);
    f[2] = (uint8_t)(len >> 8);
    memcpy(f + 3, payload, (size_t)len);
    send(g_peer, (const char *)f, 3 + len, 0);          /* tiny: goes in one piece */
}

static void net_send_switch(int id, int pos) {
    uint8_t b[2] = { (uint8_t)id, (uint8_t)pos };
    net_send(R_SWITCH, b, 2);
}

static int net_listen(int port) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen == INVALID_SOCKET) return 0;
#ifdef SO_EXCLUSIVEADDRUSE   /* Windows; Linux's bind() is exclusive without SO_REUSEADDR */
    BOOL excl = TRUE;
    setsockopt(g_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
#endif
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(g_listen, (struct sockaddr *)&a, sizeof a) != 0 || listen(g_listen, 1) != 0) {
        fprintf(stderr, "frontpanel-display: can't listen on 127.0.0.1:%d "
                        "(another frontpanel-display running?)\n", port);
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        return 0;
    }
    u_long nb = 1;
    ioctlsocket(g_listen, FIONBIO, &nb);
    return 1;
}

static void peer_lost(void) {
    if (g_peer != INVALID_SOCKET) closesocket(g_peer);
    g_peer = INVALID_SOCKET;
    g_rx_len = 0;
    memset(g_light, 0, sizeof g_light);              /* dark until cpmemu returns */
    g_runflag = 0;
    char st[96];
    SDL_snprintf(st, sizeof st, "waiting for cpmemu on 127.0.0.1:%d", g_port);
    set_title(st);
    printf("frontpanel-display: cpmemu disconnected\n");
    fflush(stdout);
}

static void on_frame(uint8_t type, const uint8_t *p, int len) {
    if (type == T_HELLO && len >= 1) {
        char name[32];
        int n = len - 1 < (int)sizeof name - 1 ? len - 1 : (int)sizeof name - 1;
        memcpy(name, p + 1, (size_t)n);
        name[n] = 0;
        const model_t *m = find_model(name);
        if (p[0] != NET_PROTO)
            fprintf(stderr, "frontpanel-display: cpmemu speaks protocol %u, we speak %u\n",
                    p[0], NET_PROTO);
        if (!m) {
            fprintf(stderr, "frontpanel-display: unknown model '%s' from cpmemu\n", name);
            return;
        }
        if (m != g_model) g_want_model = m;
        printf("frontpanel-display: cpmemu connected (%s panel)\n", m->name);
        fflush(stdout);
        set_title("cpmemu");
    } else if (type == T_SWITCH_SET && len >= 2) {
        /* cpmemu's sense switches (SWITCHES, MON> KEY): move the toggles */
        g_toggles = (uint16_t)(p[0] | (p[1] << 8));
        g_sent_toggles = g_toggles;
        fp_sampleSwitches();
    } else if (type == T_POWER && len >= 1) {
        g_power = p[0] ? 1 : 0;
        set_pwr_toggle();                                /* flip the POWER toggle */
        fp_sampleSwitches();
        if (!g_power) memset(g_light, 0, sizeof g_light);
    } else if (type == T_LIGHTS) {
        int n = len < L_COUNT ? len : L_COUNT;
        for (int i = 0; i < n; i++) g_light[i] = p[i] / 255.0f;
        g_runflag = p[L_RUN] ? 1 : 0;
    }
}

static void net_poll(void) {
    if (g_listen == INVALID_SOCKET) return;
    if (g_peer == INVALID_SOCKET) {
        SOCKET s = accept(g_listen, NULL, NULL);
        if (s == INVALID_SOCKET) return;
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        g_peer = s;
        g_rx_len = 0;
    }
    for (;;) {
        if (g_rx_len == (int)sizeof g_rx) { peer_lost(); return; }   /* garbage */
        int rc = recv(g_peer, (char *)g_rx + g_rx_len, (int)sizeof g_rx - g_rx_len, 0);
        if (rc == 0) { peer_lost(); return; }
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() != WSAEWOULDBLOCK) { peer_lost(); return; }
            break;
        }
        g_rx_len += rc;
    }
    int off = 0;
    while (g_rx_len - off >= 3) {
        int len = g_rx[off + 1] | (g_rx[off + 2] << 8);
        if (g_rx_len - off < 3 + len) break;
        on_frame(g_rx[off], g_rx + off + 3, len);
        off += 3 + len;
    }
    if (off) { memmove(g_rx, g_rx + off, (size_t)(g_rx_len - off)); g_rx_len -= off; }
}

/* ------------------------------------------------------------ main */

int main(int argc, char **argv) {
    try_attach_parent_console();

    int sound = 1;
    const char *model_name = "imsai";
    g_port = DEFAULT_PORT;
    g_width = DEFAULT_WIDTH;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--port") && i + 1 < argc)       g_port = atoi(argv[++i]);
        else if (!strcmp(a, "--size") && i + 1 < argc)  g_width = atoi(argv[++i]);
        else if (!strcmp(a, "--model") && i + 1 < argc) model_name = argv[++i];
        else if (!strcmp(a, "--3d"))       g_want_3d = 1;
        else if (!strcmp(a, "--no-sound")) sound = 0;
        else if (!strcmp(a, "--demo"))     g_demo = 1;
        else if (!strcmp(a, "-v") || !strcmp(a, "--verbose")) g_verbose = 1;
        else if (!strcmp(a, "--test-script") && i + 1 < argc) {
            g_script = fopen(argv[++i], "r");
            if (!g_script) { fprintf(stderr, "frontpanel-display: can't open %s\n", argv[i]); return 2; }
        }
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else { fprintf(stderr, "frontpanel-display: unknown option '%s'\n", a); usage(); return 2; }
    }
    if (g_width < 200 || g_width > 4000) g_width = DEFAULT_WIDTH;
    if (g_port <= 0 || g_port > 65535) g_port = DEFAULT_PORT;
    const model_t *m = find_model(model_name);
    if (!m) {
        fprintf(stderr, "frontpanel-display: unknown model '%s' (imsai, altair, cromemco)\n",
                model_name);
        return 2;
    }
    if (g_want_3d && !m->has_3d)
        fprintf(stderr, "frontpanel-display: %s has no 3D model; using 2D\n", m->name);

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "frontpanel-display: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    if (sound) fpc_audio_open();
    const char *base = SDL_GetBasePath();
    SDL_strlcpy(g_base, base ? base : "", sizeof g_base);

    if (!g_demo && !net_listen(g_port)) { SDL_Quit(); return 1; }
    if (!load_panel(m)) { SDL_Quit(); return 1; }

    if (g_demo) {
        demo_init();
        set_title("demo");
    } else {
        memset(g_light, 0, sizeof g_light);             /* dark until cpmemu */
        char st[96];
        SDL_snprintf(st, sizeof st, "waiting for cpmemu on 127.0.0.1:%d", g_port);
        set_title(st);
    }
    g_runflag = (uint8_t)(g_demo && g_demo_run);

    Uint64 next_tick = SDL_GetTicks() + 1000;
    while (!g_quit) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) { winpos_event(&g_wp, &ev); fp_procEvent(&ev); }
        winpos_tick(&g_wp);

        script_step(SDL_GetTicks());
        if (g_demo) demo_frame();
        else {
            net_poll();
            if (g_peer != INVALID_SOCKET && g_toggles != g_sent_toggles) {
                uint8_t b[2] = { (uint8_t)(g_toggles & 0xFF), (uint8_t)(g_toggles >> 8) };
                net_send(R_TOGGLES, b, 2);
                g_sent_toggles = g_toggles;
            }
            if (g_want_model) {                          /* cpmemu wants another model */
                const model_t *w = g_want_model;
                g_want_model = NULL;
                if (!load_panel(w)) break;
                set_title(g_peer != INVALID_SOCKET ? "cpmemu" : "waiting for cpmemu");
            }
        }
        g_clock++;
        fp_sampleData();

        Uint64 now = SDL_GetTicks();
        bool tick = now >= next_tick;
        if (tick) next_tick = now + 1000;
        if (g_shot_path[0]) {
            /* test shot: draw, read back before the swap, then swap */
            Lpanel_draw(panel);
            save_shot(g_shot_path);
            g_shot_path[0] = 0;
            SDL_GL_SwapWindow(panel->window);
        } else
            fp_draw(tick);
        /* vsync normally paces us; cap at ~60 fps for drivers without it */
        Uint64 spent = SDL_GetTicks() - now;
        if (spent < 16) SDL_Delay((Uint32)(16 - spent));
    }

    if (g_peer != INVALID_SOCKET)   closesocket(g_peer);
    if (g_listen != INVALID_SOCKET) closesocket(g_listen);
    if (g_loaded) { winpos_close(&g_wp); fp_quit(); }
    fpc_audio_close();
    SDL_Quit();
    return 0;
}
