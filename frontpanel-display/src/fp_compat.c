/*
 * fp_compat.c - the SDL_image and SDL_mixer calls the FrontPanel library
 * makes, implemented on SDL3 + stb_image so frontpanel-display needs no
 * SDL3_image / SDL3_mixer.
 *
 *   IMG_Load        -> stb_image (JPEG / PNG), returned as an RGBA32 surface
 *   Mix_LoadWAV     -> SDL_LoadWAV (always loads, even with sound off, so the
 *                      library's "could not load" checks stay quiet)
 *   Mix_PlayChannel -> one SDL3 audio stream per channel slot, bound to the
 *                      default playback device; loops = -1 refills the
 *                      stream from its get-callback
 *   Mix_HaltChannel / Mix_FreeChunk
 *
 * Part of cpmemu's frontpanel-display. Public domain, like the rest of the
 * cpmemu-authored code; the FrontPanel library itself keeps its own notice.
 */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_WARNINGS
#include "stb_image.h"

#include "compat/SDL_image.h"
#include "compat/SDL_mixer.h"

/* ------------------------------------------------------------- images */

SDL_Surface *IMG_Load(const char *file)
{
    int w, h, n;
    unsigned char *px = stbi_load(file, &w, &h, &n, 4);
    if (!px) {
        SDL_SetError("IMG_Load: %s: %s", file, stbi_failure_reason());
        return NULL;
    }
    /* Wrap the stb buffer, then copy so the surface owns its pixels and
     * the library can free it with SDL_DestroySurface. */
    SDL_Surface *wrap = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, px, w * 4);
    SDL_Surface *out = wrap ? SDL_DuplicateSurface(wrap) : NULL;
    SDL_DestroySurface(wrap);
    stbi_image_free(px);
    return out;
}

/* -------------------------------------------------------------- sound */

#define FPC_CHANNELS 8

typedef struct {
    SDL_AudioStream *stream;
    Mix_Chunk       *chunk;
    int              loop;
} fpc_channel_t;

static fpc_channel_t g_ch[FPC_CHANNELS];
static int           g_audio_open = 0;

int fpc_audio_open(void)
{
    if (g_audio_open) return 1;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "frontpanel-display: no audio (%s); switch sounds off\n",
                SDL_GetError());
        return 0;
    }
    g_audio_open = 1;
    return 1;
}

void fpc_audio_close(void)
{
    for (int i = 0; i < FPC_CHANNELS; i++) Mix_HaltChannel(i);
    if (g_audio_open) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    g_audio_open = 0;
}

Mix_Chunk *Mix_LoadWAV(const char *file)
{
    Mix_Chunk *c = (Mix_Chunk *)SDL_calloc(1, sizeof *c);
    if (!c) return NULL;
    if (!SDL_LoadWAV(file, &c->spec, &c->buf, &c->len)) {
        SDL_free(c);
        return NULL;
    }
    return c;
}

void Mix_FreeChunk(Mix_Chunk *chunk)
{
    if (!chunk) return;
    for (int i = 0; i < FPC_CHANNELS; i++)
        if (g_ch[i].chunk == chunk) Mix_HaltChannel(i);
    SDL_free(chunk->buf);
    SDL_free(chunk);
}

/* Looping channels: top the stream up whenever SDL asks for more. */
static void SDLCALL loop_refill(void *ud, SDL_AudioStream *s, int additional, int total)
{
    (void)total;
    fpc_channel_t *ch = (fpc_channel_t *)ud;
    while (additional > 0 && ch->chunk && ch->chunk->len) {
        SDL_PutAudioStreamData(s, ch->chunk->buf, (int)ch->chunk->len);
        additional -= (int)ch->chunk->len;
    }
}

int Mix_PlayChannel(int channel, Mix_Chunk *chunk, int loops)
{
    (void)channel;
    if (!g_audio_open || !chunk) return -1;

    /* Pick a free slot: never used, or a one-shot that has finished. */
    int slot = -1;
    for (int i = 0; i < FPC_CHANNELS && slot < 0; i++) {
        fpc_channel_t *ch = &g_ch[i];
        if (!ch->stream) slot = i;
        else if (!ch->loop && SDL_GetAudioStreamQueued(ch->stream) == 0) {
            Mix_HaltChannel(i);
            slot = i;
        }
    }
    if (slot < 0) return -1;            /* all busy: drop the click */

    fpc_channel_t *ch = &g_ch[slot];
    ch->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                           &chunk->spec, NULL, NULL);
    if (!ch->stream) return -1;
    ch->chunk = chunk;
    ch->loop  = (loops < 0);
    if (ch->loop) SDL_SetAudioStreamGetCallback(ch->stream, loop_refill, ch);
    SDL_PutAudioStreamData(ch->stream, chunk->buf, (int)chunk->len);
    SDL_ResumeAudioStreamDevice(ch->stream);
    return slot;
}

void Mix_HaltChannel(int channel)
{
    if (channel < 0 || channel >= FPC_CHANNELS) return;
    fpc_channel_t *ch = &g_ch[channel];
    if (ch->stream) SDL_DestroyAudioStream(ch->stream);
    ch->stream = NULL;
    ch->chunk  = NULL;
    ch->loop   = 0;
}
