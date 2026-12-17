/*
 * Linux: the stb image codecs in place of WIC (texture packs read PNG,
 * AM_TEX_DUMP writes it).
 */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "../../external/stb/stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../external/stb/stb_image_write.h"
