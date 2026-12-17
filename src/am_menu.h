/*
 * am_menu.h -- the settings menu's pages (VIDEO, CONTROLS, WHEEL): what they show,
 * and keys, mouse and pad on them. The same pages are the game's F1 menu
 * (am_overlay.c) and Config.exe's window (config_main.c); the host says
 * which and supplies the actions that differ.
 */
#ifndef AM_MENU_H
#define AM_MENU_H

#include <windows.h>
#include "am_config.h"

typedef struct {
    int in_game;                                  /* F1 menu: live settings, "back to game", "quit game" */
    void (*apply)(int opt, int index);            /* a setting changed (saved already) */
    void (*keys_changed)(const AmKeyMap *m);      /* the bindings changed (saved already) */
    void (*close)(void);                          /* "back to game" / "close" */
    void (*quit)(void);                           /* "quit game" (game) */
    void (*play)(void);                           /* "play" (Config.exe) */
    const char *(*music_now)(char *buf, size_t n); /* the song playing (game), NULL: none known */
    int (*wheel_now)(char *name, size_t n, double *steer); /* the wheel in use and its steering -1..1 (game); 0: none */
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
/* Waiting for a key to bind. */
int  am_menu_listening(void);

#endif
