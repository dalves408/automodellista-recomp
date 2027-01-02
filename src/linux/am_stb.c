/*
 * The stb image codecs: borders (am_border.c; PNG, JPG), and on Linux and
 * Android, in place of WIC, texture packs (PNG) and AM_TEX_DUMP.
 */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "../../external/stb/stb_image.h"

#ifndef _WIN32
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../external/stb/stb_image_write.h"
#endif
