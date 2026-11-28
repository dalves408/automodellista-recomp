/* am_texdump.h -- AM_TEX_DUMP: save the game's textures as PNGs (am_texdump.c). */
#pragma once
#include <stdint.h>

int  am_texdump_on(void);
/* The pack hash: FNV-1a 64 of the level-0 texel bytes, then the palette's
 * 1,024 bytes when there is one (NULL otherwise). */
uint64_t am_texdump_hash(const uint8_t *texels, uint32_t len, const uint8_t *palette);
/* Queue one texture (decoded, 0xAARRGGBB rows) if this hash is new. */
/* image_hash: the texels alone (palettised textures; 0 otherwise), the key of
 * a pack image that follows the game's palette (am_texpack.c). */
void am_texdump_add(uint64_t hash, uint64_t image_hash, const uint32_t *argb, uint32_t w, uint32_t h,
                    uint32_t fmt, uint32_t levels, uint32_t frame);
void am_texdump_report(void);
