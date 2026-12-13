/* winpos.h - companion windows reopen where they were last left.
 *
 * Every companion program (dazzler-display, sdi-display, tek-display,
 * disk-display, frontpanel-display, d7a-player) uses this, and any new
 * companion should too: the window comes back at the size and place it
 * had when the program last ran, maximized if it was.
 *
 * The layout lives in <program>.window beside the .exe, one line per
 * instance key (normally the TCP port, so two Tek displays on
 * different ports keep separate places):
 *
 *     13750 120 80 512 512 0        key x y w h maximized
 *
 * One layout for every profile. Delete the file to go back to the
 * defaults. A folder that can't be written to is fine: the program
 * simply opens at its default place.
 *
 * Use:
 *     static winpos_t wp;
 *     winpos_open(&wp, "dazzler-display", "13750", test_mode);
 *     win = SDL_CreateWindow(...);          // default size
 *     winpos_apply(&wp, win);               // move/resize to the saved spot
 *     ... in the event loop: winpos_event(&wp, &ev);
 *     ... once per loop pass: winpos_tick(&wp);
 *     ... before SDL_DestroyWindow: winpos_close(&wp);
 *
 * Saving happens half a second after a move or resize settles, not only
 * at exit, because cpmemu may end a companion without a clean close.
 * A saved spot that is no longer on any screen (an undocked laptop) is
 * ignored. Test runs pass test_mode = 1: they open at the default size
 * and never read or write the file.
 *
 * Header-only: include it in exactly one .c file of the program. */
#ifndef WINPOS_H
#define WINPOS_H

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char        path[1024];
    char        key[32];
    int         enabled;              /* 0 = test mode / no path: never save */
    int         x, y, w, h, max;      /* last normal (not maximized) geometry */
    int         have;                 /* geometry above is valid */
    Uint64      due;                  /* SDL_GetTicks() when to save; 0 = clean */
    SDL_Window *win;
} winpos_t;

static void winpos__load(winpos_t *wp) {
    FILE *f = fopen(wp->path, "r");
    char line[256];
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char k[32];
        int x, y, w, h, m;
        if (line[0] == '#') continue;
        if (sscanf(line, "%31s %d %d %d %d %d", k, &x, &y, &w, &h, &m) == 6 &&
            strcmp(k, wp->key) == 0 && w > 0 && h > 0) {
            wp->x = x; wp->y = y; wp->w = w; wp->h = h; wp->max = m != 0;
            wp->have = 1;
        }
    }
    fclose(f);
}

/* Rewrite the file: other keys' lines kept, ours replaced. */
static void winpos__save(winpos_t *wp) {
    char tmp[1100], line[256], old[64][256];
    int  n = 0, i;
    FILE *f;
    if (!wp->enabled || !wp->have) return;
    f = fopen(wp->path, "r");
    if (f) {
        while (n < 64 && fgets(line, sizeof line, f)) {
            char k[32];
            if (line[0] == '#') continue;
            if (sscanf(line, "%31s", k) == 1 && strcmp(k, wp->key) != 0)
                strcpy(old[n++], line);
        }
        fclose(f);
    }
    snprintf(tmp, sizeof tmp, "%s.tmp", wp->path);
    f = fopen(tmp, "w");
    if (!f) { wp->enabled = 0; return; }        /* read-only folder: stop trying */
    fputs("# Window places, written by the program. Delete to reset.\n"
          "# key x y width height maximized\n", f);
    for (i = 0; i < n; i++) fputs(old[i], f);
    fprintf(f, "%s %d %d %d %d %d\n", wp->key, wp->x, wp->y, wp->w, wp->h, wp->max);
    if (fclose(f) != 0) { remove(tmp); return; }
    remove(wp->path);
    rename(tmp, wp->path);
}

/* name: the program's base name; key: the instance (port), may be NULL. */
static void winpos_open(winpos_t *wp, const char *name, const char *key, int test_mode) {
    const char *base = SDL_GetBasePath();
    memset(wp, 0, sizeof *wp);
    snprintf(wp->key, sizeof wp->key, "%s", (key && *key) ? key : "default");
    if (!base || test_mode) return;     /* tests: default window, file untouched */
    snprintf(wp->path, sizeof wp->path, "%s%s.window", base, name);
    winpos__load(wp);
    wp->enabled = 1;
}

/* Is the window's title strip on some display? Needs ~100x24 visible. */
static int winpos__visible(int x, int y, int w) {
    int n = 0, i, ok = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&n);
    if (!ids) return 1;                          /* can't tell: trust it */
    for (i = 0; i < n && !ok; i++) {
        SDL_Rect r;
        int l, rt;
        if (!SDL_GetDisplayUsableBounds(ids[i], &r)) continue;
        l  = x > r.x ? x : r.x;
        rt = (x + w) < (r.x + r.w) ? (x + w) : (r.x + r.w);
        if (rt - l >= 100 && y >= r.y - 8 && y + 24 <= r.y + r.h) ok = 1;
    }
    SDL_free(ids);
    return ok;
}

static void winpos__grab(winpos_t *wp);

static void winpos_apply(winpos_t *wp, SDL_Window *win) {
    wp->win = win;
    if (!win) return;
    SDL_SyncWindow(win);
    if (wp->have && winpos__visible(wp->x, wp->y, wp->w)) {
        SDL_SetWindowSize(win, wp->w, wp->h);
        SDL_SetWindowPosition(win, wp->x, wp->y);
        if (wp->max) SDL_MaximizeWindow(win);
        SDL_SyncWindow(win);
    } else {
        wp->have = 0;                            /* start fresh from the default */
        wp->max  = 0;
        winpos__grab(wp);                        /* default spot, in case of maximize */
    }
}

/* Read the window's geometry now (normal state only). */
static void winpos__grab(winpos_t *wp) {
    SDL_WindowFlags fl;
    int x, y, w, h;
    if (!wp->win) return;
    fl = SDL_GetWindowFlags(wp->win);
    if (fl & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) return;
    wp->max = (fl & SDL_WINDOW_MAXIMIZED) != 0;
    if (!wp->max && !(fl & SDL_WINDOW_FULLSCREEN) &&
        SDL_GetWindowPosition(wp->win, &x, &y) &&
        SDL_GetWindowSize(wp->win, &w, &h) && w > 0 && h > 0) {
        wp->x = x; wp->y = y; wp->w = w; wp->h = h;
    }
    if (wp->w > 0) wp->have = 1;
}

static void winpos_event(winpos_t *wp, const SDL_Event *ev) {
    if (!wp->enabled || !wp->win) return;
    switch (ev->type) {
    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
        if (ev->window.windowID == SDL_GetWindowID(wp->win))
            wp->due = SDL_GetTicks() + 500;
        break;
    default: break;
    }
}

static void winpos_tick(winpos_t *wp) {
    if (wp->due && SDL_GetTicks() >= wp->due) {
        wp->due = 0;
        winpos__grab(wp);
        winpos__save(wp);
    }
}

static void winpos_close(winpos_t *wp) {
    if (wp->due) { wp->due = 0; winpos__grab(wp); winpos__save(wp); }
    wp->win = NULL;
}

#endif
