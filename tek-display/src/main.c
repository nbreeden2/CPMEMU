/*
 * tek-display — SDL3 renderer for the Tektronix 4010/4014 emulation.
 *
 * Step 1 (this build): SDL3 window scaffold only. Opens a 1024x780
 * black window, runs an event loop until the user quits (window close,
 * ESC, or Ctrl-Q). No decoder, no networking, no rendering primitives
 * — just the toolchain proving itself end-to-end.
 *
 * Subsequent steps wire in:
 *   Step 2 — the decoder lifted verbatim from rricharz/Tek4010
 *   Step 3 — storage-tube rendering (two streaming textures, fade)
 *   Step 4 — TCP client to cpmemu's tcp-listen serial backend
 *   Step 5 — drive end-to-end with a .plt file from the plotv1 disk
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

/* Tektronix 4010 / 4014 native raster. The original tube was 1024 wide
 * and ~780 tall (the 4014 with the enhanced graphics module went to
 * 4096 but software still addresses 1024). Upstream uses these as the
 * default window size; we follow. */
#define TEK_W   1024
#define TEK_H    780

/* Background "flood gun" colour — a very dim green, not pure black.
 * Matches upstream's BLACK_INTENSITY=0.08, BLACK_SATURATION=0.2 with
 * the HSL→RGB formula RGB = (intensity*sat, intensity, intensity*sat)
 * that we'll reuse throughout the rendering port. */
static const uint8_t BG_R = (uint8_t)(0.08 * 0.2 * 255);  /* ~4 */
static const uint8_t BG_G = (uint8_t)(0.08 * 255);        /* ~20 */
static const uint8_t BG_B = (uint8_t)(0.08 * 0.2 * 255);  /* ~4 */

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *win = SDL_CreateWindow(
        "Tek 4010 - waiting for emulator (Step 1 scaffold)",
        TEK_W, TEK_H,
        SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);

    /* Logical presentation locks the coordinate system to the Tek's
     * native raster while letting the OS scale to whatever physical
     * window size the user picks. STRETCH (not INTEGER_SCALE) because
     * vector graphics scale gracefully — we don't need the chunky
     * pixel-perfect look DAZZLER wants. */
    SDL_SetRenderLogicalPresentation(
        ren, TEK_W, TEK_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);

    printf("tek-display: scaffold up; %dx%d Tek native raster.\n",
           TEK_W, TEK_H);
    printf("  ESC or Ctrl-Q to quit.\n");

    int running = 1;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                if (ev.key.key == SDLK_ESCAPE) running = 0;
                else if (ev.key.key == SDLK_Q &&
                         (ev.key.mod & SDL_KMOD_CTRL)) running = 0;
            }
        }

        SDL_SetRenderDrawColor(ren, BG_R, BG_G, BG_B, 255);
        SDL_RenderClear(ren);
        SDL_RenderPresent(ren);
    }

    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("tek-display: closed cleanly.\n");
    return 0;
}
