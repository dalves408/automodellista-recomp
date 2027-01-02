/*
 * am_overlay.c -- the game's Esc and F1 menus, and keyboard play.
 *
 * Esc: "quit game?" (no / yes). F1: the settings, VIDEO and CONTROLS
 * (am_menu.c, the same pages as Config.exe), drawn in the game's own menu
 * style (am_ui.c). A controller opens the settings with BACK + START.
 * While either is open the game is paused (AM_MENU_PAUSE, default on): the
 * toolkit holds the vblank the game steps on (xbox_VblankHold), the sound is
 * muted, and the GPU model's thread pumps the window's messages meanwhile
 * (xbox_executor_idle_hook), since no frame comes to do it.
 *
 * The menus are a layered window of their own thread over the game's client
 * area. It lets the mouse through: keys and clicks arrive at the game's
 * window (d3d11_backend.c's wndproc, which hands them here first) in the
 * same coordinates. The window's thread is the GPU model's, so the menu's
 * state is shared under one lock with the overlay thread that paints it.
 *
 * Keyboard play (AM_KEYBOARD, the CONTROLS page): each Xbox control has up
 * to two keys ([keyboard] in automodellista.ini). A held key presses the
 * key the toolkit's keyboard map gives that control (keyboard.c: Z is A,
 * W/A/S/D the left stick...), which the toolkit merges into pad 1 (needs
 * RECOMP_KEYBOARD=1, set by main.c). The game never sees the raw keys.
 */
#include <windows.h>
#include <xinput.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#ifndef _WIN32
#include <unistd.h>
#include <SDL3/SDL.h>
#endif

#include "am_menu.h"
#include "am_lang.h"
#include "am_ui.h"
#include "am_prompts.h"
#include "am_typing.h"
#include "am_autosave.h"
#include "am_ps2handling.h"
#include "am_triggers.h"
#include "am_gyro.h"
#include "am_border.h"
#include "am_smaa.h"
#include "am_texjob.h"
#include "am_texpack.h"
#include "am_wheel.h"

/* toolkit */
extern void xbox_InputKeySet(int vk, int down);
extern void xbox_InputKeysClear(void);
extern void xbox_VblankHold(int on);
extern void (*volatile xbox_executor_idle_hook)(void);
extern volatile int g_audio_muted;
extern int nat_live_recent(unsigned ms);      /* nvnet_nat.c */
extern int nvlink_peer_recent(unsigned ms);   /* nvnet_link.c */
#ifdef AM_INPUT_SDL3
extern DWORD sdl3pad_get_state(DWORD port, XINPUT_STATE *st);
#define PAD_GET sdl3pad_get_state
#else
#define PAD_GET XInputGetState
#endif
/* d3d11_backend.c */
extern void am_d3d11_pump(void);
#ifdef _WIN32
extern void am_d3d11_release(void);   /* the GPU idle and the swap chain released, before quitting */
#endif
extern void am_d3d11_set_present_filter(int index);
extern void am_d3d11_set_vsync(int on);
extern void am_d3d11_set_render_scale(double scale);
extern void am_d3d11_set_aniso(unsigned aniso);
extern void am_d3d11_set_aspect(const char *shape);
extern void am_hud_set_edges(int on);
extern void am_log_drain(void);              /* main.c */
#ifndef _WIN32
/* d3d11_backend.c, Linux: the menu's picture over the game, the window's size, fullscreen */
extern void am_d3d11_overlay_set(const unsigned int *px, int w, int h);
extern void am_d3d11_window_pixels(int *w, int *h);
extern void am_d3d11_request_fullscreen(int on);
extern int xbox_InputSdlKeyToVk(int key);
extern int xbox_InputSdlKeyToSideVk(int key);
#endif

#define WM_AM_FULLSCREEN (WM_APP + 41)       /* posted to the game's window: AM_FULLSCREEN changed */

enum { MODE_NONE, MODE_QUIT, MODE_SET, MODE_TOUCH };   /* MODE_TOUCH: Android, moving the on-screen controls */

static CRITICAL_SECTION s_lock;
static HWND s_game, s_hwnd;
static volatile LONG s_mode, s_dirty, s_paused;
static int s_quit_yes;
static int s_restart;                         /* the quit prompt asks to restart (a new language) */
static int s_setup;                           /* the quit prompt asks to leave for Insignia setup */
static RECT s_quit_r[2];
static int s_inited;
#ifndef _WIN32
static int s_touch_swallow;                   /* the tap that opened the menu: its touch-mouse events go nowhere */
#endif

/* ---- keyboard play --------------------------------------------------------- */

static AmKeyMap s_keys;                       /* under s_lock */
static unsigned char s_phys[256];             /* keys held, by the game's window */
static unsigned char s_sent[64];              /* what each action last sent */
static volatile LONG s_kb_on = 1;
/* "unlock everything" (AM_UNLOCK_ALL): am_overrides.c's lock check reads it. */
static volatile LONG s_unlock = 0;
int am_unlock_all(void) { return s_unlock != 0; }
/* The Esc or F1 menu is up (the frame rate then says nothing about the GPU): d3d11_backend.c's match display check. */
int am_overlay_open(void) { return s_mode != MODE_NONE; }

static void keys_recompute(void)
{
    int a;
    for (a = 0; a < am_action_count; a++) {
        int k, on = 0;
        if (s_kb_on && s_mode == MODE_NONE)
            for (k = 0; k < AM_KEY_SLOTS; k++)
                if (s_keys.vk[a][k] && s_phys[s_keys.vk[a][k]]) on = 1;
        if (on != s_sent[a]) {
            s_sent[a] = (unsigned char)on;
            /* two actions never share a toolkit key, so this is the key's state */
            xbox_InputKeySet(am_actions[a].target_vk, on);
        }
    }
}

static void keys_release_all(void)
{
    memset(s_phys, 0, sizeof s_phys);
    keys_recompute();
}

#ifdef _WIN32
static int side_vk(WPARAM vk, LPARAM l)
{
    int ext = (int)((l >> 24) & 1);
    if (vk == VK_SHIFT)
        return MapVirtualKeyA((UINT)((l >> 16) & 0xFF), MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? VK_RSHIFT : VK_LSHIFT;
    if (vk == VK_CONTROL) return ext ? VK_RCONTROL : VK_LCONTROL;
    if (vk == VK_MENU) return ext ? VK_RMENU : VK_LMENU;
    return (int)vk;
}

/* The character a key types with the keyboard's layout and the shift keys held; 0 none. */
static int key_char(WPARAM vk, LPARAM l)
{
    BYTE st[256];
    WCHAR c[4];
    if (!am_typing() || !GetKeyboardState(st)) return 0;
    return ToUnicode((UINT)vk, (UINT)((l >> 16) & 0xFF), st, c, 4, 4) == 1 ? c[0] : 0;    /* 4: dead keys stay as they are */
}
#endif

/* ---- the menu's host side ------------------------------------------------------ */

static void pause_set(int on)
{
    if (on == (int)s_paused) return;
    if (on) {                                 /* AM_MENU_PAUSE=0 ([settings] or the environment): no pause */
        const char *e = getenv("AM_MENU_PAUSE");
        if (e && e[0] == '0') return;
        /* Never while playing with others: a paused console stops answering
         * and drops out. Xbox Live: traffic with its gateway in the last 10 s
         * (signed in, in a lobby or a race). System link: a frame from
         * another console in the last 5 s. */
        if (nat_live_recent(10000) || nvlink_peer_recent(5000)) {
            fprintf(stderr, "[MENU] %s: the game keeps running under the menu\n",
                    nat_live_recent(10000) ? "on Xbox Live" : "in a system link game");
            return;
        }
    }
    InterlockedExchange(&s_paused, on);
    xbox_VblankHold(on);
    g_audio_muted = on;
    fprintf(stderr, "[MENU] game %s\n", on ? "paused" : "resumed");
}

/* A controller's A with B (bit 0), X with Y (bit 1). A held button has just become another: none counts until let go. */
static volatile LONG s_pad_let_go;
static void swap_buttons(int swap)
{
#ifdef AM_INPUT_SDL3
    extern int g_sdl3pad_swap;            /* the toolkit's pad reader */
    g_sdl3pad_swap = swap;
    am_prompts_swap(swap);
    InterlockedExchange(&s_pad_let_go, 1);
#else
    (void)swap;
#endif
}

/* The three tilt steering settings, as saved (or, at the start, from the environment too). */
static void gyro_apply(int use_env)
{
    am_gyro_set(am_opt_get(OPT_GYRO, use_env), am_gyro_full[am_opt_get(OPT_GYRO_SENS, use_env)],
                am_opt_get(OPT_GYRO_DEAD, use_env));
}

static void host_apply(int opt, int index)
{
    switch (opt) {
    case OPT_SCALE: am_d3d11_set_render_scale(atof(am_options[OPT_SCALE].ini[index])); break;   /* match: 0 */
    case OPT_ASPECT: am_d3d11_set_aspect(am_options[OPT_ASPECT].ini[index]); break;
    case OPT_BORDER: am_border_set(am_options[OPT_BORDER].ini[index]); break;
    case OPT_HUD: am_hud_set_edges(index == 0); break;
    case OPT_ANISO: am_d3d11_set_aniso((unsigned)atoi(am_options[OPT_ANISO].ini[index])); break;
    case OPT_AA: am_smaa_request_mode(index == 0 ? 0 : index == 1 ? 2 : 1); break;
    case OPT_FILTER: am_d3d11_set_present_filter(index); break;
    case OPT_VSYNC: am_d3d11_set_vsync(index == 0); break;
    case OPT_TEXPACK: am_texpack_set_active(index == 0); break;
#ifdef _WIN32
    case OPT_FS: if (s_game) PostMessageA(s_game, WM_AM_FULLSCREEN, (WPARAM)index, 0); break;
#else
    case OPT_FS: am_d3d11_request_fullscreen(index != 0); break;
#endif
    case OPT_KEYBOARD: InterlockedExchange(&s_kb_on, index == 0); break;
    case OPT_AUTOSAVE: am_autosave_set(index == 1); break;
    case OPT_UNLOCK: InterlockedExchange(&s_unlock, index == 0); break;
    case OPT_HANDLING: am_ps2h_set(index == 0); break;
    case OPT_TRIGGERS: am_triggers_set(index != 0); break;
    case OPT_SWAP: swap_buttons(index); break;
    case OPT_PROMPTS: am_prompts_choice(index); break;
    case OPT_GYRO: case OPT_GYRO_SENS: case OPT_GYRO_DEAD: gyro_apply(0); break;
    default:
        if (opt > OPT_WHEEL && opt < OPT_COUNT) {   /* the wheel reads its settings from the environment */
            _putenv_s(am_options[opt].key, am_options[opt].ini[index]);
            am_wheel_settings_changed();
        }
        break;
    }
}

static void host_keys(const AmKeyMap *m) { s_keys = *m; am_prompts_keys(m); }
static int host_swapped(void) { return am_prompts_swapped(); }
static int host_prompts(int pad) { return pad ? am_prompts_pad() : am_prompts_now(); }

static void open_mode(int mode);
#ifdef __ANDROID__
#include "android/am_touch.h"
#endif

/* The language saved in the menu differs from the one this run started with
 * (the game reads it at start only). */
static int language_pending(void)
{
    return am_opt_get(OPT_LANGUAGE, 0) != am_language();
}

static void close_menu(void)
{
    if (s_mode == MODE_NONE) return;
    if (s_mode == MODE_TOUCH) { open_mode(MODE_SET); return; }      /* back to the page it came from */
    if (s_mode == MODE_SET && language_pending()) {   /* ask once, on the way out */
        s_restart = 1;
        open_mode(MODE_QUIT);
        return;
    }
    s_restart = s_setup = 0;
    InterlockedExchange(&s_mode, MODE_NONE);   /* the overlay's timer hides the window */
    pause_set(0);
    fprintf(stderr, "[MENU] closed\n");
}

static void quit_now(void)
{
    fprintf(stderr, "[EXIT] quit from the menu\n");
#ifdef _WIN32
    am_d3d11_release();
#endif
    am_log_drain();
#ifdef __ANDROID__
    { extern void am_android_quit(void); am_android_quit(); Sleep(300); }
#endif
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), 0);
#else
    _exit(0);
#endif
}

/* Start the game again (the same exe and command line, in this folder), then
 * quit. The new run inherits this one's environment, where each setting is
 * still its value at start and wins over the ini: every option is set to
 * what the ini holds now, the language with it. */
#ifdef _WIN32
static void restart_now(void)
{
    WCHAR exe[MAX_PATH];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    int i;
    for (i = 0; i < OPT_COUNT; i++) {
        int v = am_opt_get(i, 0);
        _putenv_s(am_options[i].key, am_options[i].ini[v]);
    }
    am_language_env(am_opt_get(OPT_LANGUAGE, 0));
    am_d3d11_release();                       /* before the new run starts its own */
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    if (GetModuleFileNameW(NULL, exe, MAX_PATH) &&
        CreateProcessW(exe, GetCommandLineW(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        fprintf(stderr, "[EXIT] restart for the language (%s)\n", getenv("AM_LANGUAGE"));
    } else
        fprintf(stderr, "[EXIT] restart failed (%lu): quitting\n", GetLastError());
    quit_now();
}
#else
/* Linux: the same program again in place of this one (exec keeps the
 * process; the environment carries the settings, as on Windows). */
static void restart_now(void)
{
    char exe[4096];
    ssize_t n;
    int i;
    for (i = 0; i < OPT_COUNT; i++) {
        int v = am_opt_get(i, 0);
        setenv(am_options[i].key, am_options[i].ini[v], 1);
    }
    am_language_env(am_opt_get(OPT_LANGUAGE, 0));
#ifdef __ANDROID__
    /* The app has no program of its own to run again: Android opens it once this process has ended. The settings are
     * in the ini, the language among them. */
    {
        extern void am_android_restart(void);
        fprintf(stderr, "[EXIT] restart for the language (%s)\n", getenv("AM_LANGUAGE"));
        am_log_drain();
        am_android_restart();                   /* ends this process */
        for (;;) Sleep(1000);
    }
#endif
    n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) {
        char *argv[2];
        exe[n] = 0;
        argv[0] = exe; argv[1] = NULL;
        fprintf(stderr, "[EXIT] restart for the language (%s)\n", getenv("AM_LANGUAGE"));
        am_log_drain();
        execv(exe, argv);
    }
    fprintf(stderr, "[EXIT] restart failed: quitting\n");
    quit_now();
}
#endif

/* The XBOX LIVE page: Setup Insignia, which is beside this program, in the game's place. The game reads the identity
 * at its start and holds the drive's file, so the two never run together. */
static void insignia_now(void)
{
#ifdef __ANDROID__
    extern void am_android_insignia(void);
    am_log_drain();
    am_android_insignia();                      /* ends this process */
    for (;;) Sleep(1000);
#elif defined(_WIN32)
    WCHAR exe[MAX_PATH + 32], cmd[MAX_PATH + 40], *sl;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    am_d3d11_release();
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    if (GetModuleFileNameW(NULL, exe, MAX_PATH) && (sl = wcsrchr(exe, L'\\')) != NULL) {
        wcscpy_s(sl + 1, MAX_PATH + 32 - (size_t)(sl + 1 - exe), L"Setup Insignia.exe");
        swprintf_s(cmd, MAX_PATH + 40, L"\"%s\"", exe);
        if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        } else
            fprintf(stderr, "[EXIT] Setup Insignia.exe did not start (%lu)\n", GetLastError());
    }
    quit_now();
#else
    char exe[4096], *sl;
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 32);
    if (n > 0) {
        exe[n] = 0;
        if ((sl = strrchr(exe, '/')) != NULL) {
            strcpy(sl + 1, "setup_insignia");
            fprintf(stderr, "[EXIT] to Insignia setup\n");
            am_log_drain();
            execv(exe, (char *[]){ exe, NULL });
        }
    }
    fprintf(stderr, "[EXIT] setup_insignia did not start: quitting\n");
    quit_now();
#endif
}

/* The prompt's yes: quit, or restart. */
static void prompt_yes(void)
{
    if (s_setup) insignia_now();
    if (s_restart) restart_now(); else quit_now();
}

static void open_mode(int mode)
{
    if (mode == MODE_SET && s_mode != MODE_SET) am_menu_reload();
    if (mode == MODE_QUIT) s_quit_yes = s_restart || s_setup;   /* restart: yes first */
#ifdef __ANDROID__
    am_touch_edit(mode == MODE_TOUCH);
#endif
    InterlockedExchange(&s_mode, mode);
    keys_release_all();                       /* nothing stays held under the menu */
    pause_set(1);
    InterlockedExchange(&s_dirty, 1);
    fprintf(stderr, "[MENU] %s\n", mode == MODE_SET ? "settings" : mode == MODE_TOUCH ? "touch controls editor" : s_restart ? "restart prompt" : "quit prompt");
}

static void host_quit(void) { open_mode(MODE_QUIT); }
static void host_insignia(void) { s_setup = 1; open_mode(MODE_QUIT); }

/* The TEXTURES page: the download goes on while the game is played. Nothing is looked at before the page is first
 * opened (looking reads the pack's file list and every file's size). */
static volatile LONG s_tex_next_start;
static void tex_installed(void)
{
    int now = am_texpack_reload();
    InterlockedExchange(&s_tex_next_start, !now);
    InterlockedExchange(&s_dirty, 1);
    fprintf(stderr, "[MENU] hi-res textures installed: used %s\n", now ? "from now on" : "from the next start");
}

static void host_tex_info(AmTexInfo *t)
{
    static int looked;
    if (!looked) {
        looked = 1;
        am_texjob_installed = tex_installed;
        am_texjob_init();
    }
    am_texjob_info(t);
    t->next_start = t->state == AM_TEX_CURRENT && s_tex_next_start;
}
#ifdef __ANDROID__
static void host_touch(void) { open_mode(MODE_TOUCH); }
#endif

/* While paused no frame comes to pump the window; the GPU model's thread
 * does it here (the toolkit calls this on each pass). */
static void idle_pump(void)
{
    if (s_paused) am_d3d11_pump();
}

/* ---- drawing ---------------------------------------------------------------------- */

static void draw_quit(HDC dc, int w, int h, RECT *box)
{
    AmFonts f;
    RECT scr, msg, b;
    float sc = (float)w / 960.0f;
    int bw, bh, i;
    const char *const BTN[2] = { T("no"), T("yes") };
    if ((float)h / 640.0f < sc) sc = (float)h / 640.0f;
    am_fonts_make(&f, sc);
    bw = am_px(&f, 520); bh = am_px(&f, 260);
    SetRect(box, (w - bw) / 2, (h - bh) / 2, (w + bw) / 2, (h + bh) / 2);
    am_ui_backdrop(dc, &f, box, &scr);
    am_ui_tag(dc, &f, scr.left + am_px(&f, 20), scr.top - am_px(&f, 26), T(s_setup ? "xbox live" : s_restart ? "language" : "quit"), 1, 1, 0, NULL);
    SetRect(&msg, scr.left, scr.top + am_px(&f, 30), scr.right, scr.top + am_px(&f, 80));
    am_ui_text(dc, f.tag, AM_C_NAVY, &msg, T(s_setup ? "Quit to Insignia setup?" : s_restart ? "Restart now for the new language?" : "Quit Auto Modellista?"),
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (s_restart) {
        RECT sub;
        SetRect(&sub, scr.left, msg.bottom, scr.right, msg.bottom + am_px(&f, 40));
        am_ui_text(dc, f.info, AM_C_NAVY, &sub, T("No: it changes the next time you start."),
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (am_autosave_unsaved()) {
        RECT sub;
        SetRect(&sub, scr.left + am_px(&f, 20), msg.bottom - am_px(&f, 6), scr.right - am_px(&f, 20), msg.bottom + am_px(&f, 44));
        am_ui_text(dc, f.info, AM_C_RED, &sub, T("Your progress since the last save will be lost."),
                   DT_CENTER | DT_WORDBREAK);
    }
    for (i = 0; i < 2; i++) {
        int cx = (scr.left + scr.right) / 2 + (i ? am_px(&f, 14) : -am_px(&f, 14) - am_px(&f, 140));
        SetRect(&b, cx, scr.bottom - am_px(&f, 78), cx + am_px(&f, 140), scr.bottom - am_px(&f, 44));
        s_quit_r[i] = b;
        am_ui_button(dc, &f, &b, BTN[i], i == s_quit_yes, 0, 0, 0);
    }
    am_fonts_free(&f);
}

#ifdef __ANDROID__
/* The on-screen controls' editor: a panel in the middle, moved by its empty parts so that nothing stays under it. The
 * controls themselves are drawn over it (d3d11_backend.c). */
enum { TB_MINUS, TB_PLUS, TB_SHOW, TB_RESET, TB_DONE, TB_COUNT };
static RECT s_tb[TB_COUNT], s_tpanel;
static int s_tpx, s_tpy;                      /* moved by, pixels */
static int s_treset;                          /* "reset all" was tapped once */
static struct { SDL_FingerID id; int on, x, y; } s_tdrag;

static void draw_touch(HDC dc, int w, int h, RECT *box)
{
    static const char *const NAME[AM_TI_COUNT][2] = {   /* the control, and what it does: a label of the CONTROLS page */
        { NULL, "steering" }, { NULL, "d-pad" }, { "A", "accelerator" }, { "B", "emergency brake" }, { "X", "brake" },
        { "Y", "hazard lights" }, { "LT", "down shift" }, { "RT", "up shift" }, { "BLK", "rear view" },
        { "WHT", "change view" }, { "BACK", "horn" }, { "START", "start / pause" }, { NULL, "settings" } };
    static const int PEDALS[4][2] = { { AM_TI_A, AM_TI_RT }, { AM_TI_RT, AM_TI_A }, { AM_TI_X, AM_TI_LT }, { AM_TI_LT, AM_TI_X } };
    AmFonts f;
    RECT scr, r;
    AmTouchInfo t;
    char line[120];
    float sc = (float)w / 960.0f;
    int bw, bh, x, y, i, rh, does;
    if ((float)h / 640.0f < sc) sc = (float)h / 640.0f;
    am_touch_edit_info(&t);
    am_fonts_make(&f, sc);
    bw = am_px(&f, 420); bh = am_px(&f, 340); rh = am_px(&f, 34);
    x = (w - bw) / 2 + s_tpx; y = (h - bh) / 2 + s_tpy;
    x = x < 0 ? 0 : x > w - bw ? w - bw : x;
    y = y < 0 ? 0 : y > h - bh ? h - bh : y;
    s_tpx = x - (w - bw) / 2; s_tpy = y - (h - bh) / 2;
    SetRect(box, x, y, x + bw, y + bh);
    s_tpanel = *box;
    am_ui_backdrop_ex(dc, &f, box, &scr, 0);
    am_ui_tag(dc, &f, scr.left + am_px(&f, 16), scr.top - am_px(&f, 14), T("touch controls"), 0, 1, 0, NULL);
    y = scr.top + am_px(&f, 30);
    if (t.item < 0) snprintf(line, sizeof line, "%s", T("all controls"));
    else {
        does = t.item;
        for (i = 0; am_opt_get(OPT_TRIGGERS, 1) && i < 4; i++) if (PEDALS[i][0] == t.item) does = PEDALS[i][1];
        if (NAME[t.item][0]) snprintf(line, sizeof line, "%s: %s", NAME[t.item][0], T(NAME[does][1]));
        else snprintf(line, sizeof line, "%s", T(NAME[does][1]));
    }
    SetRect(&r, scr.left, y, scr.right, y + am_px(&f, 30));
    am_ui_text(dc, f.tag, AM_C_NAVY, &r, line, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    y += am_px(&f, 34);
    x = (scr.left + scr.right) / 2;
    SetRect(&s_tb[TB_MINUS], x - am_px(&f, 150), y, x - am_px(&f, 80), y + rh);
    SetRect(&s_tb[TB_PLUS], x + am_px(&f, 80), y, x + am_px(&f, 150), y + rh);
    am_ui_button(dc, &f, &s_tb[TB_MINUS], "-", 0, 0, 0, 0);
    am_ui_button(dc, &f, &s_tb[TB_PLUS], "+", 0, 0, 0, 0);
    if (t.size) snprintf(line, sizeof line, "%s %d%%", T("size"), t.size);
    else snprintf(line, sizeof line, "%s", T("size"));
    SetRect(&r, x - am_px(&f, 80), y, x + am_px(&f, 80), y + rh);
    am_ui_text(dc, f.row, AM_C_NAVY, &r, line, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    y += am_px(&f, 42);
    SetRect(&s_tb[TB_SHOW], x - am_px(&f, 150), y, x + am_px(&f, 150), y + rh);
    if (t.can_remove) am_ui_button(dc, &f, &s_tb[TB_SHOW], T(t.shown ? "remove this button" : "add this button"), 0, 0, 0, 0);
    else am_ui_button_off(dc, &f, &s_tb[TB_SHOW], T("remove this button"));
    y += am_px(&f, 42);
    SetRect(&s_tb[TB_RESET], x - am_px(&f, 150), y, x - am_px(&f, 4), y + rh);
    SetRect(&s_tb[TB_DONE], x + am_px(&f, 4), y, x + am_px(&f, 150), y + rh);
    am_ui_button(dc, &f, &s_tb[TB_RESET], T(s_treset ? "tap again" : "reset all"), 0, 0, 0, 0);
    am_ui_button(dc, &f, &s_tb[TB_DONE], T("done"), 1, 0, 0, 0);
    y += am_px(&f, 40);
    SetRect(&r, scr.left + am_px(&f, 24), y, scr.right - am_px(&f, 24), scr.bottom - am_px(&f, 6));
    am_ui_text(dc, f.small, AM_C_NAVY, &r, T("Drag a button to move it, tap it to pick it. Faint ones are removed. This panel moves too."),
               DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    am_fonts_free(&f);
}

/* A finger in the editor. Under s_lock. */
static void touch_finger(const SDL_Event *ev, int w, int h)
{
    POINT p;
    int i;
    p.x = (int)(ev->tfinger.x * w); p.y = (int)(ev->tfinger.y * h);
    if (ev->type == SDL_EVENT_FINGER_DOWN && PtInRect(&s_tpanel, p)) {
        int sure = s_treset;
        s_treset = 0;
        for (i = 0; i < TB_COUNT && !PtInRect(&s_tb[i], p); i++) ;
        switch (i) {
        case TB_MINUS: am_touch_edit_size(-1); break;
        case TB_PLUS: am_touch_edit_size(1); break;
        case TB_SHOW: am_touch_edit_toggle(); break;
        case TB_RESET: if (sure) am_touch_edit_reset(); else s_treset = 1; break;
        case TB_DONE: s_touch_swallow = 1; close_menu(); break;
        default:
            if (!s_tdrag.on) { s_tdrag.on = 1; s_tdrag.id = ev->tfinger.fingerID; s_tdrag.x = p.x - s_tpx; s_tdrag.y = p.y - s_tpy; }
        }
        InterlockedExchange(&s_dirty, 1);
    } else if (s_tdrag.on && s_tdrag.id == ev->tfinger.fingerID) {
        if (ev->type == SDL_EVENT_FINGER_MOTION) { s_tpx = p.x - s_tdrag.x; s_tpy = p.y - s_tdrag.y; }
        else s_tdrag.on = 0;
        InterlockedExchange(&s_dirty, 1);
    } else if (am_touch_edit_event(ev, w, h) == 2) {
        s_treset = 0;
        InterlockedExchange(&s_dirty, 1);
    }
}
#endif

#ifdef _WIN32
static void paint(void)
{
    RECT cr, wr;
    HDC hdc, mem;
    HBITMAP bm, old;
    BLENDFUNCTION blend;
    SIZE size;
    POINT src = { 0, 0 }, dst;
    BITMAPINFO bi;
    unsigned int *px = NULL;
    int w, h, mode = (int)s_mode;

    if (!s_hwnd || mode == MODE_NONE) return;
    GetClientRect(s_hwnd, &cr);
    w = cr.right; h = cr.bottom;
    if (w <= 0 || h <= 0) return;
    hdc = GetDC(s_hwnd);
    mem = CreateCompatibleDC(hdc);
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    bm = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    if (!bm || !px) {
        if (bm) DeleteObject(bm);
        DeleteDC(mem); ReleaseDC(s_hwnd, hdc);
        return;
    }
    old = SelectObject(mem, bm);
    memset(px, 0, (size_t)w * h * 4);
    EnterCriticalSection(&s_lock);
    if (mode == MODE_SET) {
        int i;
        am_menu_draw(mem, w, h);
        GdiFlush();
        for (i = 0; i < w * h; i++) px[i] |= 0xFF000000u;        /* opaque */
    } else {
        RECT box;
        int x, y;
        draw_quit(mem, w, h, &box);
        GdiFlush();
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                unsigned int *p = &px[(size_t)y * w + x];
                if (x >= box.left && x < box.right && y >= box.top && y < box.bottom) *p |= 0xFF000000u;
                else *p = 0xA0000000u;                           /* the game, dimmed */
            }
    }
    LeaveCriticalSection(&s_lock);
    size.cx = w; size.cy = h;
    GetWindowRect(s_hwnd, &wr);
    dst.x = wr.left; dst.y = wr.top;
    memset(&blend, 0, sizeof blend);
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(s_hwnd, hdc, &dst, &size, mem, &src, 0, &blend, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(bm);
    DeleteDC(mem);
    ReleaseDC(s_hwnd, hdc);
}

static void layout(void)
{
    RECT r;
    if (!s_hwnd || !s_game || !GetClientRect(s_game, &r)) return;
    MapWindowPoints(s_game, NULL, (POINT *)&r, 2);
    SetWindowPos(s_hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | (s_mode != MODE_NONE ? SWP_SHOWWINDOW : 0));
}

#endif

/* ---- input from the game's window ------------------------------------------------- */

static void quit_key(int vk)
{
    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_TAB) s_quit_yes = !s_quit_yes;
    else if (vk == 'Y') prompt_yes();
    else if (vk == 'N') close_menu();
    else if (vk == VK_RETURN || vk == VK_SPACE) { if (s_quit_yes) prompt_yes(); close_menu(); }
}

/* A key (with its side), down or up; repeat: held down; ch: the character it
 * types, 0 none. Returns 1 when the menu took it. Under s_lock. */
static int on_key(int vk, int down, int repeat, int alt_f4, int ch)
{
    int mode = (int)s_mode, handled = 0;
    if (mode == MODE_NONE && vk != VK_F1 && !alt_f4 && s_kb_on && am_typing()) {   /* a name: the keys are letters, not buttons */
        if (!down || !repeat) am_typing_key(vk, ch, down);
        if (down) return 1;
    }
    if (down && !repeat && (s_kb_on || mode != MODE_NONE)) am_prompts_used_keys();
    if (down && !repeat) {
        if (mode == MODE_SET && am_menu_listening()) {
            am_menu_key(vk);
            handled = 1;
        } else if (vk == VK_ESCAPE) {
            if (mode == MODE_NONE) open_mode(MODE_QUIT); else close_menu();
            handled = 1;
        } else if (vk == VK_F1) {
            if (mode == MODE_SET) close_menu(); else open_mode(MODE_SET);
            handled = 1;
        } else if (mode == MODE_QUIT) {
            quit_key(vk);
            handled = 1;
        } else if (mode == MODE_SET) {
            if (!alt_f4) { am_menu_key(vk); handled = 1; }
        }
        InterlockedExchange(&s_dirty, 1);
    }
    if (!handled) {
        if (mode == MODE_NONE && vk > 0 && vk < 256) {
            s_phys[vk] = (unsigned char)down;
            keys_recompute();
        } else if (mode != MODE_NONE && !alt_f4)
            handled = 1;                      /* the menu has the keys */
    }
    return handled;
}

/* The mouse over the menu, in the drawing's pixels. Under s_lock. */
static void on_mouse(UINT m, int x, int y, int wheel)
{
    POINT p;
    p.x = x; p.y = y;
    if (s_mode == MODE_QUIT) {
        int i;
        for (i = 0; i < 2; i++)
            if (PtInRect(&s_quit_r[i], p)) {
                s_quit_yes = i;
                if (m == WM_LBUTTONDOWN) { if (i) prompt_yes(); close_menu(); }
                InterlockedExchange(&s_dirty, 1);
            }
    } else if (am_menu_mouse(m, p.x, p.y, wheel))
        InterlockedExchange(&s_dirty, 1);
}

#ifdef _WIN32
int am_overlay_wndproc(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *result)
{
    int down = (m == WM_KEYDOWN || m == WM_SYSKEYDOWN);
    int up = (m == WM_KEYUP || m == WM_SYSKEYUP);
    int mode, handled = 0;
    (void)h;
    if (!s_inited) return 0;
    *result = 0;
    if (m == WM_KILLFOCUS || m == WM_ACTIVATEAPP) {
        if (m == WM_KILLFOCUS || !w) keys_release_all();
        return 0;
    }
    EnterCriticalSection(&s_lock);
    mode = (int)s_mode;
    if (down || up) {
        int vk = side_vk(w, l);
        if (w == VK_ESCAPE || w == VK_F1) vk = (int)w;
        handled = on_key(vk, down, down && (l & (1L << 30)) != 0, m == WM_SYSKEYDOWN && w == VK_F4, down ? key_char(w, l) : 0);
    }
    if (mode != MODE_NONE && (m == WM_MOUSEMOVE || m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MOUSEWHEEL
                              || m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_LBUTTONDBLCLK)) {
        POINT p;
        p.x = (short)LOWORD(l); p.y = (short)HIWORD(l);
        if (m == WM_MOUSEWHEEL) ScreenToClient(s_game, &p);
        on_mouse(m == WM_LBUTTONDBLCLK ? WM_LBUTTONDOWN : m, p.x, p.y,
                 m == WM_MOUSEWHEEL ? (GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1) : 0);
        handled = 1;
    }
    if (mode != MODE_NONE && m == WM_SETCURSOR && LOWORD(l) == HTCLIENT) {
        SetCursor(LoadCursorA(NULL, IDC_ARROW));
        *result = TRUE;
        handled = 1;
    }
    LeaveCriticalSection(&s_lock);
    /* No calls into the overlay's window from here: it belongs to the
     * overlay thread, which may be waiting for s_lock in paint(). */
    return handled;
}
#else
static volatile int s_away;                   /* Android: the app is not on the screen */
#ifdef __ANDROID__
/* The app left the screen or is back (d3d11_backend.c): the game stands still meanwhile, a race with others too. */
void am_overlay_background(int on)
{
    extern void xa2_device_hold(int on);           /* the toolkit's sound output */
    extern volatile int g_mcpx_apu_hold;            /* and its sound hardware */
    static int held;
    xa2_device_hold(on);
    if (on && !s_paused) {
        held = 1;
        am_touch_release();
        InterlockedExchange(&s_paused, 1);
        xbox_VblankHold(1);
        g_audio_muted = 1;
    } else if (!on && held) {
        held = 0;
        if (s_mode == MODE_NONE) pause_set(0);
    }
    g_mcpx_apu_hold = on;
    s_away = on;
}
#endif
/* Linux touchscreens (the Steam Deck's): a tap while playing shows a gear in the top right corner for 3 seconds;
 * a tap on it opens the settings. Taps in the menus stay clicks (SDL's touch mouse); the tap that opens the
 * menu is kept from it (its touch-mouse events until the finger lifts). */
#define GEAR_MS 3000
static volatile DWORD s_gear_until;           /* GetTickCount() while the gear shows; 0 hidden */
static RECT s_gear_r;                         /* where it is drawn, window pixels */
static RECT s_gear_hit;                       /* where a tap opens the menu: the corner, a bit larger */

static int gear_visible(void)
{
    DWORD u = s_gear_until;
    return u && (int)(u - GetTickCount()) > 0;
}

static void gear_place(int w, int h)
{
    int g = h / 9;
    if (g < 48) g = 48;
    s_gear_r.right = w - g / 3; s_gear_r.left = s_gear_r.right - g;
    s_gear_r.top = g / 3; s_gear_r.bottom = s_gear_r.top + g;
    s_gear_hit.left = s_gear_r.left - g / 2; s_gear_hit.top = 0;
    s_gear_hit.right = w; s_gear_hit.bottom = s_gear_r.bottom + g / 2;
}

/* the gear into a w x h picture (premultiplied BGRA, the rest clear): a dark disc, a white 8-tooth gear with a
 * hole, edges smoothed by 4x4 sampling */
static void gear_draw(unsigned int *px, int w, int h)
{
    int x, y, g;
    float c, r_disc, r_out, r_in, r_hole;
    gear_place(w, h);
    g = s_gear_r.right - s_gear_r.left;
    c = g / 2.0f; r_disc = g * 0.5f; r_out = g * 0.40f; r_in = g * 0.31f; r_hole = g * 0.13f;
    for (y = 0; y < g; y++)
        for (x = 0; x < g; x++) {
            int sx, sy, disc = 0, gear = 0;
            unsigned a, wv;
            for (sy = 0; sy < 4; sy++)
                for (sx = 0; sx < 4; sx++) {
                    float fx = x + (sx + 0.5f) / 4 - c, fy = y + (sy + 0.5f) / 4 - c;
                    float d = sqrtf(fx * fx + fy * fy), ang = atan2f(fy, fx);
                    float tooth = cosf(ang * 8.0f) > 0.25f ? r_out : r_in;
                    if (d <= r_disc) disc++;
                    if (d <= tooth && d >= r_hole) gear++;
                }
            /* disc black at 55%, gear white on top; premultiplied */
            a = (unsigned)(disc * 140 / 16);
            wv = (unsigned)(gear * 255 / 16);
            a = wv + a * (255 - wv) / 255;
            if (s_gear_r.left + x < 0 || s_gear_r.left + x >= w || s_gear_r.top + y >= h) continue;
            px[(size_t)(s_gear_r.top + y) * w + s_gear_r.left + x] = (a << 24) | (wv << 16) | (wv << 8) | wv;
        }
}

/* Linux: the game window's SDL events (d3d11_backend.c), first. scale: the
 * window's pixels per SDL coordinate. Returns 1 when the event is the
 * menu's; keys are always taken (keyboard play presses the toolkit's). */
int am_overlay_sdl_event(const SDL_Event *ev, float scale)
{
    int handled = 0;
    if (!s_inited) return 0;
#ifdef __ANDROID__
    if (s_mode == MODE_TOUCH) {                     /* the editor has the fingers, not the mouse made of them */
        if (ev->type == SDL_EVENT_FINGER_DOWN || ev->type == SDL_EVENT_FINGER_MOTION ||
            ev->type == SDL_EVENT_FINGER_UP || ev->type == SDL_EVENT_FINGER_CANCELED) {
            int w = 0, h = 0;
            am_d3d11_window_pixels(&w, &h);
            EnterCriticalSection(&s_lock);
            if (w > 0 && h > 0) touch_finger(ev, w, h);
            LeaveCriticalSection(&s_lock);
            return 1;
        }
        if (ev->type >= SDL_EVENT_MOUSE_MOTION && ev->type <= SDL_EVENT_MOUSE_WHEEL) return 1;
    }
#endif
    switch (ev->type) {
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        keys_release_all();
        return 0;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        int vk;
#ifdef __ANDROID__
        if (ev->key.scancode == SDL_SCANCODE_AC_BACK) {     /* Android's Back: opens the settings, and closes them */
            if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat) {
                EnterCriticalSection(&s_lock);
                on_key(s_mode == MODE_NONE ? VK_F1 : VK_ESCAPE, 1, 0, 0, 0);
                on_key(s_mode == MODE_NONE ? VK_ESCAPE : VK_F1, 0, 0, 0, 0);
                LeaveCriticalSection(&s_lock);
            }
            return 1;
        }
#endif
        vk = xbox_InputSdlKeyToSideVk((int)ev->key.key);
        if (!vk) vk = xbox_InputSdlKeyToVk((int)ev->key.key);
        if (!vk && !am_typing()) return 1;       /* no button's key; in a name it may be a letter */
        EnterCriticalSection(&s_lock);
        on_key(vk, ev->type == SDL_EVENT_KEY_DOWN, ev->key.repeat,
               ev->key.key == SDLK_F4 && (ev->key.mod & SDL_KMOD_ALT),
               ev->key.mod & (SDL_KMOD_CTRL | SDL_KMOD_LALT) ? 0
                   : (int)SDL_GetKeyFromScancode(ev->key.scancode, ev->key.mod, false));
        LeaveCriticalSection(&s_lock);
        return 1;
    }
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL: {
        UINT m;
        float x, y;
        int wheel = 0;
        if (s_touch_swallow && ev->motion.which == SDL_TOUCH_MOUSEID) return 1;
        if (s_mode == MODE_NONE) return 0;
        if (ev->type == SDL_EVENT_MOUSE_MOTION) { m = WM_MOUSEMOVE; x = ev->motion.x; y = ev->motion.y; }
        else if (ev->type == SDL_EVENT_MOUSE_WHEEL) {
            m = WM_MOUSEWHEEL; x = ev->wheel.mouse_x; y = ev->wheel.mouse_y;
            wheel = ev->wheel.y > 0 ? 1 : -1;
        } else {
            int dn = ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN, right = ev->button.button == SDL_BUTTON_RIGHT;
            m = right ? (dn ? WM_RBUTTONDOWN : WM_RBUTTONUP) : (dn ? WM_LBUTTONDOWN : WM_LBUTTONUP);
            x = ev->button.x; y = ev->button.y;
        }
        EnterCriticalSection(&s_lock);
        on_mouse(m, (int)(x * scale), (int)(y * scale), wheel);
        LeaveCriticalSection(&s_lock);
        handled = 1;
        break;
    }
    case SDL_EVENT_FINGER_DOWN: {
        int w = 0, h = 0;
        POINT p;
#ifdef __ANDROID__
        int touched;
        extern int am_touch_shown(void);
#endif
        if (s_mode != MODE_NONE) return 0;          /* the menus take taps as clicks */
        am_d3d11_window_pixels(&w, &h);
        if (w <= 0 || h <= 0) return 0;
#ifdef __ANDROID__
        touched = am_touch_event(ev, w, h);         /* the on-screen controls, the gear one of them */
        if (am_touch_shown()) am_prompts_used_touch();
        switch (touched) {
        case 2:
            am_touch_release();
            EnterCriticalSection(&s_lock);
            s_touch_swallow = 1;
            open_mode(MODE_SET);
            LeaveCriticalSection(&s_lock);
            return 1;
        case 1: return 1;
        }
#endif
        p.x = (int)(ev->tfinger.x * w); p.y = (int)(ev->tfinger.y * h);
        EnterCriticalSection(&s_lock);
        gear_place(w, h);
        if (gear_visible() && PtInRect(&s_gear_hit, p)) {
            s_gear_until = 0;
            s_touch_swallow = 1;
            open_mode(MODE_SET);
        } else {
            s_gear_until = GetTickCount() + GEAR_MS;
            if (!s_gear_until) s_gear_until = 1;
        }
        LeaveCriticalSection(&s_lock);
        return 1;
    }
#ifdef __ANDROID__
    case SDL_EVENT_FINGER_MOTION: {
        int w = 0, h = 0;
        am_d3d11_window_pixels(&w, &h);
        return s_mode == MODE_NONE && w > 0 && am_touch_event(ev, w, h);
    }
#endif
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
#ifdef __ANDROID__
        {
            int w = 0, h = 0;
            am_d3d11_window_pixels(&w, &h);
            if (w > 0) am_touch_event(ev, w, h);
        }
#endif
        s_touch_swallow = 0;
        return 0;
    }
    return handled;
}
#endif

/* ---- the overlay's own thread ------------------------------------------------------ */

/* What the wheel has for each button, as the wheel buttons page numbers them. */
static void wheel_prompts(void)
{
    static const signed char FOR[11][2] = { { -1, -1 }, { AM_WB_OK, AM_WB_GAS }, { AM_WB_BACK, AM_WB_EBRAKE }, { AM_WB_X, AM_WB_BRAKE },
        { AM_WB_HAZARD, -1 }, { AM_WB_LT, AM_WB_DOWNSHIFT }, { AM_WB_RT, AM_WB_UPSHIFT }, { AM_WB_VIEW, -1 }, { AM_WB_REAR, -1 },
        { AM_WB_START, -1 }, { AM_WB_HORN, -1 } };          /* AM_PB_* */
    static const char *const DIR[4] = { "Up", "Right", "Down", "Left" };
    const AmWheelUi *ui = am_wheel_ui();
    const char *type = getenv("AM_WHEEL_TYPE");
    int c = type && (type[0] == 'c' || type[0] == 'C'), b, k, i;     /* the game's type C: gas and brake on the triggers */
    AmPromptWheel p;
    memset(&p, 0, sizeof p);
    for (b = 1; ui && b < 11; b++)
        for (k = 0; k < 2 && !p.s[b][0]; k++) {
            AmWheelBind in;
            int w = FOR[b][k], n;
            if (c && k) w = b == AM_PB_L ? AM_WB_BRAKE : b == AM_PB_R ? AM_WB_GAS : b == AM_PB_A ? AM_WB_DOWNSHIFT : b == AM_PB_B ? w : -1;
            n = w < 0 ? 0 : ui->get(w, &in);
            for (i = 0; i < n && i < 2 && !p.s[b][0]; i++) {
                if (in.other[i] < 0) continue;
                if (in.kind[i] == AM_WK_BUTTON) snprintf(p.s[b], sizeof p.s[b], "%d", in.n[i]);
                else if (in.kind[i] == AM_WK_HAT) snprintf(p.s[b], sizeof p.s[b], "%s", DIR[in.dir[i] & 3]);
                else if (w == AM_WB_GAS) strcpy(p.s[b], "Gas");
                else if (w == AM_WB_BRAKE) strcpy(p.s[b], "Brake");
            }
        }
    am_prompts_wheel(&p);
    EnterCriticalSection(&s_lock);
    am_ui_wheel(p.s[AM_PB_A], p.s[AM_PB_B]);
    LeaveCriticalSection(&s_lock);
}

/* Which device the player uses, for the button symbols (am_prompts.c): the one pressed last. */
static void poll_device(void)
{
    static WORD wheel_was;
    static int now = -1;
    WORD w = (WORD)am_wheel_menu_bits();
    double steer, gas, brake;
#ifdef AM_INPUT_SDL3
    extern int sdl3pad_last_used(unsigned long long *ns, unsigned *id);      /* the toolkit's pad reader */
    static unsigned long long at;
    static int first = 1;
    static int style;
    unsigned long long ns = 0;
    unsigned id = 0;
    int type = sdl3pad_last_used(&ns, &id), change = 0;
#ifdef __ANDROID__
    if (id) {                    /* a handheld's own is always "Xbox": the system's setting says how it is laid out */
        extern int am_android_pad_style(unsigned id);
        static int retro = -1, pause;
        static unsigned of;
        if (id != of || pause-- <= 0) {
            int was = id == of ? retro : -1;
            retro = am_android_pad_style(id);
            of = id;
            pause = 30;
            if (retro != was) fprintf(stderr, "[PROMPTS] handheld's button layout: %s\n", retro < 0 ? "unknown" : retro ? "Nintendo" : "Xbox");
        }
        if (retro > 0) type = AM_PAD_RETRO;
    }
#endif
    if (!first && type >= 0 && type != style && ns == at) change = 1;
    style = type;
    if (change) am_prompts_pad_style(type);
    if (type >= 0 && (first || ns != at)) { am_prompts_used_pad(type); first = 0; }   /* plugged in counts, until something is pressed */
    at = ns;
#else
    static DWORD packet;
    XINPUT_STATE st;
    if (PAD_GET(0, &st) == ERROR_SUCCESS && st.dwPacketNumber != packet) { packet = st.dwPacketNumber; am_prompts_used_pad(0); }
#endif
    if ((w & ~wheel_was) || (am_wheel_drive(&steer, &gas, &brake) && (gas > 0.5 || brake > 0.5))) {
        wheel_prompts();
        am_prompts_used_wheel();
    }
    wheel_was = w;
    am_prompts_tick();
    if (now != am_prompts_now()) { now = am_prompts_now(); InterlockedExchange(&s_dirty, 1); }
}

static void poll_pad(void)
{
    static WORD prev;
    static int unblock = 1;
    XINPUT_STATE st;
    WORD b = 0, press;
    if (InterlockedExchange(&s_pad_let_go, 0)) unblock = 1;
    poll_device();
    memset(&st, 0, sizeof st);
    if (PAD_GET(0, &st) == ERROR_SUCCESS) {
        b = st.Gamepad.wButtons;
        if (st.Gamepad.sThumbLY > 20000) b |= 0x0001;
        if (st.Gamepad.sThumbLY < -20000) b |= 0x0002;
        if (st.Gamepad.sThumbLX < -20000) b |= 0x0004;
        if (st.Gamepad.sThumbLX > 20000) b |= 0x0008;
    }
    b |= (WORD)am_wheel_menu_bits();                  /* a racing wheel's d-pad and buttons */
    press = (WORD)(b & ~prev);
    prev = b;
    if (unblock) { if (!b) unblock = 0; return; }     /* buttons still held from before */
    EnterCriticalSection(&s_lock);
    if ((b & XINPUT_GAMEPAD_BACK) && (press & XINPUT_GAMEPAD_START) && !(s_mode == MODE_SET && am_menu_listening())) {
        if (s_mode == MODE_SET) close_menu(); else open_mode(MODE_SET);
        unblock = 1;
    } else if (s_mode == MODE_QUIT) {
        if (press & 0x000C) s_quit_yes = !s_quit_yes;
        if (press & XINPUT_GAMEPAD_A) { if (s_quit_yes) prompt_yes(); close_menu(); unblock = 1; }
        if (press & XINPUT_GAMEPAD_B) { close_menu(); unblock = 1; }
    } else if (s_mode == MODE_TOUCH) {
        if (press & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B)) { close_menu(); unblock = 1; }
    } else if (s_mode == MODE_SET) {
        am_menu_pad(press, b);
        if (s_mode == MODE_NONE) unblock = 1;          /* B closed it */
        else if (am_menu_tick()) InterlockedExchange(&s_dirty, 1);
    }
    if (press) InterlockedExchange(&s_dirty, 1);
    LeaveCriticalSection(&s_lock);
}

#ifdef _WIN32
static LRESULT CALLBACK overlay_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_TIMER) {
        static DWORD last_paint;
        static int shown;
        poll_pad();
        if (s_mode != MODE_NONE) {
            layout();
            if (!shown) { ShowWindow(s_hwnd, SW_SHOWNOACTIVATE); shown = 1; InterlockedExchange(&s_dirty, 1); }
            if (InterlockedExchange(&s_dirty, 0) || GetTickCount() - last_paint > 250) {
                paint();
                last_paint = GetTickCount();
            }
        } else if (shown) {
            ShowWindow(s_hwnd, SW_HIDE);
            shown = 0;
        }
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static DWORD WINAPI overlay_thread(LPVOID unused)
{
    WNDCLASSA wc;
    MSG msg;
    (void)unused;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = overlay_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "AMMenuOverlay";
    RegisterClassA(&wc);
    s_hwnd = CreateWindowExA(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW,
                             "AMMenuOverlay", "Auto Modellista menu", WS_POPUP, 0, 0, 64, 64,
                             s_game, NULL, wc.hInstance, NULL);
    if (!s_hwnd) {
        fprintf(stderr, "[MENU] cannot create the menu window (%lu)\n", (unsigned long)GetLastError());
        return 0;
    }
    SetTimer(s_hwnd, 1, 16, NULL);
    fprintf(stderr, "[MENU] ready: Esc quit, F1 (or BACK + START) settings\n");
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}
#else
/* Linux: the menu drawn into a picture at the window's size, handed to the
 * renderer, which puts it over the game (and shows it while paused). */
static void paint_linux(void)
{
    BITMAPINFO bi;
    unsigned int *px = NULL;
    HDC mem;
    HBITMAP bm;
    int w = 0, h = 0, mode = (int)s_mode;
    am_d3d11_window_pixels(&w, &h);
    if (mode == MODE_NONE || w <= 0 || h <= 0) return;
    mem = CreateCompatibleDC(NULL);
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    bm = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    if (!bm || !px) { DeleteDC(mem); return; }
    SelectObject(mem, bm);
    EnterCriticalSection(&s_lock);
    if (mode == MODE_SET) {
        int i;
        am_menu_draw(mem, w, h);
        for (i = 0; i < w * h; i++) px[i] |= 0xFF000000u;
    } else {
        RECT box;
        int x, y;
        unsigned int dim = 0xA0000000u;
#ifdef __ANDROID__
        if (mode == MODE_TOUCH) { draw_touch(mem, w, h, &box); dim = 0x60000000u; }
        else
#endif
        draw_quit(mem, w, h, &box);
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                unsigned int *p = &px[(size_t)y * w + x];
                if (x >= box.left && x < box.right && y >= box.top && y < box.bottom) *p |= 0xFF000000u;
                else *p = dim;
            }
    }
    LeaveCriticalSection(&s_lock);
    am_d3d11_overlay_set(px, w, h);
    DeleteObject(bm);
    DeleteDC(mem);
}

static DWORD WINAPI overlay_thread(LPVOID unused)
{
    DWORD last_paint = 0;
    int shown = 0, lw = 0, lh = 0;
    (void)unused;
#ifdef __ANDROID__
    { extern void am_android_fast(void); am_android_fast(); }   /* a slow repaint misses short presses */
#endif
    fprintf(stderr, "[MENU] ready: Esc quit, F1 (or BACK + START) settings\n");
    for (;;) {
        Sleep(16);
        while (s_away) Sleep(100);
        poll_pad();
        if (s_mode != MODE_NONE) {
            int w = 0, h = 0;
            am_d3d11_window_pixels(&w, &h);
            if (!shown || w != lw || h != lh) { shown = 1; lw = w; lh = h; InterlockedExchange(&s_dirty, 1); }
            if (InterlockedExchange(&s_dirty, 0) || GetTickCount() - last_paint > 250) {
                paint_linux();
                last_paint = GetTickCount();
            }
        } else if (gear_visible()) {
            int w = 0, h = 0;
            am_d3d11_window_pixels(&w, &h);
            if (shown != 2 || w != lw || h != lh) {         /* drawn once; it stays until it times out */
                unsigned int *px = w > 0 && h > 0 ? (unsigned int *)calloc((size_t)w * h, 4) : NULL;
                if (px) {
                    EnterCriticalSection(&s_lock);
                    gear_draw(px, w, h);
                    LeaveCriticalSection(&s_lock);
                    am_d3d11_overlay_set(px, w, h);
                    free(px);
                }
                shown = 2; lw = w; lh = h;
            }
        } else if (shown) {
            am_d3d11_overlay_set(NULL, 0, 0);
            shown = 0;
        }
    }
    return 0;
}
#endif

/* d3d11_backend.c, once its window exists (on the GPU model's thread). */
void am_overlay_start(HWND game)
{
    AmMenuHost host;
    if (s_inited) return;
    InitializeCriticalSection(&s_lock);
    s_game = game;
    memset(&host, 0, sizeof host);
    host.in_game = 1;
    host.apply = host_apply;
    host.keys_changed = host_keys;
    host.close = close_menu;
    host.quit = host_quit;
    host.tex_info = host_tex_info;
    host.tex_go = am_texjob_go;
    host.prompts = host_prompts;
    host.swapped = host_swapped;
    host.insignia = host_insignia;
    host.insignia_done = getenv("RECOMP_XBOX_EEPROM") != NULL;
    {
        extern const char *am_music_now(char *buf, size_t n);
        host.music_now = am_music_now;
        host.wheel_ui = am_wheel_ui;
#ifdef AM_INPUT_SDL3
        host.gyro_now = am_gyro_now;
#endif
    }
#ifdef __ANDROID__
    {
        extern void am_android_report(void);
        host.report = am_android_report;
    }
    host.touch_edit = host_touch;
#endif
    am_menu_init(&host);
    am_keys_load(&s_keys);
    s_kb_on = am_opt_get(OPT_KEYBOARD, 1) == 0;
    s_unlock = am_opt_get(OPT_UNLOCK, 1) == 0;
    am_autosave_set(am_opt_get(OPT_AUTOSAVE, 1) == 1);
    am_ps2h_set(am_opt_get(OPT_HANDLING, 1) == 0);
    am_triggers_set(am_opt_get(OPT_TRIGGERS, 1) != 0);
    swap_buttons(am_opt_get(OPT_SWAP, 1));
    am_prompts_choice(am_opt_get(OPT_PROMPTS, 1));
    gyro_apply(1);
    am_prompts_keys(&s_keys);
    xbox_executor_idle_hook = idle_pump;
    s_inited = 1;
    CloseHandle(CreateThread(NULL, 0, overlay_thread, NULL, 0, NULL));
}
