/*
 * am_border.h -- pictures in the black spaces beside the game's picture
 * (AM_BORDER; the borders folder, tools/borders/README.txt).
 */
#ifndef AM_BORDER_H
#define AM_BORDER_H

#include <d3d11.h>

typedef struct {
    ID3D11ShaderResourceView *srv;
    float x, y, w, h;                 /* where it goes in the window, pixels */
    int over;                         /* drawn over the game's picture, not before it */
} AmBorderStrip;

/* The border by name, as in the menu; NULL, "" or "off": black. Any thread. */
void am_border_set(const char *name);

/* The render thread, each frame: the strips to draw for a W x H window whose
 * middle x, y, w, h is the game's picture. mid: how wide a movie is in that
 * picture, 0 when it fills it; movie: one is on screen now, so the picture's
 * own black sides are filled too. Returns how many, 0 to AM_BORDER_STRIPS. */
#define AM_BORDER_STRIPS 4
int am_border_strips(ID3D11Device *dev, int W, int H, float x, float y, float w, float h, float mid, int movie,
                     AmBorderStrip out[AM_BORDER_STRIPS]);

#endif
