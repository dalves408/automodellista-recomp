/*
 * am_icon.c -- see am_icon.h. The PNG is cmake/Linux.cmake's generated/am_icon_png.h; SDL decodes it (SDL 3.4's
 * PNG loader) and hands the desktop a 256 and a 64 pixel copy (Wayland's toplevel icon, X11's _NET_WM_ICON).
 */
#include <stdio.h>

#include "am_icon.h"
#include "am_icon_png.h"

void am_set_window_icon(SDL_Window *win)
{
#if SDL_VERSION_ATLEAST(3, 4, 0)
    SDL_Surface *png, *big, *small;
    if (!win) return;
    png = SDL_LoadPNG_IO(SDL_IOFromConstMem(s_am_icon_png, sizeof s_am_icon_png), true);
    if (!png) {
        fprintf(stderr, "[ICON] %s\n", SDL_GetError());
        return;
    }
    big = SDL_ScaleSurface(png, 256, 256, SDL_SCALEMODE_LINEAR);
    small = SDL_ScaleSurface(png, 64, 64, SDL_SCALEMODE_LINEAR);
    SDL_DestroySurface(png);
    if (big) {
        if (small) SDL_AddSurfaceAlternateImage(big, small);
        if (!SDL_SetWindowIcon(win, big)) fprintf(stderr, "[ICON] %s\n", SDL_GetError());
        SDL_DestroySurface(big);
    }
    if (small) SDL_DestroySurface(small);
#else
    (void)win;   /* an older SDL has no PNG loader: the desktop's menu entry gives the icon */
#endif
}
