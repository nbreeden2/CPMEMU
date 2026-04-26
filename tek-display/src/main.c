/*
 * tek-display — SDL3 renderer for the Tektronix 4010/4014 emulation.
 *
 * Step 3 (this build): real storage-tube rendering on SDL3. Two
 * streaming textures (permanent + temporary) drive the upstream's
 * two-surface model. Vectors, points, screen erase, and the
 * drawing-spot fade are all live. Character rendering is a
 * placeholder rectangle for now (Step 3.5 / Step 6 swaps in a real
 * bitmap font).
 *
 * Subsequent steps:
 *   Step 4 — TCP client to cpmemu's tcp-listen serial backend
 *   Step 5 — drive end-to-end with .plt files from the plotv1 disk
 *   Step 6 — polish: bitmap font, more CLI flags, README
 *
 * See ../TEK_DISPLAY.md for the full design.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "tube.h"

/* Tektronix 4010 / 4014 native raster (matches windowWidth /
 * windowHeight defaults in tube.c). */
#define TEK_W   1024
#define TEK_H    780

/* Background colour, rendered in main.c only when the textures
 * haven't been painted yet (very first frame). After that the
 * permanent texture itself carries the BG flood. Same HSL→RGB
 * formula upstream uses: pure dim green, no saturation kick. */
static const uint8_t BG_R = 0;
static const uint8_t BG_G = (uint8_t)(0.08 * 255);
static const uint8_t BG_B = 0;

static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s [--input FILE]\n"
        "  --input FILE   Feed FILE (a .plt or raw escape stream)\n"
        "                 to the decoder. Without this, the window\n"
        "                 opens empty (Step 4 will replace this with\n"
        "                 a TCP client to cpmemu).\n",
        prog);
}

int main(int argc, char *argv[]) {
    const char *input_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
            input_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 ||
                   strcmp(argv[i], "--help") == 0) {
            usage(argv[0]); return 0;
        } else {
            fprintf(stderr, "unknown arg: %s\n", argv[i]);
            usage(argv[0]); return 2;
        }
    }
    if (input_path && tube_load_input_file(input_path) != 0) return 1;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *win = SDL_CreateWindow(
        "Tek 4010 - Step 3",
        TEK_W, TEK_H, SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); SDL_Quit(); return 1; }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); SDL_DestroyWindow(win); SDL_Quit(); return 1; }
    SDL_SetRenderVSync(ren, 1);
    SDL_SetRenderLogicalPresentation(
        ren, TEK_W, TEK_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);

    /* Two textures, full Tek raster, ARGB8888.
     *   tex_perm — the storage tube. Permanent across frames; only
     *              cleared on tube_clearPersistent.
     *   tex_temp — the bright drawing spot. Faded each frame; new
     *              vectors land here too at higher intensity.
     *
     * tube.c owns the backing pixel buffers and pushes them via
     * SDL_UpdateTexture each frame — guarantees persistence in a
     * way streaming + Lock/Unlock didn't (driver-dependent). */
    SDL_Texture *tex_perm = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
        TEK_W, TEK_H);
    SDL_Texture *tex_temp = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
        TEK_W, TEK_H);
    if (!tex_perm || !tex_temp) {
        fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
        return 1;
    }
    /* Permanent draws as opaque (NONE blend); we always overwrite. */
    SDL_SetTextureBlendMode(tex_perm, SDL_BLENDMODE_NONE);
    /* Temporary blends additively so its bright pixels add to the
     * persistent green underneath without darkening it — matches
     * the upstream's CAIRO_OPERATOR_LIGHTEN composite. */
    SDL_SetTextureBlendMode(tex_temp, SDL_BLENDMODE_ADD);

    SDL_SetTextureScaleMode(tex_perm, SDL_SCALEMODE_LINEAR);
    SDL_SetTextureScaleMode(tex_temp, SDL_SCALEMODE_LINEAR);

    /* tube.c allocates its backing buffers + primes permanent with
     * the BG flood. */
    tube_set_textures(tex_perm, tex_temp);

    printf("tek-display Step 3: storage-tube renderer up\n");
    printf("  ESC or Ctrl-Q to quit.\n");

    int first = 1;
    int running = 1;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN) {
                if (ev.key.key == SDLK_ESCAPE) running = 0;
                else if (ev.key.key == SDLK_Q &&
                         (ev.key.mod & SDL_KMOD_CTRL)) running = 0;
                else if (ev.key.key == SDLK_HOME ||
                         ev.key.key == SDLK_PAGEUP ||
                         ev.key.key == SDLK_PAGEDOWN) {
                    /* Match upstream: any of these requests a screen
                     * erase. Decoder picks it up next frame. */
                    tube_doClearPersistent = 1;
                }
            }
        }

        /* Lock both textures, fade temporary, run decoder, unlock. */
        tube_begin_frame();
        tek4010_draw(NULL, NULL, first);
        tube_end_frame();
        first = 0;

        /* Composite to screen: dark BG (in case the textures don't
         * cover the full window after a resize), permanent under,
         * temporary added over. */
        SDL_SetRenderDrawColor(ren, BG_R, BG_G, BG_B, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex_perm, NULL, NULL);
        SDL_RenderTexture(ren, tex_temp, NULL, NULL);
        SDL_RenderPresent(ren);
    }

    SDL_DestroyTexture(tex_perm);
    SDL_DestroyTexture(tex_temp);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("tek-display: closed cleanly.\n");
    return 0;
}
