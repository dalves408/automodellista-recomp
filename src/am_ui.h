/*
 * am_ui.h -- GDI drawing in Auto Modellista's own menu style, shared by the
 * in-game F1/Esc menus (am_overlay.c) and Config.exe (config_main.c).
 *
 * From the game's options screens: a purple frame round a white "CRT" panel
 * with faint scan lines and the red ring emblem; capsule-shaped lavender
 * rows, the value in a darker inset; the selected row navy with a dashed
 * gold edge, green arrows, and the gold hose couplings running out to the
 * frame; title tags in navy with a gold rim ("button config." + "options");
 * the navy info box of typewriter text at the bottom; "ok: (A)  back: (B)".
 * From the manual and the strategy guide: the checkered-flag strip, the
 * condensed indigo headings with red bullets.
 */
#ifndef AM_UI_H
#define AM_UI_H

#include <windows.h>

typedef struct {
    float s;                                  /* 1.0 at a 960x640 layout */
    HFONT title, tag, row, small, head, info, key;
} AmFonts;

void am_fonts_make(AmFonts *f, float scale);
void am_fonts_free(AmFonts *f);
int  am_px(const AmFonts *f, int v);

/* The whole backdrop: frame, panel, scan lines, emblem, checkered strip.
 * *screen gets the white panel's rectangle. */
void am_ui_backdrop(HDC dc, const AmFonts *f, const RECT *r, RECT *screen);
/* The same; emblem 0 leaves out the ring and the ghosted "a" (a page of text over them). */
void am_ui_backdrop_ex(HDC dc, const AmFonts *f, const RECT *r, RECT *screen, int emblem);

/* A navy title tag with a gold rim; big = the page title. Returns its width. */
/* How wide that is; and for a row of many, how much to take off each one's sides from here on (0: nothing). */
int  am_ui_tag_width(HDC dc, const AmFonts *f, const char *text, int big);
void am_ui_tags_tight(const AmFonts *f, int px);
int  am_ui_tag(HDC dc, const AmFonts *f, int x, int y, const char *text, int big, int active, int hover, RECT *out);

/* A setting: label, then the value in an inset with arrows. Selected rows
 * get the dashed gold edge and the hose couplings out to rail_l..rail_r
 * (0, 0: none). */
void am_ui_row(HDC dc, const AmFonts *f, const RECT *row, const char *label, const char *value,
               int selected, int hover, int rail_l, int rail_r, RECT *prev, RECT *next);
void am_ui_button(HDC dc, const AmFonts *f, const RECT *r, const char *text, int selected, int hover,
                  int rail_l, int rail_r);
/* A button that cannot be pressed yet: greyed. */
void am_ui_button_off(HDC dc, const AmFonts *f, const RECT *r, const char *text);
/* The navy capsule an edit box sits in (gold edge while it has the focus). */
void am_ui_inset(HDC dc, const AmFonts *f, const RECT *r, int focused);
/* The guide's heading: red bullet, condensed indigo capitals, a rule. */
void am_ui_section(HDC dc, const AmFonts *f, const RECT *r, const char *text);
/* The game's info box. */
void am_ui_infobox(HDC dc, const AmFonts *f, const RECT *r, const char *text, int warn);
/* "ok: (A)  back: (B)" ending at x_right. */
/* Button symbols: whose, and which. am_ui_prompt fills r with one; key: the key's name, for AM_P_KEYS;
 * for AM_P_WHEEL the input's: a button's number, a d-pad's direction, a pedal. */
enum { AM_P_ORIGINAL, AM_P_XBOX, AM_P_PS3, AM_P_PS4, AM_P_PS5, AM_P_SWITCH, AM_P_GAMECUBE, AM_P_RETRO, AM_P_KEYS, AM_P_WHEEL };
enum { AM_PB_NONE, AM_PB_A, AM_PB_B, AM_PB_X, AM_PB_Y, AM_PB_L, AM_PB_R, AM_PB_WHITE, AM_PB_BLACK, AM_PB_START, AM_PB_BACK };
void am_ui_prompt(HDC dc, const RECT *r, int set, int button, const char *key);
/* Whose symbols am_ui_legend and am_ui_glyph draw from here on (AM_P_ORIGINAL at first). */
/* swap: bit 0 A shows as B and B as A, bit 1 X and Y. */
void am_ui_prompts(int set, int swap);
/* AM_P_WHEEL: the wheel's inputs for "ok" and "back", "" none (the keys then). */
void am_ui_wheel(const char *ok, const char *back);
int  am_ui_swapped(int button, int swap);      /* the AM_PB_* to press for this one */
/* The least room am_ui_legend takes. */
int  am_ui_legend_width(HDC dc, const AmFonts *f, const char *ok, const char *back);
void am_ui_legend(HDC dc, const AmFonts *f, int x_left, int x_right, int y, const char *ok, const char *back);
/* An Xbox control's glyph ("A", "B", "X", "Y", "BLK", "WHT", "L", "R",
 * "BACK", "START", "LS<", "LS>", "D^", "Dv", "D<", "D>") in a box of height h. */
void am_ui_glyph(HDC dc, const AmFonts *f, int x, int cy, int h, const char *button);
/* A key slot on the CONTROLS page. */
void am_ui_keyslot(HDC dc, const AmFonts *f, const RECT *r, const char *name, int selected, const char *listening,
                   int hover);
void am_ui_text(HDC dc, HFONT font, COLORREF c, const RECT *r, const char *s, UINT fmt);

#define AM_C_WHITE   RGB(255, 255, 255)
#define AM_C_NAVY    RGB(12, 18, 70)
#define AM_C_INDIGO  RGB(58, 44, 140)
#define AM_C_GOLD    RGB(246, 182, 30)
#define AM_C_RED     RGB(214, 40, 40)
#define AM_C_HINT    RGB(70, 76, 120)

#endif
