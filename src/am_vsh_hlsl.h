#ifndef AM_VSH_HLSL_H
#define AM_VSH_HLSL_H

#include <stddef.h>
#include <stdint.h>

/* The GPU has no clip distances: the near cut is the rasterizer's (am_vsh_hlsl.c). Set before the first program. */
extern int am_vsh_no_clip_distance;

/* Translate an NV2A vertex program (count instructions, the last FINAL) into
 * an HLSL vs_5_0 source with entry point "main" whose output is the D3D11
 * back end's pixel-shader input. mask: the inputs v0..v15 it reads, packed in
 * that order per vertex. Returns the length, or 0 if buf is too small. See
 * am_vsh_hlsl.c. */
size_t am_vsh_to_hlsl(const uint32_t (*prog)[4], uint32_t count, uint32_t mask, char *buf, size_t n);

/* The constants a program's position x, y, w and z each come from (one dp4
 * with a constant each; z -1 when not), or 0 if x, y and w are not made that
 * way. */
int am_vsh_pos_consts(const uint32_t (*prog)[4], uint32_t count, int idx[4]);

#endif
