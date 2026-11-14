/* cpmemu compat: the few SDL_mixer calls the FrontPanel library makes
 * (switch clicks, the optional fan loop), implemented on SDL3 audio
 * streams in fp_compat.c. */
#ifndef CPMEMU_COMPAT_SDL_MIXER_H
#define CPMEMU_COMPAT_SDL_MIXER_H
#include <SDL3/SDL.h>

typedef struct Mix_Chunk {
    SDL_AudioSpec spec;
    Uint8        *buf;
    Uint32        len;
} Mix_Chunk;

Mix_Chunk *Mix_LoadWAV(const char *file);
void       Mix_FreeChunk(Mix_Chunk *chunk);
/* channel is ignored (-1 = any); loops -1 = forever, 0 = once.
 * Returns the channel used, or -1. */
int        Mix_PlayChannel(int channel, Mix_Chunk *chunk, int loops);
void       Mix_HaltChannel(int channel);

/* cpmemu additions: open/close the audio side; --no-sound = never open. */
int        fpc_audio_open(void);
void       fpc_audio_close(void);
#endif
