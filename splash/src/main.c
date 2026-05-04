/*
 * splash - display a BMP for a few seconds in a borderless window.
 *
 * Intended as a startup splash for cpmemu.exe, launched in the
 * background from start.bat just before cpmemu itself. Closes on
 * timeout or any user input (click, key, window close).
 *
 * Usage: splash IMAGE.bmp [SECONDS]
 *   SECONDS defaults to 3.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void die(const char *msg) {
    /* /SUBSYSTEM:WINDOWS means no console - surface errors via a
     * message box so they're not silently swallowed. */
    MessageBoxA(NULL, msg, "splash", MB_ICONERROR | MB_OK);
}

int main(int argc, char *argv[]) {
    if (argc < 2 || argc > 3) {
        die("Usage: splash IMAGE.bmp [SECONDS]\n"
            "SECONDS defaults to 3.");
        return 2;
    }
    const char *bmp_path = argv[1];
    double seconds = 3.0;
    if (argc >= 3) {
        char *end;
        double v = strtod(argv[2], &end);
        if (*end != 0 || v <= 0.0 || v > 600.0) {
            die("splash: SECONDS must be a number in (0, 600].");
            return 2;
        }
        seconds = v;
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        char buf[256];
        snprintf(buf, sizeof buf, "SDL_Init: %s", SDL_GetError());
        die(buf);
        return 1;
    }

    SDL_Surface *surf = SDL_LoadBMP(bmp_path);
    if (!surf) {
        char buf[512];
        snprintf(buf, sizeof buf, "Cannot load %s\n%s",
                 bmp_path, SDL_GetError());
        die(buf);
        SDL_Quit();
        return 1;
    }
    int img_w = surf->w;
    int img_h = surf->h;

    /* Borderless + always-on-top so the splash sits cleanly over the
     * cpmemu console window that's about to spawn behind it. */
    SDL_Window *win = SDL_CreateWindow(
        "splash", img_w, img_h,
        SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP);
    if (!win) {
        char buf[256];
        snprintf(buf, sizeof buf, "SDL_CreateWindow: %s", SDL_GetError());
        die(buf);
        SDL_DestroySurface(surf);
        SDL_Quit();
        return 1;
    }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        char buf[256];
        snprintf(buf, sizeof buf, "SDL_CreateRenderer: %s", SDL_GetError());
        die(buf);
        SDL_DestroyWindow(win);
        SDL_DestroySurface(surf);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);

    SDL_Texture *tex = SDL_CreateTextureFromSurface(ren, surf);
    SDL_DestroySurface(surf);
    if (!tex) {
        char buf[256];
        snprintf(buf, sizeof buf, "SDL_CreateTextureFromSurface: %s",
                 SDL_GetError());
        die(buf);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    Uint64 deadline = SDL_GetTicks() + (Uint64)(seconds * 1000.0);

    int running = 1;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT ||
                ev.type == SDL_EVENT_KEY_DOWN ||
                ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                running = 0;
            }
        }
        if (SDL_GetTicks() >= deadline) running = 0;

        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
    }

    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
