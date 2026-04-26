/*
 * tube.c — renderer + I/O harness, port of rricharz/Tek4010's tube.c.
 *
 * Step 2 (this revision): every drawing primitive is a logging stub
 * — they record what the decoder is asking for, but no pixels are
 * drawn. The input pipeline is a simple byte-buffer fed from
 * tube_load_input_file (the --input flag in main.c). This is the
 * checkpoint where we verify the decoder lifts cleanly and parses
 * a real .plt file from the corpus.
 *
 * Step 3 will replace the stubs with real SDL3 storage-tube
 * rendering against two streaming textures.
 *
 * Globals + visual constants are the upstream's verbatim — same
 * names, same values — so the decoder (tek4010.c, lifted as-is)
 * sees the world it expects.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tube.h"

/* ---- Globals the decoder expects ------------------------------- */

enum LineType ltype = SOLID;

int  tube_doClearPersistent = 0;
int  windowWidth  = 1024;
int  windowHeight = 780;

int  argFull       = 0;
int  argTab1       = 0;
int  argRaw        = 0;
int  argAPL        = 0;
int  argAutoClear  = 0;
int  argKeepSize   = 0;
int  argHideCursor = 0;
int  argWait       = 0;
int  argFast       = 0;

int  hDotsPerChar  = 14;       /* upstream default for non-APL */
int  vDotsPerChar  = 22;

int  refresh_interval = 35;    /* upstream's 35 ms timer */
long refreshCount     = 0;

int  showCursor      = 0;
int  isBrightSpot    = 0;
int  isGinMode       = 0;
int  isGinSuppress   = 0;

int  specialPlotMode = 0;
int  defocussed      = 0;
int  intensity       = 100;
int  aplMode         = 0;

int  plotPointMode    = 0;
int  writeThroughMode = 0;

int  tube_x0 = 0, tube_x2 = 0, tube_y0 = 0, tube_y2 = 0;

int  leftmargin = 0;

double pensize = 1.0;

FILE *putKeys = NULL;          /* keystrokes go here when wired up */

/* ---- Step 2 input harness: a byte buffer the decoder pulls from. */

static unsigned char *input_buf = NULL;
static size_t input_len  = 0;
static size_t input_pos  = 0;

int tube_load_input_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "tube_load_input_file: cannot open %s\n", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return -1; }

    input_buf = (unsigned char *)malloc((size_t)n);
    if (!input_buf) { fclose(f); return -1; }
    size_t got = fread(input_buf, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) {
        free(input_buf); input_buf = NULL;
        return -1;
    }
    input_len = (size_t)n;
    input_pos = 0;
    fprintf(stderr, "tube: loaded %zu bytes from %s\n", input_len, path);
    return 0;
}

int tube_isInput(void) {
    if (isGinMode) return 0;
    return (input_pos < input_len) ? 1 : 0;
}

int tube_getInputChar(void) {
    if (input_pos < input_len) return input_buf[input_pos++];
    return -1;
}

/* ---- Time helpers --------------------------------------------- */

static long start_ms = -1;

long tube_mSeconds(void) {
    DWORD now = GetTickCount();
    if (start_ms < 0) start_ms = (long)now;
    return (long)(now - (DWORD)start_ms);
}

long tube_u100ResetSeconds(int reset) {
    /* upstream uses gettimeofday at 100us granularity; we use
     * QueryPerformanceCounter for sub-millisecond precision. */
    static LARGE_INTEGER freq, start;
    static int initialized = 0;
    if (!initialized) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        initialized = 1;
    }
    if (reset) {
        QueryPerformanceCounter(&start);
        return 0;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    /* Return units of 100µs. */
    return (long)(((now.QuadPart - start.QuadPart) * 10000) / freq.QuadPart);
}

/* ---- Stub renderer primitives — log only --------------------- */

void tube_drawVector(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    fprintf(stderr, "  draw vector (%d,%d) -> (%d,%d) ltype=%d wt=%d int=%d\n",
            tube_x0, tube_y0, tube_x2, tube_y2, ltype,
            writeThroughMode, intensity);
    isBrightSpot = 1;
}

void tube_drawCharacter(cairo_t *cr, cairo_t *cr2, char ch) {
    (void)cr; (void)cr2;
    fprintf(stderr, "  draw char '%c' (0x%02X) at (%d,%d)\n",
            (ch >= 0x20 && ch < 0x7F) ? ch : '?',
            (unsigned char)ch, tube_x0, tube_y0);
    isBrightSpot = 1;
}

void tube_drawPoint(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    fprintf(stderr, "  draw point (%d,%d) intensity=%d defocus=%d\n",
            tube_x0, tube_y0, intensity, defocussed);
    isBrightSpot = 1;
}

void tube_crosshair(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    fprintf(stderr, "  crosshair at (%d,%d)\n", tube_x0, tube_y0);
}

void tube_clearPersistent(cairo_t *cr, cairo_t *cr2) {
    (void)cr; (void)cr2;
    fprintf(stderr, "  CLEAR PERSISTENT (screen erase / flash)\n");
    tube_x0 = 0; tube_y0 = windowHeight - vDotsPerChar;
    tube_x2 = 0; tube_y2 = 0;
    leftmargin = 0;
    plotPointMode = 0;
    writeThroughMode = 0;
    intensity = 100;
    defocussed = 0;
    isBrightSpot = 1;
}

void tube_clearSecond(cairo_t *cr2) {
    (void)cr2;
    /* Step 3 will fade the temporary surface here. Step 2 is silent. */
}

void tube_doCursor(cairo_t *cr2) {
    (void)cr2;
    /* No cursor in Step 2 logs — too noisy. */
}

void tube_emulateDeflectionTime(void) {
    /* upstream sleeps based on vector length to model CRT beam
     * deflection time. Step 2 doesn't care about timing fidelity;
     * skip the sleep entirely so a long .plt file finishes
     * promptly when we're tracing it. */
}

void tube_setupPainting(cairo_t *cr, cairo_t *cr2, char *fontName) {
    (void)cr; (void)cr2; (void)fontName;
    /* Font setup is a no-op in Step 2. */
}

void tube_changeCharacterSize(cairo_t *cr, cairo_t *cr2,
                              int charsPerLine, int charsPerPage,
                              double fontSize) {
    (void)cr; (void)cr2;
    fprintf(stderr, "  change char size: %d/line %d/page font=%.1f\n",
            charsPerLine, charsPerPage, fontSize);
    /* Update dot-per-char to match — the decoder uses these to
     * advance tube_x0/tube_y0. */
    if (charsPerLine > 0) hDotsPerChar = windowWidth / charsPerLine;
    if (charsPerPage > 0) vDotsPerChar = windowHeight / charsPerPage;
}

int tube_translateKeyCode(int ch) {
    /* APL key remapping deferred (non-goal in v1). Identity. */
    return ch;
}
