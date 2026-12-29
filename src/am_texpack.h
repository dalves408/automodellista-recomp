/* am_texpack.h -- hi-res texture packs (am_texpack.c). */
#pragma once
#include <stdint.h>
#include <d3d11.h>

/* Scan the pack folder once (the back end, when its device exists). */
void am_texpack_init(ID3D11Device *dev);
/* A pack was found and the "hi-res textures" setting is on. */
int  am_texpack_active(void);
void am_texpack_set_active(int on);
int  am_texpack_installed(void);
/* A pack was installed while the game runs (the settings menu): 1 when it is used from now on, 0 from the next start. */
int  am_texpack_reload(void);
/* Changes when am_texpack_reload took a pack in: textures made before are to be looked up again. */
int  am_texpack_version(void);

/* A texture the game uploaded: its exact hash (texels + palette), its
 * image-only hash (texels alone), size, and for a palettised one its 256
 * palette entries as uploaded (B, G, R, A bytes; NULL otherwise). Returns a
 * request id (>= 0) when the pack has a replacement, -1 when not. Loading
 * starts in the background. */
int  am_texpack_request(uint64_t full_hash, uint64_t image_hash, uint32_t w, uint32_t h,
                        const uint8_t *palette_bgra);
/* Each flip: a new frame's budget for making replacements into GPU textures. */
void am_texpack_frame(void);
/* The replacement once it is loaded (a new reference), else NULL. */
ID3D11ShaderResourceView *am_texpack_srv(int request);
void am_texpack_report(void);
