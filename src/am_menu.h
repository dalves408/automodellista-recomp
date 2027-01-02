/*
 * am_menu.h -- the settings menu's pages (VIDEO, CONTROLS, WHEEL, in the game
 * WHEEL BUTTONS, TEXTURES, XBOX LIVE and REPORT): what they show,
 * and keys, mouse and pad on them. The same pages are the game's F1 menu
 * (am_overlay.c) and Config.exe's window (config_main.c); the host says
 * which and supplies the actions that differ.
 */
#ifndef AM_MENU_H
#define AM_MENU_H

#include <windows.h>
#include "am_config.h"
#include "am_wheelui.h"

/* The hi-res texture pack, for the TEXTURES page (am_texjob.c). */
enum { AM_TEX_CHECKING, AM_TEX_NONE, AM_TEX_OLDER, AM_TEX_CURRENT, AM_TEX_BUSY, AM_TEX_FAILED, AM_TEX_UNAVAILABLE };
typedef struct {
    int state;                                    /* AM_TEX_* */
    int permille;                                 /* AM_TEX_BUSY: 0..1000, -1: not known yet */
    char text[200];                               /* AM_TEX_BUSY: the step; AM_TEX_FAILED: why */
    char download[32];                            /* AM_TEX_NONE / OLDER: what pressing the button downloads */
    char revision[16];
    int next_start;                               /* AM_TEX_CURRENT: installed over another one while the game runs */
} AmTexInfo;

typedef struct {
    int in_game;                                 /* F1 menu: live settings, "back to game", "quit game" */
    void (*apply)(int opt, int index);            /* a setting changed (saved already) */
    void (*keys_changed)(const AmKeyMap *m);      /* the bindings changed (saved already) */
    void (*close)(void);                          /* "back to game" / "close" */
    void (*quit)(void);                           /* "quit game" (game) */
    void (*play)(void);                           /* "play" (Config.exe) */
    const char *(*music_now)(char *buf, size_t n); /* the song playing (game), NULL: none known */
    const AmWheelUi *(*wheel_ui)(void);           /* the racing wheel (game): the WHEEL BUTTONS page; gives NULL when it is off */
    int (*gyro_now)(double *deg, double *steer);  /* tilt steering's live test on the CONTROLS page (am_gyro_now); NULL: none */
    void (*tex_info)(AmTexInfo *t);               /* the TEXTURES page; NULL: no such page */
    int (*prompts)(int pad);                      /* AM_P_* (am_ui.h): the button symbols in use, or with pad a controller's; NULL: the game's own */
    int (*swapped)(void);                         /* bit 0: A and B trade places on what is in use, bit 1: X and Y */
    void (*touch_edit)(void);                     /* "edit touch controls" on the CONTROLS page (Android); NULL: no such button */
    void (*tex_go)(void);                         /* its button: download / update / stop */
    void (*insignia)(void);                       /* the XBOX LIVE page's button: opens Insignia setup; NULL: no such page */
    int insignia_done;                            /* a console identity is in use (game) */
    void (*report)(void);                         /* the REPORT page's button (Android); NULL: no such page */
} AmMenuHost;

void am_menu_init(const AmMenuHost *host);
/* Read the ini again (the menu opening). */
void am_menu_reload(void);
void am_menu_draw(HDC dc, int w, int h);

/* A key. vk is the key with its side (VK_LSHIFT, not VK_SHIFT). Returns 1
 * when the menu used it. */
int  am_menu_key(int vk);
/* Mouse: WM_MOUSEMOVE / WM_LBUTTONDOWN / WM_RBUTTONDOWN / WM_MOUSEWHEEL
 * (wheel: +1 up, -1 down), in the drawing's coordinates. Returns 1 when
 * something changed (repaint). */
int  am_menu_mouse(UINT msg, int x, int y, int wheel);
/* Pad buttons newly pressed (XINPUT bits: 1 up 2 down 4 left 8 right,
 * 0x1000 A, 0x2000 B; held: the held set for left/right repeat). */
void am_menu_pad(WORD pressed, WORD held);
/* The game, every 16 ms or so while the menu is up: follows the wheel. Returns 1 to repaint. */
int  am_menu_tick(void);
/* Waiting for a key, or for the wheel's input, to bind. */
int  am_menu_listening(void);

#endif
