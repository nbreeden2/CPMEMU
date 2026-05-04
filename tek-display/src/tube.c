/*
 * tube.c — renderer + I/O harness, port of rricharz/Tek4010's tube.c.
 *
 * Step 3 (this revision): replaces the log-only stubs with actual
 * SDL3 rendering against two streaming textures (the upstream's
 * permanent/temporary cairo surfaces). Vector lines, points, screen
 * erase, and the storage-tube fade are all live. Character rendering
 * is a placeholder filled rectangle — Step 3.5 / 6 swaps in a real
 * bitmap font.
 *
 * Architectural shape:
 *
 *   main.c creates two SDL_Textures (RGBA8888 streaming),
 *   hands them here once via tube_set_textures.
 *
 *   Each frame:
 *     main.c → tube_begin_frame()      ← locks both textures, applies
 *                                         the temporary-surface fade
 *     main.c → tek4010_draw(...)       ← decoder calls into tube_*
 *                                         primitives, which write
 *                                         pixels to the locked buffers
 *     main.c → tube_end_frame()        ← unlocks both
 *     main.c blits permanent under, temporary over with ADD blend,
 *     SDL_RenderPresent.
 *
 * The decoder still passes its cairo_t *cr, *cr2 around — we ignore
 * those parameters entirely. Real targets are the static buffers
 * inside this file.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <SDL3/SDL.h>

#include "tube.h"

/* 8x16 monochrome ASCII font, defined in font_8x16.c. MSB is leftmost
 * pixel; 16 rows top-to-bottom. */
extern const uint8_t font_8x16[128][16];

/* ---- Visual constants from upstream ---------------------------- */

#define WRITE_TROUGH_INTENSITY  0.5
#define WRITE_TROUGH_SATURATION 0.2
#define NORMAL_INTENSITY        0.7
#define NORMAL_SATURATION       0.2
#define BRIGHT_SPOT_INTENSITY   1.0
#define BRIGHT_SPOT_SATURATION  0.7
#define BLACK_INTENSITY         0.08
#define BLACK_SATURATION        0.2

/* Per-frame temporary-surface decay. Upstream uses FADE=0.3 against
 * a 35ms timer (≈28.5Hz). We render at vsync (typically 60Hz, 16.7ms
 * per frame), so to match upstream's *perceived* decay duration we
 * apply a smaller per-frame fade. 0.15 gives roughly the same
 * 100-150ms half-life as upstream. */
#define FADE                    0.15  /* per-frame multiplier = 1-FADE */

/* ---- Globals the decoder expects (extern in tube.h) ------------ */

enum LineType ltype = SOLID;

int  tube_doClearPersistent = 0;
int  windowWidth  = 1024;
int  windowHeight = 780;

int  argFull = 0, argTab1 = 0, argRaw = 0, argAPL = 0;
int  argAutoClear = 0, argKeepSize = 0, argHideCursor = 0;
int  argWait = 0, argFast = 0;
int  argBaud = 19200;          /* default matches upstream rricharz */

int  hDotsPerChar = 14;
int  vDotsPerChar = 22;

int  refresh_interval = 35;
long refreshCount     = 0;

int  showCursor = 0, isBrightSpot = 0;
int  isGinMode = 0, isGinSuppress = 0;

int  specialPlotMode = 0, defocussed = 0;
int  intensity = 100, aplMode = 0;
int  user_intensity = 50;       /* HUD knob; 50 ⇒ unity multiplier */

int  plotPointMode = 0, writeThroughMode = 0;

int  tube_x0 = 0, tube_x2 = 0, tube_y0 = 0, tube_y2 = 0;

int  leftmargin = 0;

double pensize = 1.0;

FILE *putKeys = NULL;

/* ---- Input ring buffer ---------------------------------------- *
 *
 * Both the file harness and the TCP client (Step 4) feed bytes here.
 * The decoder pulls them out via tube_isInput / tube_getInputChar.
 * Sized to absorb a frame's worth of recv plus headroom — the
 * largest .plt in the corpus is ~30 KB, fits in 64 KB with room.
 */

/* 4 MB - large enough for any practical .plt file fed via --input.
 * Originally 64 KB, which silently truncated bigger files (e.g. the
 * 167 KB NIMOY.PLT in the Image2PLT corpus rendered as just the top
 * ~38% of the image with a single warning to stderr). The TCP path
 * doesn't care since bytes drain into the decoder as fast as the
 * 8080 emits them, but --input pre-loads the whole file. */
#define INPUT_RING_SIZE (4 * 1024 * 1024)

static uint8_t  input_ring[INPUT_RING_SIZE];
static size_t   input_w = 0;
static size_t   input_r = 0;
static size_t   input_count = 0;

void tube_push_input(const uint8_t *data, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (input_count >= INPUT_RING_SIZE) {
            /* Overflow drops bytes. cpmemu serial backend never
             * sends faster than the 8080 issues OUTs (~9600 baud
             * effective when SIO_BACKEND is tcp-listen), so this is
             * essentially impossible in practice. Log once if it
             * ever happens. */
            static int warned = 0;
            if (!warned) {
                fprintf(stderr, "tube_push_input: ring buffer overflow\n");
                warned = 1;
            }
            return;
        }
        input_ring[input_w] = data[i];
        input_w = (input_w + 1) % INPUT_RING_SIZE;
        input_count++;
    }
}

int tube_load_input_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "tube_load_input_file: cannot open %s\n", path);
        return -1;
    }
    /* Fixed 64 KB read chunk - independent of INPUT_RING_SIZE so the
     * ring can grow large (multi-MB) without stack-allocating a buffer
     * to match. The original code sized this `buf` to INPUT_RING_SIZE,
     * which silently became a stack overflow once the ring went past
     * ~1 MB on Windows' default 1 MB thread stack. */
    uint8_t buf[64 * 1024];
    size_t total = 0;
    for (;;) {
        size_t got = fread(buf, 1, sizeof buf, f);
        if (got == 0) break;
        tube_push_input(buf, got);
        total += got;
    }
    fclose(f);
    fprintf(stderr, "tube: loaded %zu bytes from %s\n", total, path);
    return 0;
}

/* Baud-rate throttle, ported from upstream's tube_isInput /
 * tube_getInputChar. characterInterval is in 100µs units and is
 * recomputed lazily from argBaud (so a runtime --baud override could
 * be added without restarting). charResetCount tracks how many bytes
 * we've handed the decoder since input started flowing; we hold each
 * byte until enough wall time has elapsed to keep up with the
 * configured baud rate. argBaud=0 disables throttling entirely. */
static long characterInterval = 0;
static long charResetCount    = 0;

static void update_baud(void) {
    if (argBaud > 0) {
        characterInterval = 100000L / argBaud;       /* 100µs units */
        if (characterInterval < 1) characterInterval = 1;
    } else {
        characterInterval = 0;
    }
    /* Upstream auto-enables --fast above 19200 baud — at higher
     * rates the per-frame fade isn't fast enough to keep up and the
     * display chops. Mirror that here. */
    if (argBaud > 19200) argFast = 1;
}

int tube_isInput(void) {
    if (isGinMode) return 0;
    if (input_count == 0) {
        /* Reset the baud throttle when input drains, so the *next*
         * stream of bytes starts the timer fresh — matches upstream's
         * tube_u100ResetSeconds(1) on bytesWaiting==0. */
        tube_u100ResetSeconds(1);
        charResetCount = 0;
        return 0;
    }
    return 1;
}

int tube_getInputChar(void) {
    if (input_count == 0) return -1;
    if (characterInterval == 0 && argBaud > 0) update_baud();
    if (characterInterval > 0) {
        long t = tube_u100ResetSeconds(0);
        if (t < charResetCount * characterInterval) {
            /* Not enough wall time yet — pretend we have no input
             * this round so the decoder yields back to the renderer.
             * Next frame we'll try again. */
            return -1;
        }
    }
    int b = input_ring[input_r];
    input_r = (input_r + 1) % INPUT_RING_SIZE;
    input_count--;
    charResetCount++;
    return b;
}

/* ---- Time helpers --------------------------------------------- */

long tube_mSeconds(void) {
    static int initialized = 0;
    static DWORD start;
    DWORD now = GetTickCount();
    if (!initialized) { start = now; initialized = 1; }
    return (long)(now - start);
}

long tube_u100ResetSeconds(int reset) {
    static LARGE_INTEGER freq, start;
    static int initialized = 0;
    if (!initialized) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        initialized = 1;
    }
    if (reset) { QueryPerformanceCounter(&start); return 0; }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (long)(((now.QuadPart - start.QuadPart) * 10000) / freq.QuadPart);
}

/* ---- Texture state -------------------------------------------- */

/* We own the backing buffers for both surfaces. SDL_LockTexture on
 * a streaming texture isn't reliably persistent across frames in
 * SDL3 — driver-dependent. Owning the buffers in malloc memory and
 * pushing them via SDL_UpdateTexture each frame gives us guaranteed
 * persistence and zero ambiguity, at the cost of one ~3MB upload per
 * frame per texture (negligible at 60Hz on any modern GPU). */
static SDL_Texture *tex_perm = NULL;
static SDL_Texture *tex_temp = NULL;
static uint32_t    *pix_perm = NULL;     /* our buffer, sized tex_w*tex_h */
static uint32_t    *pix_temp = NULL;
static int          pitch_perm_px = 0;   /* always tex_w (linear buffer) */
static int          pitch_temp_px = 0;
static int          tex_w = 0;
static int          tex_h = 0;
static int          ready = 0;

void tube_set_textures(SDL_Texture *permanent, SDL_Texture *temporary) {
    tex_perm = permanent;
    tex_temp = temporary;
    float fw, fh;
    SDL_GetTextureSize(tex_perm, &fw, &fh);
    tex_w = (int)fw;
    tex_h = (int)fh;

    free(pix_perm); free(pix_temp);
    size_t n = (size_t)tex_w * (size_t)tex_h;
    pix_perm = (uint32_t *)calloc(n, sizeof(uint32_t));
    pix_temp = (uint32_t *)calloc(n, sizeof(uint32_t));
    if (!pix_perm || !pix_temp) {
        fprintf(stderr, "tube_set_textures: out of memory for %dx%d buffers\n",
                tex_w, tex_h);
        ready = 0;
        return;
    }
    pitch_perm_px = tex_w;
    pitch_temp_px = tex_w;

    /* Prime the persistent buffer with the BG flood so the very
     * first frame shows the storage tube glow even before any draw
     * happens. */
    int g = (int)(BLACK_INTENSITY * 255.0);
    uint32_t bg = (uint32_t)0xFF000000 | ((uint32_t)g << 8);
    for (int i = 0; i < tex_w * tex_h; i++) pix_perm[i] = bg;

    ready = 1;
}

/* HSL-ish → ARGB8888. Upstream's formula is RGB = (i*s, i, i*s). */
static uint32_t tube_color_argb(double intensity, double saturation,
                                int alpha255) {
    int r = (int)(intensity * saturation * 255.0); if (r > 255) r = 255;
    int g = (int)(intensity * 255.0);              if (g > 255) g = 255;
    int b = (int)(intensity * saturation * 255.0); if (b > 255) b = 255;
    return ((uint32_t)alpha255 << 24) |
           ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* The flood-gun BG: (0, BLACK_INTENSITY, 0) — pure green, no
 * saturation kick. Matches upstream's tube_clearPersistent line. */
static uint32_t tube_bg_argb(int alpha255) {
    int g = (int)(BLACK_INTENSITY * 255.0);
    return ((uint32_t)alpha255 << 24) | ((uint32_t)g << 8);
}

/* Apply the per-frame fade to the temporary buffer: multiply each
 * channel by (1 - FADE). Operates on the locked pix_temp directly.
 * ~800k pixels at our default size; runs in well under a millisecond.
 *
 * In argFast mode, upstream just clears the temp surface — we do the
 * same (zero out pix_temp). */
static void apply_fade(void) {
    if (argFast) {
        memset(pix_temp, 0,
               (size_t)pitch_temp_px * (size_t)tex_h * sizeof(uint32_t));
        return;
    }
    /* mul = (uint16_t)((1-FADE) * 256) = 179 — using fixed-point so we
     * stay in integer math. */
    const uint32_t MUL = (uint32_t)((1.0 - FADE) * 256.0);   /* 179 */
    int total = pitch_temp_px * tex_h;
    for (int i = 0; i < total; i++) {
        uint32_t p = pix_temp[i];
        uint32_t a = (p >> 24) & 0xFF;
        uint32_t r = (p >> 16) & 0xFF;
        uint32_t g = (p >>  8) & 0xFF;
        uint32_t b =  p        & 0xFF;
        a = (a * MUL) >> 8;
        r = (r * MUL) >> 8;
        g = (g * MUL) >> 8;
        b = (b * MUL) >> 8;
        pix_temp[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

void tube_begin_frame(void) {
    if (!ready) return;
    apply_fade();
}

void tube_end_frame(void) {
    if (!ready) return;
    /* Push our owned pixel buffers up to the textures. Pitch is
     * tex_w * 4 (linear, no padding). */
    SDL_UpdateTexture(tex_perm, NULL, pix_perm, tex_w * (int)sizeof(uint32_t));
    SDL_UpdateTexture(tex_temp, NULL, pix_temp, tex_w * (int)sizeof(uint32_t));
}

/* ---- Pixel + line primitives ---------------------------------- */

/* Y-flip: Tek native 0=bottom, screen 0=top. */
static __inline int yflip(int y) { return tex_h - 1 - y; }

static __inline void put_pixel(uint32_t *buf, int pitch_px,
                               int x, int y, uint32_t argb) {
    if (x < 0 || x >= tex_w || y < 0 || y >= tex_h) return;
    buf[y * pitch_px + x] = argb;
}

/* On the temporary buffer we want additive bright spots — but we're
 * writing pixels directly, not blending. The fade machinery decays
 * what we write, so we just OVERWRITE with the bright value and let
 * fade do the work. Lighter pixel beats darker via the renderer's
 * SDL_BLENDMODE_ADD when temporary composites onto permanent. */
static __inline void put_pixel_max(uint32_t *buf, int pitch_px,
                                   int x, int y, uint32_t argb) {
    if (x < 0 || x >= tex_w || y < 0 || y >= tex_h) return;
    uint32_t cur = buf[y * pitch_px + x];
    /* Per-channel max so a bright write beats a faded older one. */
    uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        uint32_t a = (cur >> sh) & 0xFF;
        uint32_t b = (argb >> sh) & 0xFF;
        out |= ((a > b) ? a : b) << sh;
    }
    buf[y * pitch_px + x] = out;
}

/* Bresenham line. Stride is the dash period in pixels (0 = solid).
 * For dashed lines we walk the same Bresenham but skip pixels where
 * (step % stride) >= stride/2. Crude vs cairo's perfectly-aligned
 * cap-aware dashes, but visually matches at our pixel densities. */
static void draw_line(uint32_t *buf, int pitch_px,
                      int x0, int y0, int x1, int y1,
                      uint32_t argb, int dash_period, int dash_on,
                      int max_blend) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int step = 0;
    for (;;) {
        int paint = 1;
        if (dash_period > 0) paint = (step % dash_period) < dash_on;
        if (paint) {
            if (max_blend) put_pixel_max(buf, pitch_px, x0, y0, argb);
            else           put_pixel    (buf, pitch_px, x0, y0, argb);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
        step++;
    }
}

/* Filled disc, integer radius. Used for the bright drawing spot on
 * the temporary surface (point + character placeholder anchor). */
static void fill_disc(uint32_t *buf, int pitch_px,
                      int cx, int cy, int r, uint32_t argb,
                      int max_blend) {
    if (r <= 0) {
        if (max_blend) put_pixel_max(buf, pitch_px, cx, cy, argb);
        else           put_pixel    (buf, pitch_px, cx, cy, argb);
        return;
    }
    for (int dy = -r; dy <= r; dy++) {
        int span = (int)floor(sqrt((double)(r*r - dy*dy)) + 0.5);
        for (int dx = -span; dx <= span; dx++) {
            if (max_blend) put_pixel_max(buf, pitch_px, cx + dx, cy + dy, argb);
            else           put_pixel    (buf, pitch_px, cx + dx, cy + dy, argb);
        }
    }
}

/* ---- Map upstream LineType to our dash-period/on tuple --------- */

static void dash_for(enum LineType t, int *period, int *on) {
    /* Upstream's dashset[] = {2,6,2,2,6,3,3,3,6,6}, in 2-element
     * (on,off) pairs indexed by line type. Convert to (period, on). */
    switch (t) {
    case SOLID:     *period = 0; *on = 0; return;
    case DOTTED:    *period = 8; *on = 2; return;   /* 2 on, 6 off */
    case DOTDASH:   *period = 4; *on = 2; return;   /* 2 on, 2 off */
    case SHORTDASH: *period = 9; *on = 6; return;   /* 6 on, 3 off */
    case LONGDASH:  *period = 6; *on = 3; return;   /* 3 on, 3 off */
    }
    *period = 0; *on = 0;
}

/* ---- Renderer primitives — real bodies ------------------------ */

void tube_drawVector(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    if (!ready) return;

    int x0 = tube_x0, y0 = yflip(tube_y0);
    int x1 = tube_x2, y1 = yflip(tube_y2);

    int dp, don;
    dash_for(ltype, &dp, &don);

    if (writeThroughMode) {
        /* Bright but transient — bright spot only, no persistence. */
        uint32_t bright = tube_color_argb(WRITE_TROUGH_INTENSITY,
                                          WRITE_TROUGH_SATURATION, 200);
        draw_line(pix_temp, pitch_temp_px, x0, y0, x1, y1,
                  bright, dp, don, 1);
    } else {
        /* Permanent vector at intensity-modulated normal level.
         * user_intensity (HUD knob, 5..100, 50 = unity) multiplies the
         * escape-stream-driven intensity at write time. */
        double i_norm = BLACK_INTENSITY +
                        ((NORMAL_INTENSITY - BLACK_INTENSITY) *
                         intensity * user_intensity) / 5000.0;
        uint32_t perm = tube_color_argb(i_norm, NORMAL_SATURATION, 255);
        draw_line(pix_perm, pitch_perm_px, x0, y0, x1, y1,
                  perm, dp, don, 0);

        /* Bright spot on temp, also scaled by the knob (the same beam
         * draws both surfaces on real hardware). */
        uint32_t bright = tube_color_argb(
            (BRIGHT_SPOT_INTENSITY * user_intensity) / 50.0,
            BRIGHT_SPOT_SATURATION, 255);
        draw_line(pix_temp, pitch_temp_px, x0, y0, x1, y1,
                  bright, dp, don, 1);
    }
    isBrightSpot = 1;
}

void tube_drawPoint(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    if (!ready) return;
    int x = tube_x2, y = yflip(tube_y2);

    /* Dot on permanent. user_intensity scales same as drawVector.
     *
     * Saturation ramps with i_norm: dim points stay at NORMAL_SATURATION
     * (0.2) so they read as pure dim green, but bright points climb to
     * BRIGHT_SPOT_SATURATION (0.7) so a 100% intensity point on the
     * permanent surface matches the bright-spot color (RGB ~178/255/178)
     * instead of being pinned at RGB 51/255/51. Without this the
     * persistent image after fade looks markedly dimmer than the
     * bright spot it was just drawn with. (Vector drawing doesn't
     * suffer the same way because long lines accumulate luminous
     * area; single-pixel points needed the per-pixel boost.) */
    double i_norm = BLACK_INTENSITY +
                    ((1.0 - BLACK_INTENSITY) *
                     intensity * user_intensity) / 5000.0;
    double sat = NORMAL_SATURATION +
                 (BRIGHT_SPOT_SATURATION - NORMAL_SATURATION) * i_norm;
    uint32_t perm = tube_color_argb(i_norm, sat, 255);
    put_pixel(pix_perm, pitch_perm_px, x, y, perm);

    /* Bright disc on temporary, radius 2 + defocus (matches upstream). */
    uint32_t bright = tube_color_argb(
        (BRIGHT_SPOT_INTENSITY * intensity * user_intensity) / 5000.0,
        BRIGHT_SPOT_SATURATION, 255);
    fill_disc(pix_temp, pitch_temp_px, x, y, 2 + defocussed, bright, 1);
    isBrightSpot = 1;
}

void tube_drawCharacter(cairo_t *cr, cairo_t *cr2, char ch) {
    (void)cr; (void)cr2;
    if (!ready) return;

    int code = (unsigned char)ch;
    if (code < 0x20 || code >= 0x7F) {
        /* Non-printable. Decoder still expects cursor to advance. */
        tube_x0 += hDotsPerChar;
        return;
    }

    /* Glyph cell sits with its bottom row aligned to the cursor's
     * baseline. tube_y0 is in Tek coords (0=bottom); yflip(tube_y0)
     * puts us at the screen baseline row, and we extend upward by
     * vDotsPerChar pixels. */
    int screen_x   = tube_x0;
    int baseline_y = yflip(tube_y0);
    int top_y      = baseline_y - vDotsPerChar + 1;

    /* Colour: NORMAL on permanent (intensity-modulated), bright on
     * temporary so the just-typed character glints. user_intensity
     * scales same as drawVector. */
    double i_norm = BLACK_INTENSITY +
                    ((NORMAL_INTENSITY - BLACK_INTENSITY) *
                     intensity * user_intensity) / 5000.0;
    uint32_t perm   = tube_color_argb(i_norm, NORMAL_SATURATION, 255);
    uint32_t bright = tube_color_argb(
        (BRIGHT_SPOT_INTENSITY * user_intensity) / 50.0,
        BRIGHT_SPOT_SATURATION, 255);

    const uint8_t *glyph = font_8x16[code];

    /* Nearest-neighbour scale the 8×16 glyph to the cell's
     * (hDotsPerChar × vDotsPerChar). Cheap, blocky, looks fine for
     * the chart-label sizes the corpus uses. */
    for (int dy = 0; dy < vDotsPerChar; dy++) {
        int gy = (dy * 16) / vDotsPerChar;
        if (gy < 0 || gy > 15) continue;
        uint8_t row = glyph[gy];
        if (!row) continue;
        for (int dx = 0; dx < hDotsPerChar; dx++) {
            int gx = (dx * 8) / hDotsPerChar;
            if (gx < 0 || gx > 7) continue;
            if (row & (0x80u >> gx)) {
                int sx = screen_x + dx;
                int sy = top_y    + dy;
                put_pixel    (pix_perm, pitch_perm_px, sx, sy, perm);
                put_pixel_max(pix_temp, pitch_temp_px, sx, sy, bright);
            }
        }
    }

    /* Advance cursor right by one cell — matches upstream's
     * tube_drawCharacter behaviour. */
    tube_x0 += hDotsPerChar;
    isBrightSpot = 1;
}

void tube_crosshair(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    if (!ready) return;
    int x = tube_x0, y = yflip(tube_y0);
    uint32_t bright = tube_color_argb(BRIGHT_SPOT_INTENSITY,
                                      BRIGHT_SPOT_SATURATION, 200);
    /* Two long lines crossing at (x, y). */
    draw_line(pix_temp, pitch_temp_px, 0,         y, tex_w - 1, y, bright, 0, 0, 1);
    draw_line(pix_temp, pitch_temp_px, x,         0, x, tex_h - 1,    bright, 0, 0, 1);
    isBrightSpot = 1;
}

void tube_doCursor(cairo_t *cr2) {
    (void)cr2;
    /* Optional cursor marker — keep silent for now. */
}

void tube_clearPersistent(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    if (!ready) return;

    /* Paint persistent surface with BG (dim green flood). */
    uint32_t bg = tube_bg_argb(255);
    for (int y = 0; y < tex_h; y++) {
        uint32_t *row = pix_perm + y * pitch_perm_px;
        for (int x = 0; x < tex_w; x++) row[x] = bg;
    }

    /* Reset state matching upstream. */
    tube_doClearPersistent = 0;
    tube_x0 = 0;
    tube_y0 = windowHeight - vDotsPerChar;
    tube_x2 = tube_x0;
    tube_y2 = tube_y0;
    leftmargin = 0;
    plotPointMode = 0;
    ltype = SOLID;
    specialPlotMode = 0;
    intensity = 100;
    defocussed = 0;

    /* Paint temporary surface with semi-bright — this is the visible
     * "flash" the user sees on erase. The fade machinery decays it
     * over the next several frames. */
    uint32_t flash = tube_color_argb(BRIGHT_SPOT_INTENSITY / 2.0,
                                     BRIGHT_SPOT_SATURATION, 200);
    for (int y = 0; y < tex_h; y++) {
        uint32_t *row = pix_temp + y * pitch_temp_px;
        for (int x = 0; x < tex_w; x++) row[x] = flash;
    }

    isBrightSpot = 1;
}

void tube_clearSecond(cairo_t *cr2) {
    (void)cr2;
    /* The fade is applied at frame start (apply_fade in
     * tube_begin_frame). Decoder calls this each draw cycle but we
     * don't need to do anything extra here — the fade has already
     * happened for this frame. */
}

void tube_emulateDeflectionTime(void) {
    /* Optional period-fidelity sleep based on vector length. Skip
     * for now — Step 6 polish can re-enable if a corpus file
     * looks too "instant". */
}

void tube_setupPainting(cairo_t *cr, cairo_t *cr2, char *fontName) {
    (void)cr; (void)cr2; (void)fontName;
    /* Font setup is a no-op until Step 3.5 introduces the bitmap
     * font. */
}

void tube_changeCharacterSize(cairo_t *cr, cairo_t *cr2,
                              int charsPerLine, int charsPerPage,
                              double fontSize) {
    (void)cr; (void)cr2; (void)fontSize;
    if (charsPerLine > 0) hDotsPerChar = windowWidth / charsPerLine;
    if (charsPerPage > 0) vDotsPerChar = windowHeight / charsPerPage;
    leftmargin = 0;
}

int tube_translateKeyCode(int ch) {
    /* APL deferred. Identity map. */
    return ch;
}
