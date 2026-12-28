/*
 * vdm-display - the screen of cpmemu's Processor Technology VDM-1 card
 * (VDM1_CARD.md).
 *
 * A separate SDL3 window, sibling of vio-display. It listens on TCP
 * (default 13759); cpmemu's VDM card connects and streams the board's 1K
 * screen RAM, its port byte and its switches. The window draws what a
 * monitor on the real board shows: 16 lines of 64 characters, each a
 * 7 x 9 pattern from the chosen character ROM in a 9 x 13 cell.
 *
 * Wire protocol (card -> display; cpmemu/src/proctec_vdm.c):
 *   header: u8 'D', u8 cmd, u16 len (little-endian), then len bytes
 *   01 RESET  len 0
 *   02 MODE   len 2    u8 port byte: bits 7-4 F, the first displayed
 *                      screen row (rows above it dark, the "window
 *                      shade"); bits 3-0 B, the memory line shown first.
 *                      u8 switches: bits 0-1 video (0 normal, 1 reverse,
 *                      2 off), 2-3 cursor (0 steady, 1 blink, 2 off), 4-5
 *                      control (0 show, 1 show-crvt, 2 blank-crvt,
 *                      3 cursor-only), 6-7 ROM (0 6574, 1 6575, 2 6576)
 *   03 FRAME  len 2+n  u16 offset into screen RAM, n bytes
 * and display -> card:
 *   81 KEY    len 1    u8 a key typed in this window
 *
 * The picture (VDM1_CARD.md sections 2.2, 2.4, 7.2): screen row y shows
 * memory line (B + y - F) mod 16 for y >= F; rows above F are dark. A
 * cell is a blank spacer line, then ROM lines R0-R11; 7 dots and 2 dark
 * columns wide. Bit 7 of a byte inverts the cell (the cursor) when the
 * cursor switch allows; with blink it alternates every 0.25 s. A control
 * character (bits 5 and 6 zero) is shown or blank as the control switch
 * says, and with CR/VT blanking on a CR (0D) darkens the rest of its row
 * and a VT (0B) the rest of the screen, cursor included. Reverse video
 * swaps lit and dark over the whole picture; video off shows nothing.
 *
 * Settings (this program's own, VDM1_CARD.md section 7.2): F2 changes the
 * colour (white, green, amber), F3 switches the scanline effect, F1 shows
 * the keys in the title bar. They are kept in vdm-display.settings beside
 * the program. Other keys are left for the VDM keyboard.
 *
 * Keyboard: the window is the parallel keyboard on the VDM card
 * (VDM_KBD, ports 04/05; VDM1_CARD.md section 7.3). Text goes as typed;
 * Enter = 0D, Backspace = 08, Tab = 09, Esc = 1B, Delete = 7F,
 * Ctrl+letter = 01-1A, Ctrl+[ \ ] ^ _ = 1B-1F, and CUTER's cursor codes:
 * Up = 17 (^W), Down = 1A (^Z), Left = 01 (^A), Right = 13 (^S),
 * Home = 0E (^N).
 *
 * Options: PORT, -v (log messages), -k/--keep (stay open when cpmemu
 * goes), --dump FILE (write the picture as a BMP at exit, for tests; a
 * blinking cursor is drawn in its "on" half; also leaves the saved window
 * place and settings alone), --type KEYS (for tests: once cpmemu
 * connects, type KEYS through the same event handlers a real keyboard
 * uses; {enter} {bs} {tab} {esc} {del} {up} {down} {left} {right} {home}
 * and {ctrl-X} name keys, other characters are typed as text).
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"   /* ../common: POSIX stand-ins on Linux */

#include <SDL3/SDL.h>
#include "winpos.h"   /* ../common: reopen where last left */
#include "vdm_charset.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT   13759
#define WIRE_MAGIC     'D'
#define MSG_RESET      0x01
#define MSG_MODE       0x02
#define MSG_FRAME      0x03
#define MSG_KEY        0x81

#define RAM_SIZE       1024
#define COLS           64
#define ROWS           16
#define CELL_W         9
#define CELL_H         13
/* The board's raster: 64 x 9 dots by 16 x 13 scans. */
#define DOTS_W         (COLS * CELL_W)        /* 576 */
#define DOTS_H         (ROWS * CELL_H)        /* 208 */
/* Texture: each dot 2 wide and each scan 5 rows, so the picture is a
 * little wider than tall, as on the monitor, and the scanline effect has
 * rows to darken. */
#define SX             2
#define SY             5
#define TEX_W          (DOTS_W * SX)          /* 1152 */
#define TEX_H          (DOTS_H * SY)          /* 1040 */
#define WIN_DEFAULT_W  864
#define WIN_DEFAULT_H  780
#define BLINK_MS       250

#define SW_VIDEO(s)    ((s) & 3)
#define SW_CURSOR(s)   (((s) >> 2) & 3)
#define SW_CONTROL(s)  (((s) >> 4) & 3)
#define SW_ROM(s)      (((s) >> 6) & 3)

/* Dot values in g_dots. */
#define DOT_OFF   0     /* no picture at all (video switch off) */
#define DOT_LIT   1
#define DOT_DARK  2

/* ------------------------------------------------------------ settings */

typedef struct { const char *name; uint32_t fg, bg; } colour_t;
static const colour_t COLOURS[] = {
    { "white", 0xFFFFFFFFu, 0xFF303030u },   /* z80pack's default: 48,48,48 */
    { "green", 0xFF40FF60u, 0xFF001A08u },
    { "amber", 0xFFFFB000u, 0xFF201400u },
};
#define N_COLOURS ((int)(sizeof COLOURS / sizeof COLOURS[0]))

static int  g_colour = 0;
static int  g_scanlines = 0;
static char g_settings_path[1024];

static void settings_path_init(void) {
    const char *base = SDL_GetBasePath();   /* SDL owns it */
    snprintf(g_settings_path, sizeof g_settings_path, "%svdm-display.settings",
             base ? base : "");
}

static void settings_load(void) {
    FILE *f = fopen(g_settings_path, "r");
    char line[128], name[32];
    int v;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "colour %31s", name) == 1) {
            for (int i = 0; i < N_COLOURS; i++)
                if (strcmp(name, COLOURS[i].name) == 0) g_colour = i;
        } else if (sscanf(line, "scanlines %d", &v) == 1) {
            g_scanlines = v != 0;
        }
    }
    fclose(f);
}

static void settings_save(void) {
    FILE *f = fopen(g_settings_path, "w");
    if (!f) return;               /* a read-only folder is fine */
    fprintf(f, "# vdm-display settings: F2 colour, F3 scanlines\n");
    fprintf(f, "colour %s\nscanlines %d\n", COLOURS[g_colour].name, g_scanlines);
    fclose(f);
}

/* ------------------------------------------------------------ network */

static void sock_set_nonblock(SOCKET s) {
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
}

static SOCKET listener_open(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) {
        fprintf(stderr, "socket() failed: %d\n", WSAGetLastError());
        return INVALID_SOCKET;
    }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof yes);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (bind(s, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "bind(%d) failed: %d\n", port, WSAGetLastError());
        closesocket(s);
        return INVALID_SOCKET;
    }
    if (listen(s, 1) != 0) {
        fprintf(stderr, "listen() failed: %d\n", WSAGetLastError());
        closesocket(s);
        return INVALID_SOCKET;
    }
    sock_set_nonblock(s);
    return s;
}

/* ------------------------------------------------------------ picture */

static uint8_t g_ram[RAM_SIZE];   /* shadow of the board's screen RAM */
static uint8_t g_port = 0;        /* last MODE: port byte */
static uint8_t g_sw = 0;          /* last MODE: switches */
static int     g_dirty = 1;       /* redraw when set */
static int     g_verbose = 0;
static int     g_keep = 0;
static const char *g_dump = NULL;

static uint8_t g_dots[DOTS_H][DOTS_W];

static const char *const VIDEO_NAME[4]   = { "normal", "reverse", "off", "off" };
static const char *const CURSOR_NAME[4]  = { "steady", "blink", "off", "off" };
static const char *const CONTROL_NAME[4] = { "show", "show-crvt", "blank-crvt",
                                             "cursor-only" };
static const char *const ROM_NAME[4]     = { "6574", "6575", "6576", "6576" };

/* Does any cell carry the cursor bit? (Then a blink needs redraws.) */
static int any_cursor(void) {
    for (int i = 0; i < RAM_SIZE; i++)
        if (g_ram[i] & 0x80) return 1;
    return 0;
}

/* Screen RAM -> dots, by the rules in the header comment. blink_on: the
 * half of the blink period in which a blinking cursor shows. */
static void render_dots(int blink_on) {
    int video = SW_VIDEO(g_sw);
    if (video >= 2) {
        memset(g_dots, DOT_OFF, sizeof g_dots);
        return;
    }
    int cursor  = SW_CURSOR(g_sw);
    int control = SW_CONTROL(g_sw);
    int rom     = SW_ROM(g_sw);
    if (rom > 2) rom = 2;
    int crvt    = control != 0;               /* CR/VT blanking on */
    int inv_on  = cursor == 0 || (cursor == 1 && blink_on);
    int F = g_port >> 4, B = g_port & 0x0F;
    int vt = 0;                               /* a VT blanked the rest of the screen */

    for (int y = 0; y < ROWS; y++) {
        uint8_t (*rowp)[DOTS_W] = &g_dots[y * CELL_H];
        if (y < F) {                          /* the window shade */
            memset(rowp, DOT_DARK, (size_t)CELL_H * DOTS_W);
            continue;
        }
        int line = (B + y - F) & 0x0F;
        int blank = vt;                       /* CR or VT seen in this row */
        for (int x = 0; x < COLS; x++) {
            uint8_t byte = g_ram[line * COLS + x];
            uint8_t code = byte & 0x7F;
            int ctrl = (code & 0x60) == 0;
            int glyph = !(control == 3 || (ctrl && control == 2));
            int inv = (byte & 0x80) && inv_on;
            const uint8_t *pat = vdm_charset[rom][code];
            for (int sy = 0; sy < CELL_H; sy++) {
                uint8_t bits = (glyph && sy >= 1) ? pat[sy - 1] : 0;
                uint8_t *d = &rowp[sy][x * CELL_W];
                for (int sx = 0; sx < CELL_W; sx++) {
                    int lit = sx < 7 ? (bits >> (6 - sx)) & 1 : 0;
                    lit ^= inv;
                    if (blank) lit = 0;
                    d[sx] = lit ? DOT_LIT : DOT_DARK;
                }
            }
            /* The blanking starts with the character after the CR or VT. */
            if (crvt && ctrl) {
                if (code == 0x0D) blank = 1;
                if (code == 0x0B) blank = vt = 1;
            }
        }
    }
    if (video == 1) {                         /* reverse: swap lit and dark */
        for (int y = 0; y < DOTS_H; y++)
            for (int x = 0; x < DOTS_W; x++)
                g_dots[y][x] = g_dots[y][x] == DOT_LIT ? DOT_DARK : DOT_LIT;
    }
}

static uint32_t scale_rgb(uint32_t c, int pct) {
    uint32_t r = ((c >> 16) & 0xFF) * pct / 100;
    uint32_t g = ((c >> 8) & 0xFF) * pct / 100;
    uint32_t b = (c & 0xFF) * pct / 100;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void render_pixels(uint32_t *px) {
    const colour_t *k = &COLOURS[g_colour];
    uint32_t pal[3] = { 0xFF000000u, k->fg, k->bg };
    uint32_t dim[3] = { 0xFF000000u, scale_rgb(k->fg, 35), scale_rgb(k->bg, 35) };
    for (int y = 0; y < DOTS_H; y++) {
        for (int sub = 0; sub < SY; sub++) {
            uint32_t *row = px + (size_t)(y * SY + sub) * TEX_W;
            /* Scanlines: the last of each scan's five rows darker. */
            const uint32_t *p = (g_scanlines && sub == SY - 1) ? dim : pal;
            for (int x = 0; x < DOTS_W; x++) {
                uint32_t c = p[g_dots[y][x]];
                row[x * SX] = c;
                row[x * SX + 1] = c;
            }
        }
    }
}

/* --dump: the 576 x 208 raster as a 24-bit BMP in the current colours. */
static int dump_bmp(const char *path) {
    render_dots(1);
    const colour_t *k = &COLOURS[g_colour];
    uint32_t pal[3] = { 0, k->fg, k->bg };
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "--dump: can't write %s\n", path); return 1; }
    int rowb = (DOTS_W * 3 + 3) & ~3;
    uint32_t size = 54u + (uint32_t)rowb * DOTS_H;
    uint8_t h[54] = { 'B', 'M' };
    #define PUT32(o, v) (h[o] = (uint8_t)(v), h[o+1] = (uint8_t)((v) >> 8), \
                         h[o+2] = (uint8_t)((v) >> 16), h[o+3] = (uint8_t)((v) >> 24))
    PUT32(2, size); PUT32(10, 54u); PUT32(14, 40u);
    PUT32(18, (uint32_t)DOTS_W); PUT32(22, (uint32_t)DOTS_H);
    h[26] = 1; h[28] = 24;
    PUT32(34, (uint32_t)rowb * DOTS_H);
    #undef PUT32
    fwrite(h, 1, sizeof h, f);
    static uint8_t row[DOTS_W * 3 + 4];
    for (int y = DOTS_H - 1; y >= 0; y--) {
        memset(row, 0, (size_t)rowb);
        for (int x = 0; x < DOTS_W; x++) {
            uint32_t c = pal[g_dots[y][x]];
            row[x*3]   = (uint8_t)c;
            row[x*3+1] = (uint8_t)(c >> 8);
            row[x*3+2] = (uint8_t)(c >> 16);
        }
        fwrite(row, 1, (size_t)rowb, f);
    }
    fclose(f);
    printf("picture written to %s (%dx%d, port %02X, switches %02X)\n",
           path, DOTS_W, DOTS_H, g_port, g_sw);
    return 0;
}

/* ------------------------------------------------------------ title */

static Uint64 g_note_until = 0;     /* a settings note shows until then */
static char   g_note[96];

static void update_title(SDL_Window *win, int connected) {
    char t[200];
    if (g_note_until && SDL_GetTicks() < g_note_until) {
        snprintf(t, sizeof t, "VDM-1 - %s", g_note);
    } else if (!connected) {
        snprintf(t, sizeof t, "VDM-1 - waiting for emulator  (F1 keys)");
    } else {
        snprintf(t, sizeof t, "VDM-1 - port %02X (row %d, line %d first), "
                 "video %s, cursor %s, control %s, ROM %s  (F1 keys)",
                 g_port, g_port >> 4, g_port & 0x0F, VIDEO_NAME[SW_VIDEO(g_sw)],
                 CURSOR_NAME[SW_CURSOR(g_sw)], CONTROL_NAME[SW_CONTROL(g_sw)],
                 ROM_NAME[SW_ROM(g_sw)]);
    }
    SDL_SetWindowTitle(win, t);
}

static void note(SDL_Window *win, int connected, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_note, sizeof g_note, fmt, ap);
    va_end(ap);
    g_note_until = SDL_GetTicks() + 4000;
    update_title(win, connected);
}

/* ------------------------------------------------------------ messages */

static int handle_msg(uint8_t cmd, const uint8_t *p, uint16_t len) {
    switch (cmd) {
    case MSG_RESET:
        memset(g_ram, 0, sizeof g_ram);
        g_port = 0;
        g_dirty = 1;
        if (g_verbose) printf("VDM: reset\n");
        return 1;
    case MSG_MODE:
        if (len >= 2) {
            g_port = p[0];
            g_sw = p[1];
            g_dirty = 1;
            if (g_verbose) printf("VDM: mode port %02X switches %02X\n", g_port, g_sw);
        }
        return 1;
    case MSG_FRAME: {
        if (len < 2) return 0;
        int off = p[0] | (p[1] << 8);
        int n = len - 2;
        if (off >= RAM_SIZE) return 0;
        if (off + n > RAM_SIZE) n = RAM_SIZE - off;
        memcpy(g_ram + off, p + 2, (size_t)n);
        g_dirty = 1;
        return 0;
    }
    default:
        fprintf(stderr, "VDM: unknown cmd %02X (len %u)\n", cmd, len);
        return 0;
    }
}

/* ------------------------------------------------------------ keys */

static SOCKET g_csock = INVALID_SOCKET;   /* the emulator, when connected */
static const char *g_type = NULL;         /* --type KEYS, sent once on connect */

static void send_key(uint8_t k) {
    if (g_csock == INVALID_SOCKET) return;   /* nobody to type into */
    uint8_t m[5] = { WIRE_MAGIC, MSG_KEY, 1, 0, k };
    send(g_csock, (const char *)m, (int)sizeof m, 0);   /* 5 bytes: fits */
    if (g_verbose) printf("VDM: key %02X\n", k);
}

/* A key press that is not text: the codes in the header comment.
 * Returns 1 if it sent something. */
static int key_down(const SDL_KeyboardEvent *k) {
    SDL_Keymod m = k->mod;
    int ctrl = (m & SDL_KMOD_CTRL) != 0;
    int alt  = (m & SDL_KMOD_ALT) != 0;     /* AltGr = Ctrl+Alt: leave it to text */
    switch (k->key) {
    case SDLK_RETURN: case SDLK_KP_ENTER: send_key(0x0D); return 1;
    case SDLK_BACKSPACE: send_key(0x08); return 1;
    case SDLK_TAB:       send_key(0x09); return 1;
    case SDLK_ESCAPE:    send_key(0x1B); return 1;
    case SDLK_DELETE:    send_key(0x7F); return 1;
    case SDLK_UP:        send_key(0x17); return 1;   /* CUTER: ^W */
    case SDLK_DOWN:      send_key(0x1A); return 1;   /* ^Z */
    case SDLK_LEFT:      send_key(0x01); return 1;   /* ^A */
    case SDLK_RIGHT:     send_key(0x13); return 1;   /* ^S */
    case SDLK_HOME:      send_key(0x0E); return 1;   /* ^N */
    default: break;
    }
    if (ctrl && !alt) {
        SDL_Keycode c = k->key;
        if (c >= 'a' && c <= 'z') { send_key((uint8_t)(c - 'a' + 1)); return 1; }
        switch (c) {
        case '[':  send_key(0x1B); return 1;
        case '\\': send_key(0x1C); return 1;
        case ']':  send_key(0x1D); return 1;
        case '6':  send_key(0x1E); return 1;   /* Ctrl+^ on US layouts */
        case '-':  send_key(0x1F); return 1;   /* Ctrl+_ */
        case '2':  send_key(0x00); return 1;   /* Ctrl+@ */
        default: break;
        }
    }
    return 0;
}

/* --type: turn KEYS into SDL events and queue them, so the test drives
 * key_down and the text path exactly as typing would. */
static void push_typed(const char *keys) {
    static const struct { const char *name; SDL_Keycode key; } NAMED[] = {
        { "enter", SDLK_RETURN }, { "bs", SDLK_BACKSPACE }, { "tab", SDLK_TAB },
        { "esc", SDLK_ESCAPE },   { "del", SDLK_DELETE },   { "up", SDLK_UP },
        { "down", SDLK_DOWN },    { "left", SDLK_LEFT },    { "right", SDLK_RIGHT },
        { "home", SDLK_HOME },
    };
    static char text[2][256];          /* text events point into these */
    int nt = 0;
    for (const char *p = keys; *p; ) {
        SDL_Event ev;
        SDL_zero(ev);
        if (*p == '{') {
            const char *e = strchr(p, '}');
            if (!e) break;
            char name[16];
            size_t n = (size_t)(e - p - 1);
            if (n >= sizeof name) n = sizeof name - 1;
            memcpy(name, p + 1, n);
            name[n] = 0;
            ev.type = SDL_EVENT_KEY_DOWN;
            if (strncmp(name, "ctrl-", 5) == 0 && name[5]) {
                ev.key.key = (SDL_Keycode)(unsigned char)name[5];
                ev.key.mod = SDL_KMOD_LCTRL;
            } else {
                for (size_t i = 0; i < sizeof NAMED / sizeof NAMED[0]; i++)
                    if (strcmp(name, NAMED[i].name) == 0) ev.key.key = NAMED[i].key;
            }
            SDL_PushEvent(&ev);
            p = e + 1;
        } else {
            /* A run of plain characters is one text event, as SDL sends. */
            char *t = text[nt++ & 1];
            size_t n = 0;
            while (p[n] && p[n] != '{' && n < 255) n++;
            memcpy(t, p, n);
            t[n] = 0;
            ev.type = SDL_EVENT_TEXT_INPUT;
            ev.text.text = t;
            SDL_PushEvent(&ev);
            p += n;
        }
    }
}

/* ------------------------------------------------------------ main */

static void try_attach_parent_console(void) {
#ifdef _WIN32
    /* Output already going to a file or a pipe (cpmemu's autostart sends
     * it to logs\vdm-display.log): keep it. */
    DWORD t = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    if (t == FILE_TYPE_DISK || t == FILE_TYPE_PIPE) return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        freopen("CONIN$",  "r", stdin);
    }
#endif
}

int main(int argc, char **argv) {
    try_attach_parent_console();

    uint16_t port = DEFAULT_PORT;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
            g_verbose = 1;
        } else if (strcmp(argv[i], "-k") == 0 || strcmp(argv[i], "--keep") == 0) {
            g_keep = 1;
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            g_dump = argv[++i];
        } else if (strcmp(argv[i], "--type") == 0 && i + 1 < argc) {
            g_type = argv[++i];
        } else {
            int pn = atoi(argv[i]);
            if (pn > 0 && pn <= 65535) port = (uint16_t)pn;
        }
    }

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    settings_path_init();
    if (!g_dump) settings_load();     /* a test run draws in the defaults */

    SDL_Window *win = SDL_CreateWindow("VDM-1 - waiting for emulator  (F1 keys)",
                                       WIN_DEFAULT_W, WIN_DEFAULT_H,
                                       SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowAspectRatio(win, (float)TEX_W / TEX_H, (float)TEX_W / TEX_H);
    SDL_SetWindowMinimumSize(win, TEX_W / 4, TEX_H / 4);
    SDL_StartTextInput(win);          /* text events for the VDM keyboard */

    static winpos_t wp;
    char wpkey[8];
    snprintf(wpkey, sizeof wpkey, "%u", (unsigned)port);
    if (!g_dump) {
        winpos_open(&wp, "vdm-display", wpkey, 0);
        winpos_apply(&wp, win);
    }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);
    SDL_SetRenderLogicalPresentation(ren, TEX_W, TEX_H,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
                                         SDL_TEXTUREACCESS_STREAMING, TEX_W, TEX_H);
    if (!tex) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return 1;
    }
    /* Smooth when the window is smaller than the texture (text stays
     * readable), crisp at full size. */
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    static uint32_t pixels[TEX_W * TEX_H];

    SOCKET lsock = listener_open(port);
    if (lsock == INVALID_SOCKET) return 2;
    printf("vdm-display listening on 127.0.0.1:%d\n", port);

    static uint8_t acc[16384];
    size_t acc_len = 0;
    int connected = 0;
    int running = 1;
    int blink_shown = -1;             /* blink half last drawn */
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (!g_dump) winpos_event(&wp, &ev);
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                /* F-keys are this window's own; everything else is the
                 * VDM keyboard's, so Esc does not close the window. */
                if (ev.key.key == SDLK_F1) {
                    note(win, connected, "F2 colour (%s), F3 scanlines (%s)",
                         COLOURS[g_colour].name, g_scanlines ? "on" : "off");
                } else if (ev.key.key == SDLK_F2) {
                    g_colour = (g_colour + 1) % N_COLOURS;
                    if (!g_dump) settings_save();
                    g_dirty = 1;
                    note(win, connected, "colour: %s (F2 changes it)",
                         COLOURS[g_colour].name);
                } else if (ev.key.key == SDLK_F3) {
                    g_scanlines = !g_scanlines;
                    if (!g_dump) settings_save();
                    g_dirty = 1;
                    note(win, connected, "scanlines %s (F3 switches them)",
                         g_scanlines ? "on" : "off");
                } else {
                    key_down(&ev.key);
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                /* Typed text, one byte per ASCII character; anything
                 * outside 7-bit ASCII has no keyboard code. */
                for (const char *t = ev.text.text; *t; t++) {
                    unsigned char ch = (unsigned char)*t;
                    if (ch >= 0x20 && ch < 0x7F) send_key(ch);
                }
            }
        }
        if (!g_dump) winpos_tick(&wp);
        if (g_note_until && SDL_GetTicks() >= g_note_until) {
            g_note_until = 0;
            update_title(win, connected);
        }

        if (g_csock == INVALID_SOCKET) {
            g_csock = accept(lsock, NULL, NULL);
            if (g_csock != INVALID_SOCKET) {
                sock_set_nonblock(g_csock);
                acc_len = 0;
                connected = 1;
                printf("emulator connected\n");
                update_title(win, 1);
                if (g_type) { push_typed(g_type); g_type = NULL; }
            }
        }

        if (g_csock != INVALID_SOCKET) {
            for (;;) {
                if (acc_len >= sizeof acc) break;
                int rc = recv(g_csock, (char *)acc + acc_len,
                              (int)(sizeof acc - acc_len), 0);
                if (rc > 0) {
                    acc_len += (size_t)rc;
                } else if (rc == 0) {
                    closesocket(g_csock);
                    g_csock = INVALID_SOCKET;
                    connected = 0;
                    if (g_keep) {
                        printf("emulator closed - window kept (--keep)\n");
                        update_title(win, 0);
                        break;
                    }
                    printf("emulator closed - exiting\n");
                    running = 0;
                    break;
                } else {
                    int err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK) break;
                    closesocket(g_csock);
                    g_csock = INVALID_SOCKET;
                    connected = 0;
                    fprintf(stderr, "recv error: %d - exiting\n", err);
                    running = 0;
                    break;
                }
            }

            size_t off = 0;
            int title_dirty = 0;
            while (acc_len - off >= 4) {
                if (acc[off] != WIRE_MAGIC) { off++; continue; }   /* resync */
                uint8_t  cmd = acc[off + 1];
                uint16_t len = (uint16_t)(acc[off + 2] | (acc[off + 3] << 8));
                if (len > sizeof acc - 4) { off++; continue; }      /* garbage */
                if (acc_len - off < (size_t)4 + len) break;
                title_dirty |= handle_msg(cmd, acc + off + 4, len);
                off += 4 + len;
            }
            if (off > 0) {
                memmove(acc, acc + off, acc_len - off);
                acc_len -= off;
            }
            if (title_dirty) update_title(win, connected);
        }

        /* A blinking cursor: redraw at each half period. */
        int blink_on = g_dump ? 1 : (int)((SDL_GetTicks() / BLINK_MS) & 1) == 0;
        if (SW_CURSOR(g_sw) == 1 && blink_on != blink_shown && any_cursor())
            g_dirty = 1;
        if (g_dirty) {
            g_dirty = 0;
            blink_shown = blink_on;
            render_dots(blink_on);
            render_pixels(pixels);
            SDL_UpdateTexture(tex, NULL, pixels, TEX_W * 4);
        }
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        if (g_dump) SDL_Delay(5);      /* offscreen: no vsync to pace us */
    }

    int rc = g_dump ? dump_bmp(g_dump) : 0;
    if (g_csock != INVALID_SOCKET) closesocket(g_csock);
    closesocket(lsock);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    if (!g_dump) winpos_close(&wp);
    SDL_DestroyWindow(win);
    SDL_Quit();
    WSACleanup();
    return rc;
}
