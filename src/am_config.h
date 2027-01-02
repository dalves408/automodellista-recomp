/*
 * am_config.h -- the settings the F1 menu and Config.exe change, and the
 * keyboard bindings, both kept in automodellista.ini next to the exe:
 *   [settings]   AM_RENDER_SCALE=3 ...  (read at start like any setting)
 *   [keyboard]   accelerator=W, Z ...   (one line per Xbox control)
 * (and [wheel VID:PID], a racing wheel's assignments: am_wheel.c)
 * No toolkit code: Config.exe links this alone.
 */
#ifndef AM_CONFIG_H
#define AM_CONFIG_H

#include <windows.h>

/* ---- picture and menu settings ---------------------------------------- */

enum {
    OPT_SCALE, OPT_ASPECT, OPT_BORDER, OPT_HUD, OPT_AA, OPT_ANISO, OPT_TEXPACK, OPT_FILTER, OPT_FS, OPT_VSYNC,
    OPT_LANGUAGE, OPT_UNLOCK, OPT_HANDLING, OPT_AUTOSAVE,
    OPT_VIDEO_COUNT,
    OPT_KEYBOARD = OPT_VIDEO_COUNT,   /* on the CONTROLS page */
    OPT_TRIGGERS,
    OPT_SWAP,
    OPT_PROMPTS,
    OPT_GYRO, OPT_GYRO_SENS, OPT_GYRO_DEAD,
    OPT_WHEEL,                        /* the WHEEL page, to OPT_COUNT-1 (am_wheel.c reads them) */
    OPT_WHEEL_LOCK, OPT_WHEEL_RANGE, OPT_WHEEL_FFB, OPT_WHEEL_GAME_DZ, OPT_WHEEL_DEADZONE, OPT_WHEEL_CURVE,
    OPT_WHEEL_PULSE, OPT_WHEEL_PEDALS, OPT_WHEEL_FORCES, OPT_WHEEL_SHAKE, OPT_WHEEL_ENGINE, OPT_WHEEL_CLUTCH, OPT_WHEEL_TYPE,
    OPT_COUNT
};

/* When a change takes effect. */
enum { AM_LIVE, AM_NEXT_START };

typedef struct {
    const char *key;                  /* the [settings] name, also the environment variable */
    const char *label;
    int n, def;                       /* values, default index */
    const char *const *ini;           /* each value as written */
    const char *const *text;          /* each value as shown */
    int when;                         /* AM_LIVE / AM_NEXT_START */
    const char *help;                 /* the info box line */
} AmOption;

extern AmOption am_options[OPT_COUNT];   /* only OPT_BORDER's values change (am_borders_scan) */

/* The borders folder next to the exe: pictures for the black spaces beside
 * the game's picture. Each NAME.png or NAME.jpg is a value of OPT_BORDER;
 * NAME_21x9.png is NAME for screens of that shape; a name that starts with
 * "_" or "." is left out. scan: lists them again (the menu, as it opens).
 * file: the picture of a border that suits a screen of this shape, or 0. */
#define AM_BORDER_NAME 64
void am_borders_scan(void);
int  am_border_file(const char *name, float shape, char *path, size_t n);

/* The ini next to this exe (automodellista.ini). */
const char *am_ini_path(void);

/* The value index for an option: the ini's [settings] line, else (in the
 * game, use_env) the environment, else the default. */
int  am_opt_get(int opt, int use_env);
/* Write it to the ini. Returns 0 when the ini could not be written. */
int  am_opt_set(int opt, int index);
/* OPT_GYRO_SENS: the tilt for full lock, degrees. */
extern const int am_gyro_full[10];

/* ---- language -------------------------------------------------------------
 * The game holds its text in six languages (the European and Japanese
 * releases' translations); it reads the console's language setting, which the
 * toolkit answers from RECOMP_XC_LANGUAGE. The option's index: */
/* Portuguese (Brazil) the game never had: it runs in Spanish with our text (am_lang_game.c). */
enum { AM_LANG_EN, AM_LANG_ES, AM_LANG_FR, AM_LANG_DE, AM_LANG_IT, AM_LANG_JA, AM_LANG_PT, AM_LANG_COUNT };
/* Set AM_LANGUAGE and RECOMP_XC_LANGUAGE for this language (start, or a change in the menu). */
void am_language_env(int index);
/* The language now (AM_LANGUAGE), as the index above. */
int  am_language(void);

/* ---- keyboard bindings -------------------------------------------------- */

#define AM_KEY_SLOTS 2

enum { AM_SEC_DRIVING, AM_SEC_CAR, AM_SEC_MENUS };

/* One row of the CONTROLS page: an Xbox control and what the game does with
 * it (the game's own button config, type A). */
typedef struct {
    const char *ini;                  /* the [keyboard] name */
    const char *label;                /* what it does in the game */
    const char *button;               /* the Xbox control, for the glyph */
    int section;
    int target_vk;                    /* the toolkit's key for that control (keyboard.c's map) */
    const char *def[AM_KEY_SLOTS];    /* default keys, by name */
} AmAction;

extern const AmAction am_actions[];
extern const int am_action_count;

typedef struct { unsigned char vk[64][AM_KEY_SLOTS]; } AmKeyMap;   /* 0: empty */

void am_keys_defaults(AmKeyMap *m);
void am_keys_load(AmKeyMap *m);           /* defaults, then the ini's [keyboard] */
int  am_keys_save(const AmKeyMap *m);
/* Put vk in (action, slot). A key is in one place only: if it was bound
 * elsewhere it moves; returns the action it came from, or -1. */
int  am_keys_bind(AmKeyMap *m, int action, int slot, int vk);
void am_keys_clear(AmKeyMap *m, int action, int slot);

/* Key names: "W", "Space", "Left Shift", "Num 4"... NULL for a key that
 * cannot be bound (Esc, F1, F11, Delete, Windows keys). */
const char *am_key_name(int vk);
int  am_key_from_name(const char *name);

#endif
