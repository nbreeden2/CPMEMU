/* cpmemu compat: the one SDL_image call the FrontPanel library makes,
 * implemented with stb_image in fp_compat.c. */
#ifndef CPMEMU_COMPAT_SDL_IMAGE_H
#define CPMEMU_COMPAT_SDL_IMAGE_H
#include <SDL3/SDL.h>
SDL_Surface *IMG_Load(const char *file);
#endif
