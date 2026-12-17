/*
 * am_config.c -- see am_config.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_config.h"

/* ---- options ------------------------------------------------------------- */

static const char *const SCALE_INI[] = { "match", "1", "2", "3", "4" };
static const char *const SCALE_TXT[] = { "match display", "1x  640x480", "2x  1280x960", "3x  1920x1440",
                                         "4x  2560x1920" };
static const char *const ASPECT_INI[] = { "auto", "4:3", "16:10", "16:9", "21:9" };
static const char *const ASPECT_TXT[] = { "auto  desktop", "4:3  original", "16:10", "16:9", "21:9" };
static const char *const HUD_INI[] = { "1", "0" };
static const char *const HUD_TXT[] = { "screen edges", "centered" };
static const char *const AA_INI[] = { "off", "smaa_high", "smaa" };
static const char *const AA_TXT[] = { "off", "SMAA high", "SMAA ultra" };
static const char *const ANISO_INI[] = { "0", "2", "4", "8", "16" };
static const char *const ANISO_TXT[] = { "off", "2x", "4x", "8x", "16x" };
static const char *const ON1_INI[] = { "1", "0" };
static const char *const ONOFF_TXT[] = { "on", "off" };
static const char *const FILTER_INI[] = { "linear", "nearest" };
static const char *const FILTER_TXT[] = { "smooth", "sharp pixels" };
static const char *const LANG_INI[] = { "en", "es", "fr", "de", "it", "ja", "pt" };
static const char *const LANG_TXT[] = { "English", "Espa\xC3\xB1ol", "Fran\xC3\xA7" "ais", "Deutsch", "Italiano",
                                        "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", "Portugu\xC3\xAAs" };   /* UTF-8 */
static const int LANG_XC[] = { 1, 5, 4, 3, 6, 2, 5 };   /* the Xbox dashboard's numbers (Portuguese: Spanish) */
static const char *const FS_INI[] = { "0", "1" };
static const char *const FS_TXT[] = { "window", "fullscreen" };

const AmOption am_options[OPT_COUNT] = {
    { "AM_RENDER_SCALE", "render scale", 5, 0, SCALE_INI, SCALE_TXT, AM_LIVE,
      "Match display picks the multiple of the Xbox's 640x480 that suits your screen. Higher is sharper; costs GPU only." },
    { "AM_ASPECT", "screen shape", 5, 0, ASPECT_INI, ASPECT_TXT, AM_LIVE,
      "Auto matches your desktop. Widescreen shows more track at the sides (Hor+); 4:3 is the original." },
    { "AM_HUD", "race display", 2, 0, HUD_INI, HUD_TXT, AM_LIVE,
      "Where a wide screen puts position, times, laps and the course map." },
    { "AM_AA", "anti-aliasing", 3, 0, AA_INI, AA_TXT, AM_LIVE,
      "SMAA smooths jagged edges on cars, road lines and poles. Ultra catches the most." },
    { "AM_ANISO", "texture filtering", 5, 0, ANISO_INI, ANISO_TXT, AM_LIVE,
      "Anisotropic filtering: a sharper road and walls at a slant." },
    { "AM_TEX_PACK", "hi-res textures", 2, 0, ON1_INI, ONOFF_TXT, AM_LIVE,
      "Uses the texture pack in the textures folder next to the game, if there is one." },
    { "AM_PRESENT_FILTER", "picture scaling", 2, 0, FILTER_INI, FILTER_TXT, AM_LIVE,
      "How the picture is fitted to the screen: smooth, or sharp square pixels." },
    { "AM_FULLSCREEN", "display", 2, 1, FS_INI, FS_TXT, AM_LIVE,
      "Borderless fullscreen on the monitor the window is on. Alt+Enter or F11 also switch." },
    { "AM_VSYNC", "vsync", 2, 0, ON1_INI, ONOFF_TXT, AM_LIVE,
      "Shows each frame on the monitor's refresh: no tearing. Off shows frames as they are ready." },
    { "AM_LANGUAGE", "language", AM_LANG_COUNT, 0, LANG_INI, LANG_TXT, AM_NEXT_START,
      "The game's text: messages, help and Xbox Live screens. The menus' picture labels stay English." },
    { "AM_UNLOCK_ALL", "unlock everything", 2, 1, ON1_INI, ONOFF_TXT, AM_LIVE,
      "Every course and car, the secret ones too, and every tuning level. Your save's own progress is kept." },
    { "AM_KEYBOARD", "keyboard play", 2, 0, ON1_INI, ONOFF_TXT, AM_LIVE,
      "Drive with the keys below. A controller works alongside it either way." },
};

void am_language_env(int index)
{
    char n[8];
    if (index < 0 || index >= AM_LANG_COUNT) index = AM_LANG_EN;
    snprintf(n, sizeof n, "%d", LANG_XC[index]);
    _putenv_s("AM_LANGUAGE", LANG_INI[index]);
    _putenv_s("RECOMP_XC_LANGUAGE", n);
}

int am_language(void)
{
    const char *e = getenv("AM_LANGUAGE");
    int i;
    for (i = 0; e && i < AM_LANG_COUNT; i++)
        if (!_stricmp(e, LANG_INI[i])) return i;
    return AM_LANG_EN;
}

const char *am_ini_path(void)
{
    static char path[MAX_PATH];
    if (!path[0]) {
        char *slash;
        DWORD n = GetModuleFileNameA(NULL, path, sizeof path);
        if (!n || n >= sizeof path) { strcpy(path, "automodellista.ini"); return path; }
        slash = strrchr(path, '\\');
        if (slash) strcpy(slash + 1, "automodellista.ini");
    }
    return path;
}

static int index_of(const AmOption *o, const char *v)
{
    int i;
    for (i = 0; i < o->n; i++)
        if (!_stricmp(o->ini[i], v)) return i;
    return -1;
}

int am_opt_get(int opt, int use_env)
{
    const AmOption *o;
    char v[64];
    int i;
    if (opt < 0 || opt >= OPT_COUNT) return 0;
    o = &am_options[opt];
    GetPrivateProfileStringA("settings", o->key, "", v, sizeof v, am_ini_path());
    if (v[0] && (i = index_of(o, v)) >= 0) return i;
    if (use_env) {
        const char *e = getenv(o->key);
        if (e && *e && (i = index_of(o, e)) >= 0) return i;
    }
    return o->def;
}

int am_opt_set(int opt, int index)
{
    const AmOption *o;
    if (opt < 0 || opt >= OPT_COUNT) return 0;
    o = &am_options[opt];
    if (index < 0 || index >= o->n) return 0;
    return WritePrivateProfileStringA("settings", o->key, o->ini[index], am_ini_path()) != 0;
}

/* ---- key names ------------------------------------------------------------ */

static const struct { int vk; const char *name; } KEYS[] = {
    { VK_SPACE, "Space" }, { VK_RETURN, "Enter" }, { VK_BACK, "Backspace" }, { VK_TAB, "Tab" },
    { VK_LSHIFT, "Left Shift" }, { VK_RSHIFT, "Right Shift" },
    { VK_LCONTROL, "Left Ctrl" }, { VK_RCONTROL, "Right Ctrl" },
    { VK_LMENU, "Left Alt" }, { VK_RMENU, "Right Alt" },
    { VK_UP, "Up" }, { VK_DOWN, "Down" }, { VK_LEFT, "Left" }, { VK_RIGHT, "Right" },
    { VK_INSERT, "Insert" }, { VK_HOME, "Home" }, { VK_END, "End" },
    { VK_PRIOR, "Page Up" }, { VK_NEXT, "Page Down" }, { VK_CAPITAL, "Caps Lock" },
    { VK_NUMPAD0, "Num 0" }, { VK_NUMPAD1, "Num 1" }, { VK_NUMPAD2, "Num 2" }, { VK_NUMPAD3, "Num 3" },
    { VK_NUMPAD4, "Num 4" }, { VK_NUMPAD5, "Num 5" }, { VK_NUMPAD6, "Num 6" }, { VK_NUMPAD7, "Num 7" },
    { VK_NUMPAD8, "Num 8" }, { VK_NUMPAD9, "Num 9" },
    { VK_MULTIPLY, "Num *" }, { VK_ADD, "Num +" }, { VK_SUBTRACT, "Num -" }, { VK_DECIMAL, "Num ." },
    { VK_DIVIDE, "Num /" },
    { VK_F2, "F2" }, { VK_F3, "F3" }, { VK_F4, "F4" }, { VK_F5, "F5" }, { VK_F6, "F6" },
    { VK_F7, "F7" }, { VK_F8, "F8" }, { VK_F9, "F9" }, { VK_F10, "F10" }, { VK_F12, "F12" },
    { VK_OEM_1, ";" }, { VK_OEM_PLUS, "=" }, { VK_OEM_COMMA, "," }, { VK_OEM_MINUS, "-" },
    { VK_OEM_PERIOD, "." }, { VK_OEM_2, "/" }, { VK_OEM_3, "`" }, { VK_OEM_4, "[" },
    { VK_OEM_5, "\\" }, { VK_OEM_6, "]" }, { VK_OEM_7, "'" },
};

const char *am_key_name(int vk)
{
    static char letter[2][2];
    size_t i;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        char *s = letter[vk & 1];               /* two buffers: a caller may hold one */
        s[0] = (char)vk; s[1] = 0;
        return s;
    }
    for (i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++)
        if (KEYS[i].vk == vk) return KEYS[i].name;
    return NULL;
}

int am_key_from_name(const char *name)
{
    size_t i;
    while (*name == ' ') name++;
    if (!name[0]) return 0;
    if (!name[1]) {
        char c = name[0];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
    }
    for (i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++)
        if (!_stricmp(KEYS[i].name, name)) return KEYS[i].vk;
    return 0;
}

/* ---- the actions ---------------------------------------------------------- */

/* The game's button config, type A (Options > controller): accelerator A,
 * brake X, emergency brake B, hazard lights Y, rear view black, change view
 * white, up shift R, down shift L, horn BACK; steering on the left stick or
 * the d-pad, which also moves through menus; START pauses. target_vk is the
 * key the toolkit's keyboard map (keyboard.c) gives that control: a bound
 * key presses it. */
const AmAction am_actions[] = {
    { "accelerator",     "accelerator",     "A",     AM_SEC_DRIVING, 'Z',        { "W", "Z" } },
    { "brake",           "brake",           "X",     AM_SEC_DRIVING, 'C',        { "S", "C" } },
    { "emergency_brake", "emergency brake", "B",     AM_SEC_DRIVING, 'X',        { "Space", "X" } },
    { "steer_left",      "steer left",      "LS<",   AM_SEC_DRIVING, 'A',        { "A", NULL } },
    { "steer_right",     "steer right",     "LS>",   AM_SEC_DRIVING, 'D',        { "D", NULL } },
    { "up_shift",        "up shift",        "R",     AM_SEC_DRIVING, '3',        { "E", "3" } },
    { "down_shift",      "down shift",      "L",     AM_SEC_DRIVING, '1',        { "Q", "1" } },
    { "rear_view",       "rear view",       "BLK",   AM_SEC_CAR,     'E',        { "R", NULL } },
    { "change_view",     "change view",     "WHT",   AM_SEC_CAR,     'Q',        { "F", NULL } },
    { "hazard_lights",   "hazard lights",   "Y",     AM_SEC_CAR,     'V',        { "H", "V" } },
    { "horn",            "horn",            "BACK",  AM_SEC_CAR,     VK_BACK,    { "G", "Backspace" } },
    { "start",           "start / pause",   "START", AM_SEC_CAR,     VK_RETURN,  { "Enter", "P" } },
    { "dpad_up",         "menu up",         "D^",    AM_SEC_MENUS,   VK_UP,      { "Up", NULL } },
    { "dpad_down",       "menu down",       "Dv",    AM_SEC_MENUS,   VK_DOWN,    { "Down", NULL } },
    { "dpad_left",       "menu left, steer", "D<",   AM_SEC_MENUS,   VK_LEFT,    { "Left", NULL } },
    { "dpad_right",      "menu right, steer","D>",   AM_SEC_MENUS,   VK_RIGHT,   { "Right", NULL } },
};
const int am_action_count = (int)(sizeof am_actions / sizeof am_actions[0]);

void am_keys_defaults(AmKeyMap *m)
{
    int a, s;
    memset(m, 0, sizeof *m);
    for (a = 0; a < am_action_count; a++)
        for (s = 0; s < AM_KEY_SLOTS; s++)
            if (am_actions[a].def[s])
                m->vk[a][s] = (unsigned char)am_key_from_name(am_actions[a].def[s]);
}

void am_keys_load(AmKeyMap *m)
{
    int a;
    am_keys_defaults(m);
    for (a = 0; a < am_action_count; a++) {
        char v[128], *p, *tok;
        int s = 0;
        GetPrivateProfileStringA("keyboard", am_actions[a].ini, "\x01", v, sizeof v, am_ini_path());
        if (v[0] == 1) continue;                   /* no line: the defaults */
        m->vk[a][0] = m->vk[a][1] = 0;
        for (p = v; (tok = strtok(p, ",")) != NULL && s < AM_KEY_SLOTS; p = NULL) {
            int vk;
            char *end = tok + strlen(tok);
            while (end > tok && end[-1] == ' ') *--end = 0;
            vk = am_key_from_name(tok);
            if (vk) m->vk[a][s++] = (unsigned char)vk;
        }
    }
}

int am_keys_save(const AmKeyMap *m)
{
    int a, ok = 1;
    for (a = 0; a < am_action_count; a++) {
        char v[128];
        const char *k0 = m->vk[a][0] ? am_key_name(m->vk[a][0]) : NULL;
        const char *k1 = m->vk[a][1] ? am_key_name(m->vk[a][1]) : NULL;
        snprintf(v, sizeof v, "%s%s%s", k0 ? k0 : "", k0 && k1 ? ", " : "", k1 ? k1 : "");
        if (!WritePrivateProfileStringA("keyboard", am_actions[a].ini, v, am_ini_path()))
            ok = 0;
    }
    return ok;
}

int am_keys_bind(AmKeyMap *m, int action, int slot, int vk)
{
    int a, s, from = -1;
    if (action < 0 || action >= am_action_count || slot < 0 || slot >= AM_KEY_SLOTS) return -1;
    for (a = 0; a < am_action_count; a++)
        for (s = 0; s < AM_KEY_SLOTS; s++)
            if (m->vk[a][s] == vk && !(a == action && s == slot)) {
                m->vk[a][s] = 0;
                from = a;
            }
    m->vk[action][slot] = (unsigned char)vk;
    return from;
}

void am_keys_clear(AmKeyMap *m, int action, int slot)
{
    if (action >= 0 && action < am_action_count && slot >= 0 && slot < AM_KEY_SLOTS)
        m->vk[action][slot] = 0;
}
