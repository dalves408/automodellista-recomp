/*
 * am_lang.c -- the F1 menu's, Config.exe's and the Esc box's text in the
 * language picked in the menu (am_lang.h). The table is am_lang_table.h,
 * made by tools/lang/make_lang_table.py.
 */
#include <stddef.h>
#include <string.h>

#include "am_lang.h"

typedef struct {
    const char *en;
    const char *tr[6];                  /* Spanish, French, German, Italian, Japanese, Portuguese */
} Row;

static const Row k_rows[] = {
#include "am_lang_table.h"
};

static volatile int s_lang;             /* am_config.h's AM_LANG_* */

void am_tr_set(int lang)
{
    s_lang = (lang >= 0 && lang <= 6) ? lang : 0;
}

int am_tr_lang(void) { return s_lang; }

const char *am_tr(const char *en)
{
    size_t i;
    int l = s_lang;
    if (!en || l <= 0) return en;
    for (i = 0; i < sizeof k_rows / sizeof k_rows[0]; i++)
        if (!strcmp(k_rows[i].en, en))
            return k_rows[i].tr[l - 1] ? k_rows[i].tr[l - 1] : en;
    return en;
}
