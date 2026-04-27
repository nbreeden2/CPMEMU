/*
 * tube.h — renderer interface, port of rricharz/Tek4010's tube.h.
 *
 * Step 2 (this revision): cairo_t is typedef'd to void so the
 * decoder (lifted verbatim from upstream tek4010.c) builds against
 * stub renderer functions that just log. Step 3 replaces cairo_t
 * with real SDL3 texture handles and writes the actual rendering
 * primitives.
 *
 * Symbol layout matches upstream — same function names, same global
 * variable names — so the decoder lifts unchanged.
 */

#ifndef TUBE_H
#define TUBE_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

/* Renderer handle — opaque in this Step. Step 3 makes this an
 * SDL3-backed thing. The decoder passes it around but never looks
 * inside, exactly like upstream's cairo_t. */
typedef void cairo_t;

/* Fonts (informational; no font rendering yet in Step 2/3). */
#define STANDARD_FONT      "monospace"
#define STANDARD_FONT_SIZE 18.0
#define APL_FONT           "APL385 Unicode"
#define APL_FONT_SIZE      20.0

enum LineType { SOLID, DOTTED, DOTDASH, SHORTDASH, LONGDASH };
extern enum LineType ltype;

/* Decoder/renderer state — defined in tube.c, referenced from
 * tek4010.c. Names match upstream; do not rename. */
extern int  tube_doClearPersistent;
extern int  windowWidth;
extern int  windowHeight;

extern int  argFull;
extern int  argTab1;
extern int  argRaw;
extern int  argAPL;
extern int  argAutoClear;
extern int  argKeepSize;
extern int  argHideCursor;
extern int  argWait;
extern int  argFast;
extern int  argBaud;          /* set via --baud; 0 = unthrottled */

extern int  hDotsPerChar;
extern int  vDotsPerChar;

extern int  refresh_interval;
extern long refreshCount;

extern int  showCursor;
extern int  isBrightSpot;
extern int  isGinMode;
extern int  isGinSuppress;

extern int  specialPlotMode;
extern int  defocussed;
extern int  intensity;
extern int  aplMode;

/* Front-panel intensity knob (HUD-driven, 5..100, default 50). Acts as
 * a write-current multiplier *on top of* the escape-stream-driven
 * `intensity` global: at user_intensity=50 the visual matches the
 * upstream tek4010's default brightness, at 100 vectors come out
 * roughly 2x brighter (clamped to channel max), at 5 they're barely
 * above the flood-gun BG. Period-correct write-current model — only
 * affects newly drawn pixels, never retroactively. */
extern int  user_intensity;

extern int  plotPointMode;
extern int  writeThroughMode;

extern int  tube_x0, tube_x2, tube_y0, tube_y2;

extern int  leftmargin;

extern double pensize;

/* I/O glue — upstream has these as FILE * over child-process pipes.
 * For Step 2 they back onto stdin/an --input file harness, the
 * decoder doesn't care. */
extern FILE *putKeys;

/* Public entry points used by the decoder. */
extern long tube_mSeconds(void);
extern long tube_u100ResetSeconds(int reset);
extern int  tube_translateKeyCode(int ch);
extern void tube_doCursor(cairo_t *cr2);
extern void tube_clearPersistent(cairo_t *cr, cairo_t *cr2);
extern void tube_clearSecond(cairo_t *cr2);
extern int  tube_isInput(void);
extern int  tube_getInputChar(void);
extern void tube_emulateDeflectionTime(void);
extern void tube_crosshair(cairo_t *cr, cairo_t *cr2);
extern void tube_drawVector(cairo_t *cr, cairo_t *cr2);
extern void tube_drawCharacter(cairo_t *cr, cairo_t *cr2, char ch);
extern void tube_drawPoint(cairo_t *cr, cairo_t *cr2);
extern void tube_setupPainting(cairo_t *cr, cairo_t *cr2, char *fontName);
extern void tube_changeCharacterSize(cairo_t *cr, cairo_t *cr2,
                                     int charsPerLine, int charsPerPage,
                                     double fontSize);

/* Top-level decoder entry — called once per frame from main. */
void tek4010_draw(cairo_t *cr, cairo_t *cr2, int first);

/* Push n bytes into the decoder's input ring. Used by the file
 * harness (one-shot at startup) and by the Step 4 TCP client (per
 * frame, from non-blocking recv). Overflow drops bytes and logs
 * once. */
void tube_push_input(const uint8_t *data, size_t n);

/* File harness: load a whole file into the ring. Returns 0 on
 * success, -1 on read error. Convenience wrapper over
 * tube_push_input. */
int tube_load_input_file(const char *path);

/* Step 3 rendering: main.c creates two streaming SDL_Textures and
 * hands them here once. The renderer owns the textures across
 * frames; tube.c just locks/unlocks per frame and writes through
 * the locked pointers. SDL_Texture is forward-declared as a void
 * pointer so this header doesn't need to drag in SDL3 — only
 * tube.c does. */
struct SDL_Texture;
typedef struct SDL_Texture SDL_Texture;

/* Bind the two textures. Call once after SDL renderer init. */
void tube_set_textures(SDL_Texture *permanent, SDL_Texture *temporary);

/* Begin/end a render frame. begin locks both textures, applies the
 * temporary-surface fade. The decoder is called between begin and
 * end, draws into the locked buffers via the tube_draw* primitives.
 * end unlocks both, leaving the textures ready for the renderer to
 * blit to the screen. */
void tube_begin_frame(void);
void tube_end_frame(void);

#endif /* TUBE_H */
