/*
 * am_config.c -- see am_config.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_config.h"

#ifndef _WIN32
#define _strdup strdup
#endif

/* ---- options ------------------------------------------------------------- */

static const char *const SCALE_INI[] = { "match", "1", "2", "3", "4", "4.5", "5" };
static const char *const SCALE_TXT[] = { "match display", "1x  640x480", "2x  1280x960", "3x  1920x1440",
                                         "4x  2560x1920", "4.5x  2880x2160", "5x  3200x2400" };
static const char *const ASPECT_INI[] = { "auto", "4:3", "3:2", "16:10", "16:9", "18:9", "20:9", "21:9", "32:9" };
static const char *const ASPECT_TXT[] = { "auto  desktop", "4:3  original", "3:2", "16:10", "16:9", "18:9", "20:9", "21:9",
                                          "32:9" };
#define BORDER_MAX 100                        /* "off" and the borders folder's pictures (am_borders_scan) */
static const char *s_border_ini[BORDER_MAX] = { "off" }, *s_border_txt[BORDER_MAX] = { "off  black" };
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
static const char *const OFF0_INI[] = { "0", "1" };
static const char *const OFFON_TXT[] = { "off", "on" };
#define DEG "\xC2\xB0"   /* UTF-8 degree sign */
static const char *const LOCK_INI[] = { "180", "200", "240", "270", "360", "450", "540", "720", "900", "1080" };
static const char *const LOCK_TXT[] = { "180" DEG, "200" DEG, "240" DEG, "270" DEG, "360" DEG, "450" DEG,
                                        "540" DEG, "720" DEG, "900" DEG, "1080" DEG };
static const char *const RANGE_INI[] = { "90", "120", "150", "180", "210", "240", "270", "300", "360", "450",
                                         "540", "720", "900" };
static const char *const RANGE_TXT[] = { "90" DEG, "120" DEG, "150" DEG, "180" DEG, "210" DEG, "240" DEG,
                                         "270" DEG, "300" DEG, "360" DEG, "450" DEG, "540" DEG, "720" DEG,
                                         "900" DEG };
static const char *const FFB_INI[] = { "0", "5", "10", "15", "20", "25", "30", "35", "40", "45", "50", "55",
                                 "60", "65", "70", "75", "80", "85", "90", "95", "100" };
static const char *const FFB_TXT[] = { "off", "5%", "10%", "15%", "20%", "25%", "30%", "35%", "40%", "45%",
                                 "50%", "55%", "60%", "65%", "70%", "75%", "80%", "85%", "90%", "95%", "100%" };
static const char *const GDZ_INI[] = { "24", "0" };
static const char *const GDZ_TXT[] = { "removed", "kept  original" };
static const char *const WDZ_INI[] = { "0", "1", "2", "3", "4", "5", "6", "8", "10" };
static const char *const WDZ_TXT[] = { "off", "1%", "2%", "3%", "4%", "5%", "6%", "8%", "10%" };
static const char *const PULSE_TXT[] = { "off", "pulse" };
static const char *const CURVE_INI[] = { "original", "100", "150", "200" };
static const char *const CURVE_TXT[] = { "original", "linear", "gentle", "gentler" };
static const char *const PEDAL_INI[] = { "original", "full" };
static const char *const PEDAL_TXT[] = { "original", "full travel" };
static const char *const FORCE_INI[] = { "original", "spring" };
static const char *const FORCE_TXT[] = { "original", "simple spring" };
static const char *const SHAKE_INI[] = { "0", "5", "10", "15", "20", "25", "30", "35", "40", "45", "50",
                                 "55", "60", "65", "70", "75", "80", "85", "90", "95", "100", "105", "110",
                                 "115", "120", "125", "130", "135", "140", "145", "150", "155", "160",
                                 "165", "170", "175", "180", "185", "190", "195", "200", "205", "210",
                                 "215", "220", "225", "230", "235", "240", "245", "250", "255", "260",
                                 "265", "270", "275", "280", "285", "290", "295", "300" };
static const char *const SHAKE_TXT[] = { "off", "5%", "10%", "15%", "20%", "25%", "30%", "35%", "40%",
                                 "45%", "50%", "55%", "60%", "65%", "70%", "75%", "80%", "85%", "90%",
                                 "95%", "100%", "105%", "110%", "115%", "120%", "125%", "130%", "135%",
                                 "140%", "145%", "150%", "155%", "160%", "165%", "170%", "175%", "180%",
                                 "185%", "190%", "195%", "200%", "205%", "210%", "215%", "220%", "225%",
                                 "230%", "235%", "240%", "245%", "250%", "255%", "260%", "265%", "270%",
                                 "275%", "280%", "285%", "290%", "295%", "300%" };
static const char *const SWAP_INI[] = { "off", "ab", "xy", "both" };      /* the index: bit 0 A with B, bit 1 X with Y */
static const char *const SWAP_TXT[] = { "off", "A-B", "X-Y", "A-B, X-Y" };
static const char *const GYRO_INI[] = { "off", "on", "reversed" };
static const char *const GSENS_INI[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "10" };
const int am_gyro_full[10] = { 70, 60, 50, 42, 35, 30, 25, 21, 18, 15 };
static const char *const GDEAD_INI[] = { "0", "1", "2", "3", "4", "5" };
static const char *const GDEAD_TXT[] = { "off", "1" DEG, "2" DEG, "3" DEG, "4" DEG, "5" DEG };
static const char *const TRIG_INI[] = { "shift", "drive" };
static const char *const TRIG_TXT[] = { "shift gears", "gas and brake" };
static const char *const PROMPT_INI[] = { "auto", "xbox", "playstation", "nintendo", "keyboard", "original" };
static const char *const PROMPT_TXT[] = { "auto", "Xbox", "PlayStation", "Nintendo", "keyboard", "original" };
static const char *const TYPE_INI[] = { "a", "c" };
static const char *const TYPE_TXT[] = { "type A", "type C" };
static const char *const HANDLING_INI[] = { "jp", "us" };
static const char *const HANDLING_TXT[] = { "Japanese", "US" };
static const char *const FS_INI[] = { "0", "1" };
static const char *const FS_TXT[] = { "window", "fullscreen" };

AmOption am_options[OPT_COUNT] = {
    { "AM_RENDER_SCALE", "render scale", 7, 0, SCALE_INI, SCALE_TXT, AM_LIVE,
      "Match display picks the multiple of the Xbox's 640x480 that suits your screen. Higher is sharper; costs GPU only." },
    { "AM_ASPECT", "screen shape", 9, 0, ASPECT_INI, ASPECT_TXT, AM_LIVE,
      "Auto matches your desktop. Widescreen shows more track at the sides (Hor+); 4:3 is the original." },
    { "AM_BORDER", "borders", 1, 0, s_border_ini, s_border_txt, AM_LIVE,
#ifdef __ANDROID__
      "A picture in the black spaces beside the game. To add your own, share a picture from your gallery to Auto Modellista border." },
#else
      "A picture in the black spaces beside the game. Your own go in the borders folder; the README there shows how." },
#endif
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
    { "AM_HANDLING", "car handling", 2, 0, HANDLING_INI, HANDLING_TXT, AM_LIVE,
      "Japanese drives like the original PlayStation 2 release, US like the Xbox one. Changes at the next race." },
    { "AM_AUTOSAVE", "auto-save", 2, 0, OFF0_INI, OFFON_TXT, AM_LIVE,
      "On: the save you last loaded or saved is written again by itself, in the menus, whenever something changed." },
    { "AM_KEYBOARD", "keyboard play", 2, 0, ON1_INI, ONOFF_TXT, AM_LIVE,
      "Drive with the keys below. A controller works alongside it either way." },
    { "AM_TRIGGERS", "triggers", 2, 0, TRIG_INI, TRIG_TXT, AM_LIVE,
      "Gas and brake: a controller's right trigger is the accelerator and the left one the brake, both analog. A and X shift gears." },
    { "AM_SWAP_BUTTONS", "swap buttons", 4, 0, SWAP_INI, SWAP_TXT, AM_LIVE,
      "Trades a controller's A with B, X with Y, or both, in the game and in this menu. The button symbols follow." },
    { "AM_PROMPTS", "button symbols", 6, 0, PROMPT_INI, PROMPT_TXT, AM_LIVE,
      "The buttons the game's screens show. Auto follows what you last used: a controller's own, or your keys for the keyboard and wheels." },
    { "AM_GYRO", "gyro steering", 3, 0, GYRO_INI, GYRO_INI, AM_LIVE,
      "Tilt the controller, phone or handheld like a steering wheel to steer in a race. It needs motion sensors; Xbox controllers have none." },
    { "AM_GYRO_SENS", "gyro sensitivity", 10, 4, GSENS_INI, GSENS_INI, AM_LIVE,
      "How little tilt gives full lock: 1 needs 70 degrees, 5 needs 35, 10 only 15." },
    { "AM_GYRO_DEADZONE", "gyro dead zone", 6, 1, GDEAD_INI, GDEAD_TXT, AM_LIVE,
      "Tilt this small does nothing, so the car runs straight in unsteady hands." },
    { "AM_WHEEL", "racing wheel", 2, 0, ON1_INI, ONOFF_TXT, AM_NEXT_START,
      "Logitech and other racing wheels drive the first controller, with force feedback." },
    { "AM_WHEEL_LOCK", "wheel rotation", 10, 8, LOCK_INI, LOCK_TXT, AM_LIVE,
      "Set this to the rotation in G HUB or your wheel's own software. If they differ, steering is too quick or too slow." },
    { "AM_WHEEL_RANGE", "steering lock", 13, 6, RANGE_INI, RANGE_TXT, AM_LIVE,
      "How far you turn the wheel for the car's full lock, half each way. Lower is quicker steering." },
    { "AM_WHEEL_FFB", "force feedback", 21, 14, FFB_INI, FFB_TXT, AM_LIVE,
      "Strength of the wheel's forces: centring that firms up with speed, and a shake over kerbs and on hits." },
    { "AM_WHEEL_GAME_DEADZONE", "game dead zone", 2, 0, GDZ_INI, GDZ_TXT, AM_LIVE,
      "The game ignores the middle quarter of the stick. Removed, the car turns as soon as the wheel does." },
    { "AM_WHEEL_DEADZONE", "centre dead zone", 9, 0, WDZ_INI, WDZ_TXT, AM_LIVE,
      "A dead zone of your own at the centre, for a wheel that doesn't sit still there." },
    { "AM_WHEEL_CURVE", "steering curve", 4, 0, CURVE_INI, CURVE_TXT, AM_LIVE,
      "Original: the PlayStation 2 game's own for wheels, quick off the centre (US handling: linear). Gentle and gentler are calmer on straights." },
    { "AM_WHEEL_PULSE", "part pedal", 2, 0, OFF0_INI, PULSE_TXT, AM_LIVE,
      "US handling only: it reads the pedals as on or off, and pulse lets a part-way pedal count for part." },
    { "AM_WHEEL_PEDALS", "pedals", 2, 0, PEDAL_INI, PEDAL_TXT, AM_LIVE,
      "Original: like the PlayStation 2 game, the accelerator does nothing for its first half. Full travel counts from the first touch." },
    { "AM_WHEEL_FORCES", "force style", 2, 0, FORCE_INI, FORCE_TXT, AM_LIVE,
      "Original: the PlayStation 2 game's own forces for wheels. Simple spring: centring that firms up with speed." },
    { "AM_WHEEL_SHAKE", "kerbs and hits", 61, 20, SHAKE_INI, SHAKE_TXT, AM_LIVE,
      "How much of the force feedback's strength goes to the shake over kerbs, on rough ground and on hits." },
    { "AM_WHEEL_ENGINE", "engine vibration", 61, 20, SHAKE_INI, SHAKE_TXT, AM_LIVE,
      "How strongly the wheel vibrates with the engine: one pulse a turn, from half the revs on." },
    { "AM_WHEEL_CLUTCH", "shifter clutch", 2, 0, OFF0_INI, OFFON_TXT, AM_LIVE,
      "On: the H shifter changes gear only with the clutch pedal more than half down." },
    { "AM_WHEEL_TYPE", "game controls", 2, 0, TYPE_INI, TYPE_TXT, AM_LIVE,
      "Match the controller type picked in the game's options (type A is the game's default)." },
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
    char v[AM_BORDER_NAME + 8];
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

/* ---- borders --------------------------------------------------------------- */

typedef struct { char base[AM_BORDER_NAME], file[MAX_PATH]; float shape; } BorderFile;   /* shape 0: for every screen */

static void border_dir(char *dir, size_t n)
{
    char *s;
    snprintf(dir, n, "%s", am_ini_path());
#ifndef _WIN32
    for (s = dir; *s; s++) if (*s == '\\') *s = '/';
    s = strrchr(dir, '/');
#else
    s = strrchr(dir, '\\');
#endif
    if (s) s[1] = 0; else dir[0] = 0;
    strncat(dir, "borders", n - strlen(dir) - 1);
}

/* "NAME.png", "NAME_21x9.jpg": its name and shape. */
static int border_name(const char *file, BorderFile *b)
{
    const char *dot = strrchr(file, '.');
    char *us;
    int w, h, used = 0;
    size_t n = dot ? (size_t)(dot - file) : 0;
    if (!n || n >= sizeof b->base || file[0] == '.' || file[0] == '_') return 0;
    if (_stricmp(dot, ".png") && _stricmp(dot, ".jpg") && _stricmp(dot, ".jpeg")) return 0;
    memcpy(b->base, file, n); b->base[n] = 0;
    b->shape = 0.0f;
    us = strrchr(b->base, '_');
    if (us && us > b->base && sscanf(us, "_%2dx%2d%n", &w, &h, &used) == 2 && !us[used] && w > 0 && h > 0) {
        b->shape = (float)w / (float)h;
        *us = 0;
    }
    return _stricmp(b->base, "off") != 0;
}

/* Calls each for every border picture in the folder, until it returns 0. */
static void border_each(int (*each)(void *ctx, const BorderFile *b), void *ctx)
{
    char dir[MAX_PATH], pat[MAX_PATH + 4];
    WIN32_FIND_DATAA fd;
    HANDLE fh;
    border_dir(dir, sizeof dir);
#ifdef _WIN32
    snprintf(pat, sizeof pat, "%s\\*", dir);
#else
    snprintf(pat, sizeof pat, "%s/*", dir);
#endif
    fh = FindFirstFileA(pat, &fd);
    if (fh == INVALID_HANDLE_VALUE) return;
    do {
        BorderFile b;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !border_name(fd.cFileName, &b)) continue;
#ifdef _WIN32
        snprintf(b.file, sizeof b.file, "%s\\%s", dir, fd.cFileName);
#else
        snprintf(b.file, sizeof b.file, "%s/%s", dir, fd.cFileName);
#endif
        if (!each(ctx, &b)) break;
    } while (FindNextFileA(fh, &fd));
    FindClose(fh);
}

static int border_list(void *ctx, const BorderFile *b)
{
    int *n = (int *)ctx, i, at;
    char *ini, *txt = NULL;
    for (i = 1; i < *n; i++) if (!_stricmp(s_border_ini[i], b->base)) return 1;
    if (*n >= BORDER_MAX) return 0;
    if (!(ini = _strdup(b->base))) return 0;
#ifdef _WIN32
    {   /* the menu's text is UTF-8 */
        wchar_t w[AM_BORDER_NAME];
        char u[AM_BORDER_NAME * 3];
        if (MultiByteToWideChar(CP_ACP, 0, ini, -1, w, AM_BORDER_NAME) &&
            WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL)) txt = _strdup(u);
    }
#endif
    for (at = 1; at < *n && _stricmp(s_border_ini[at], ini) < 0; at++) ;      /* by name */
    for (i = (*n)++; i > at; i--) { s_border_ini[i] = s_border_ini[i - 1]; s_border_txt[i] = s_border_txt[i - 1]; }
    s_border_ini[at] = ini;
    s_border_txt[at] = txt ? txt : ini;
    return 1;
}

void am_borders_scan(void)
{
    int i, n = 1;
    for (i = 1; i < am_options[OPT_BORDER].n; i++) {
        if (s_border_txt[i] != s_border_ini[i]) free((void *)s_border_txt[i]);
        free((void *)s_border_ini[i]);
    }
    am_options[OPT_BORDER].n = 1;
    border_each(border_list, &n);
    am_options[OPT_BORDER].n = n;
}

typedef struct { const char *name; float shape, off; char *path; size_t n; int found; } BorderPick;

static int border_pick(void *ctx, const BorderFile *b)
{
    BorderPick *p = (BorderPick *)ctx;
    float off;
    if (_stricmp(b->base, p->name)) return 1;
    if (b->shape <= 0.0f) off = 0.06f;       /* the one for every screen, unless another is nearly this shape */
    else off = b->shape > p->shape ? b->shape / p->shape - 1.0f : p->shape / b->shape - 1.0f;
    if (!p->found || off < p->off) {
        snprintf(p->path, p->n, "%s", b->file);
        p->off = off; p->found = 1;
    }
    return 1;
}

int am_border_file(const char *name, float shape, char *path, size_t n)
{
    BorderPick p = { name, shape, 0.0f, path, n, 0 };
    border_each(border_pick, &p);
    return p.found;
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
