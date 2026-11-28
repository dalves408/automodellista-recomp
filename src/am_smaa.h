/* am_smaa.h - SMAA on the presented frame (am_smaa.c). */
#pragma once
#include <d3d11.h>

/* AM_AA: 0 off, 1 SMAA Ultra, 2 SMAA High. */
int am_smaa_mode(void);
/* Change it while the game runs (the F1 menu): from the next frame. */
void am_smaa_request_mode(int mode);

/* The anti-aliased copy of color (w x h), or NULL to present color as it is
 * (AA off, or the shaders still compiling). Leaves no render target bound;
 * the caller sets the rest of its state again. */
ID3D11ShaderResourceView *am_smaa_apply(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                        ID3D11ShaderResourceView *color, UINT w, UINT h);
