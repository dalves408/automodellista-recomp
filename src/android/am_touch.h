/* On-screen controls (am_touch.c). */
#ifndef AM_TOUCH_H
#define AM_TOUCH_H
#include <SDL3/SDL.h>

/* How a piece looks: at rest, pressed; in the editor: removed, picked, both. */
enum { AM_TP_REST, AM_TP_PRESSED, AM_TP_OFF, AM_TP_PICKED, AM_TP_PICKED_OFF, AM_TP_LOOKS };
typedef struct { int id, look; float x, y, w, h; } AmTouchPiece;     /* window pixels */

/* A finger event, in the window's pixels. 1: the controls' (or it brought them up); 2: the gear was tapped. */
int am_touch_event(const SDL_Event *ev, int w, int h);
void am_touch_release(void);                                            /* every finger off (a menu opened) */
/* What to draw now, up to max pieces; 0 when they are hidden. */
int am_touch_pieces(AmTouchPiece *out, int max, int w, int h);
/* A piece's picture: size x size, premultiplied 0xAARRGGBB. */
void am_touch_picture(int id, int look, unsigned int *px, int size);
#define AM_TOUCH_IDS 20

/* ---- the player's own layout: [touch] in automodellista.ini ---- */

/* What can be moved, sized and removed; the d-pad is one. */
enum { AM_TI_STICK, AM_TI_DPAD, AM_TI_A, AM_TI_B, AM_TI_X, AM_TI_Y, AM_TI_LT, AM_TI_RT, AM_TI_BLACK, AM_TI_WHITE,
       AM_TI_BACK, AM_TI_START, AM_TI_GEAR, AM_TI_COUNT };
typedef struct {
    int item;                   /* AM_TI_*, -1: none picked, the rest is about all of them */
    int size;                   /* percent; 0: not all the same */
    int shown;
    int can_remove;             /* not the gear: it leads back here */
} AmTouchInfo;
/* The editor (am_overlay.c draws its panel): on, every control shows, the removed ones faint. */
void am_touch_edit(int on);
int am_touch_editing(void);
/* A finger event there. 1: something moved (draw again); 2: another control was picked, or none. */
int am_touch_edit_event(const SDL_Event *ev, int w, int h);
void am_touch_edit_info(AmTouchInfo *out);
void am_touch_edit_size(int dir);       /* the picked one, or all, a step larger or smaller */
void am_touch_edit_toggle(void);        /* remove the picked one, or put it back */
void am_touch_edit_reset(void);         /* the first layout */
/* Something to draw since the last call. */
int am_touch_edit_dirty(void);
#endif
