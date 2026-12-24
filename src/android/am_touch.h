/* On-screen controls (am_touch.c). */
#ifndef AM_TOUCH_H
#define AM_TOUCH_H
#include <SDL3/SDL.h>

typedef struct { int id, pressed; float x, y, w, h; } AmTouchPiece;     /* window pixels */

/* A finger event, in the window's pixels. 1: the controls' (or it brought them up); 2: the gear was tapped. */
int am_touch_event(const SDL_Event *ev, int w, int h);
void am_touch_release(void);                                            /* every finger off (a menu opened) */
/* What to draw now, up to max pieces; 0 when they are hidden. */
int am_touch_pieces(AmTouchPiece *out, int max, int w, int h);
/* A piece's picture: size x size, premultiplied 0xAARRGGBB. */
void am_touch_picture(int id, int pressed, unsigned int *px, int size);
#define AM_TOUCH_IDS 16
#endif
