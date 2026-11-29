/*
 * am_lang.h -- the menus' own text (F1, Config.exe, the Esc box) in the
 * language picked in the menu: English, Spanish, French, German, Italian,
 * Japanese (am_config.h's AM_LANG_* order). The game's text follows the
 * console language setting instead (RECOMP_XC_LANGUAGE), from the next start.
 */
#ifndef AM_LANG_H
#define AM_LANG_H

/* The menus' language from now on (AM_LANG_*). */
void am_tr_set(int lang);
int  am_tr_lang(void);
/* The text in that language, as UTF-8; the English when there is none. */
const char *am_tr(const char *en);
#define T(s) am_tr(s)

#endif
