/*
 * tek-display — SDL3 renderer for the Tektronix 4010/4014 emulation.
 *
 * Step 2 (this build): SDL3 window + decoder lifted verbatim from
 * rricharz/Tek4010, driven by an --input FILE harness. The renderer
 * primitives in tube.c are stubs that *log* what the decoder
 * requests; nothing is drawn yet. This is the checkpoint where we
 * verify the decoder parses real .plt files cleanly before Step 3
 * adds the actual storage-tube rendering.
 *
 * Subsequent steps:
 *   Step 3 — port tube.c rendering primitives to SDL3 streaming
 *            textures (two-surface model + fade)
 *   Step 4 — TCP client to cpmemu's tcp-listen serial backend
 *   Step 5 — drive end-to-end with .plt files from the plotv1 disk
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

/* Tektronix 4010 / 4014 native raster (matches windowWidth/windowHeight
 * defaults in tube.c). */
#define TEK_W   1024
#define TEK_H    780

/* HSL→RGB via upstream's formula at flood-gun-glow (background) levels:
 * RGB = (intensity*sat, intensity, intensity*sat), intensity=0.08, sat=0.2. */
static const uint8_t BG_R = (uint8_t)(0.08 * 0.2 * 255);
static const uint8_t BG_G = (uint8_t)(0.08 * 255);
static const uint8_t BG_B = (uint8_t)(0.08 * 0.2 * 255);

static void usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s [--input FILE]\n"
        "  --input FILE   Feed FILE to the decoder as input (a .plt or\n"
        "                 raw escape stream). Step 2 logs every drawing\n"
        "                 op the decoder asks for; nothing is rendered.\n"
        "                 Without this flag the window opens empty.\n",
        prog);
}

int main(int argc, char *argv[]) {
    const char *input_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
            input_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 ||
                   strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "unknown arg: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    if (input_path) {
        if (tube_load_input_file(input_path) != 0) return 1;
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *win = SDL_CreateWindow(
        "Tek 4010 - Step 2 (decoder log-only)",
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
    SDL_SetRenderLogicalPresentation(
        ren, TEK_W, TEK_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);

    printf("tek-display Step 2: window up; decoder is %s\n",
           input_path ? "fed from --input file" : "idle (no --input given)");
    printf("  ESC or Ctrl-Q to quit.\n");

    /* Initial state for the decoder. tek4010_draw uses 'first=1' on
     * the first call to do one-time setup (background colour,
     * font sizing). */
    int first = 1;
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

        /* Drive the decoder. It pulls bytes from tube_isInput /
         * tube_getInputChar (our --input buffer) and calls into the
         * tube_draw* stubs, which log. */
        tek4010_draw(NULL, NULL, first);
        first = 0;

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
