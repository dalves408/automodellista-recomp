/*
 * am_wheelui.h -- what the F1 menu's wheel pages (am_menu.c) ask of the wheel
 * code (am_wheel.c). Its own header: Config.exe has the menu without a wheel.
 */
#ifndef AM_WHEELUI_H
#define AM_WHEELUI_H

#include <stddef.h>

/* What an input of the wheel can be assigned to. */
enum {
    AM_WB_STEER, AM_WB_GAS, AM_WB_BRAKE, AM_WB_CLUTCH, AM_WB_UPSHIFT, AM_WB_DOWNSHIFT, AM_WB_EBRAKE,
    AM_WB_GEAR1, AM_WB_GEAR6 = AM_WB_GEAR1 + 5, AM_WB_REVERSE,
    AM_WB_REAR, AM_WB_VIEW, AM_WB_HAZARD, AM_WB_HORN, AM_WB_START,
    AM_WB_OK, AM_WB_BACK, AM_WB_UP, AM_WB_DOWN, AM_WB_LEFT, AM_WB_RIGHT,
    AM_WB_SHOWN,                                  /* the page has the ones above */
    AM_WB_X = AM_WB_SHOWN, AM_WB_LT, AM_WB_RT,    /* only from AM_WHEEL_BUTTONS */
    AM_WB_COUNT
};

enum { AM_WK_NONE, AM_WK_AXIS, AM_WK_BUTTON, AM_WK_HAT };
typedef struct {
    int kind[2], n[2];                            /* AM_WK_*, its number from 0 */
    int dir[2];                                   /* hat: 0 up, 1 right, 2 down, 3 left */
    int other[2];                                 /* 0 the wheel, 2.. another USB device, -1 one not connected */
    double value;                                 /* now: 0..1, the steering -1..1 */
} AmWheelBind;

/* Learning: nothing going on, waiting for an input, one moved (let go of it), assigned. */
enum { AM_WL_IDLE, AM_WL_WAIT, AM_WL_LET_GO, AM_WL_DONE };

typedef struct {
    int  (*now)(char *name, size_t n, double *steer);   /* the wheel in use; 0: none */
    void (*learn)(int what);                      /* wait for an input for AM_WB_*; -1 stops */
    int  (*poll)(int *moved_from);                /* AM_WL_*, often; moved_from: the action that had it, or -1 */
    int  (*get)(int what, AmWheelBind *out);      /* the inputs an action has; returns how many */
    void (*clear)(int what);
    void (*defaults)(void);
    int  (*device)(int dir, char *name, size_t n);   /* the wheel picked (dir: the next or last one); 0: automatic */
} AmWheelUi;

#endif
