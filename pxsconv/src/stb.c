/* stb.c - the stb_image / stb_image_write implementations (Sean
 * Barrett, public domain, https://github.com/nothings/stb). Kept in
 * their own file so the rest of pxsconv builds with full warnings. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
