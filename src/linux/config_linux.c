/*
 * config_linux.c -- the Linux Config: the game's settings menu (am_menu.c) in
 * an SDL3 window of its own, for changing things before starting the game.
 * Same pages, same look and the same automodellista.ini as the in-game F1
 * menu; the Windows build's is src/config_main.c. "play" starts
 * automodellista_recomp from this folder.
 *
 * The menu draws with GDI calls; src/linux/am_gdi.c answers them into a
 * 32-bit DIB, which goes to the window through an SDL texture.
 */
#include <windows.h>
#include <SDL3/SDL.h>
#include "am_deck_keys.h"
#include "am_icon.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "am_menu.h"
#include "am_texjob.h"

static SDL_Window *s_win;
static int s_quit;

static void cfg_close(void) { s_quit = 1; }

static void cfg_play(void)
{
    char dir[PATH_MAX], exe[PATH_MAX + 32], *slash;
    ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);
    if (n <= 0) return;
    dir[n] = 0;
    slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    snprintf(exe, sizeof exe, "%s/automodellista_recomp", dir);
    if (access(exe, X_OK) != 0) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Auto Modellista Config",
                                 "automodellista_recomp was not found next to Config.", s_win);
        return;
    }
    am_texjob_shutdown();              /* a texture download stops (what came is kept) */
    SDL_DestroyWindow(s_win);          /* the game takes the screen; this program ends */
    SDL_Quit();
    if (chdir(dir) != 0) _exit(1);
    execl(exe, exe, (char *)NULL);
    _exit(1);
}

/* The XBOX LIVE page: Setup Insignia, beside this program. */
static void cfg_insignia(void)
{
    char dir[PATH_MAX], exe[PATH_MAX + 32], *slash;
    ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);
    if (n <= 0) return;
    dir[n] = 0;
    slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    snprintf(exe, sizeof exe, "%s/setup_insignia", dir);
    if (access(exe, X_OK) != 0) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Auto Modellista Config",
                                 "setup_insignia was not found next to Config.", s_win);
        return;
    }
    am_texjob_shutdown();              /* a texture download stops (what came is kept) */
    SDL_DestroyWindow(s_win);          /* setup takes the screen; this program ends */
    SDL_Quit();
    if (chdir(dir) != 0) _exit(1);
    execl(exe, exe, (char *)NULL);
    _exit(1);
}

/* The Win32 virtual key the menu expects for an SDL key (am_config.c names them). */
static int sdl_vk(SDL_Keycode k, SDL_Scancode sc)
{
    if (k >= 'a' && k <= 'z') return (int)(k - 'a' + 'A');
    if (k >= '0' && k <= '9') return (int)k;
    if (k >= SDLK_F1 && k <= SDLK_F12) return VK_F1 + (int)(k - SDLK_F1);
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) return VK_NUMPAD1 + (int)(sc - SDL_SCANCODE_KP_1);
    switch (k) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return VK_RETURN;
    case SDLK_ESCAPE: return VK_ESCAPE;
    case SDLK_SPACE: return VK_SPACE;
    case SDLK_BACKSPACE: return VK_BACK;
    case SDLK_TAB: return VK_TAB;
    case SDLK_UP: return VK_UP;
    case SDLK_DOWN: return VK_DOWN;
    case SDLK_LEFT: return VK_LEFT;
    case SDLK_RIGHT: return VK_RIGHT;
    case SDLK_INSERT: return VK_INSERT;
    case SDLK_DELETE: return VK_DELETE;
    case SDLK_HOME: return VK_HOME;
    case SDLK_END: return VK_END;
    case SDLK_PAGEUP: return VK_PRIOR;
    case SDLK_PAGEDOWN: return VK_NEXT;
    case SDLK_LSHIFT: return VK_LSHIFT;
    case SDLK_RSHIFT: return VK_RSHIFT;
    case SDLK_LCTRL: return VK_LCONTROL;
    case SDLK_RCTRL: return VK_RCONTROL;
    case SDLK_LALT: return VK_LMENU;
    case SDLK_RALT: return VK_RMENU;
    case SDLK_CAPSLOCK: return VK_CAPITAL;
    case SDLK_KP_0: return VK_NUMPAD0;
    case SDLK_KP_PLUS: return VK_ADD;
    case SDLK_KP_MINUS: return VK_SUBTRACT;
    case SDLK_KP_MULTIPLY: return VK_MULTIPLY;
    case SDLK_KP_DIVIDE: return VK_DIVIDE;
    case SDLK_KP_PERIOD: return VK_DECIMAL;
    case SDLK_SEMICOLON: return VK_OEM_1;
    case SDLK_EQUALS: return VK_OEM_PLUS;
    case SDLK_COMMA: return VK_OEM_COMMA;
    case SDLK_MINUS: return VK_OEM_MINUS;
    case SDLK_PERIOD: return VK_OEM_PERIOD;
    case SDLK_SLASH: return VK_OEM_2;
    case SDLK_GRAVE: return VK_OEM_3;
    case SDLK_LEFTBRACKET: return VK_OEM_4;
    case SDLK_BACKSLASH: return VK_OEM_5;
    case SDLK_RIGHTBRACKET: return VK_OEM_6;
    case SDLK_APOSTROPHE: return VK_OEM_7;
    default: return 0;
    }
}

/* The menu in a DIB the window's pixel size, then onto the window. */
static void paint(SDL_Renderer *r, SDL_Texture **tex, int *tw, int *th)
{
    int w = 0, h = 0, bw, bh;
    HDC dc;
    HBITMAP bm, old;
    BITMAPINFO bi;
    void *bits = NULL;
    SDL_GetWindowSizeInPixels(s_win, &w, &h);
    if (w <= 0 || h <= 0) return;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(NULL);
    bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bm) { DeleteDC(dc); return; }
    old = (HBITMAP)SelectObject(dc, bm);
    am_menu_draw(dc, w, h);
    {
        uint32_t *px = am_gdi_bits(dc, &bw, &bh);
        if (!*tex || *tw != w || *th != h) {
            if (*tex) SDL_DestroyTexture(*tex);
            *tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
            *tw = w; *th = h;
        }
        if (*tex && px) SDL_UpdateTexture(*tex, NULL, px, bw * 4);
    }
    SelectObject(dc, old);
    DeleteObject(bm);
    DeleteDC(dc);
    SDL_RenderClear(r);
    if (*tex) SDL_RenderTexture(r, *tex, NULL, NULL);
    SDL_RenderPresent(r);
}

/* one event (after the Steam Deck filter, am_deck_keys.c) */
struct cfg_ctx { int *dirty; float scale; };
static void cfg_event(const SDL_Event *ev, void *ctxp)
{
    struct cfg_ctx *ctx = ctxp;
    int *dirty = ctx->dirty;
    float scale = ctx->scale;
    switch (ev->type) {
    case SDL_EVENT_QUIT:
        s_quit = 1;
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_EXPOSED:
        *dirty = 1;
        break;
    case SDL_EVENT_KEY_DOWN: {
        int vk = sdl_vk(ev->key.key, ev->key.scancode);
        if (!vk) break;
        if (vk == VK_ESCAPE && !am_menu_listening()) { s_quit = 1; break; }
        am_menu_key(vk);
        *dirty = 1;
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
        if (am_menu_mouse(WM_MOUSEMOVE, (int)(ev->motion.x * scale), (int)(ev->motion.y * scale), 0)) *dirty = 1;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (am_menu_mouse(ev->button.button == SDL_BUTTON_RIGHT ? WM_RBUTTONDOWN : WM_LBUTTONDOWN,
                          (int)(ev->button.x * scale), (int)(ev->button.y * scale), 0)) *dirty = 1;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (ev->wheel.y != 0 && am_menu_mouse(WM_MOUSEWHEEL, 0, 0, ev->wheel.y > 0 ? 1 : -1)) *dirty = 1;
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        SDL_OpenGamepad(ev->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        /* a pad works the menu as in the game (Steam Deck): XInput's bits, am_menu_pad */
        static const struct { int b; WORD bit; } map[] = {
            { SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001 }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002 },
            { SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004 }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008 },
            { SDL_GAMEPAD_BUTTON_SOUTH, 0x1000 }, { SDL_GAMEPAD_BUTTON_EAST, 0x2000 },
        };
        static WORD held;
        size_t i;
        for (i = 0; i < sizeof map / sizeof map[0]; i++)
            if (map[i].b == ev->gbutton.button) {
                if (ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                    held |= map[i].bit;
                    am_menu_pad(map[i].bit, held);
                } else
                    held &= (WORD)~map[i].bit;
                *dirty = 1;
            }
        if (ev->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            if (ev->gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) { am_menu_key(VK_PRIOR); *dirty = 1; }
            if (ev->gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) { am_menu_key(VK_NEXT); *dirty = 1; }
        }
        break;
    }
    default:
        break;
    }
}

int main(int argc, char **argv)
{
    AmMenuHost host;
    SDL_Renderer *r;
    SDL_Texture *tex = NULL;
    int tw = 0, th = 0, dirty = 1;
    (void)argc; (void)argv;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "Config: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    s_win = SDL_CreateWindow("Auto Modellista Config", 960, 640, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!s_win) {
        fprintf(stderr, "Config: no window: %s\n", SDL_GetError());
        return 1;
    }
    am_set_window_icon(s_win);
    SDL_SetWindowMinimumSize(s_win, 720, 520);
    r = SDL_CreateRenderer(s_win, NULL);
    if (!r) {
        fprintf(stderr, "Config: no renderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(r, 1);
    memset(&host, 0, sizeof host);
    host.close = cfg_close;
    host.play = cfg_play;
    host.tex_info = am_texjob_info;
    host.tex_go = am_texjob_go;
    host.insignia = cfg_insignia;
    am_texjob_init();
    am_menu_init(&host);
    while (!s_quit) {
        SDL_Event ev;
        struct cfg_ctx ctx;
        float scale = SDL_GetWindowPixelDensity(s_win);
        if (scale <= 0) scale = 1;
        ctx.dirty = &dirty;
        ctx.scale = scale;
        if (!dirty && !SDL_WaitEventTimeout(NULL, am_deck_wait_ms(250))) { dirty = 1; am_deck_flush(cfg_event, &ctx); continue; }   /* a blinking cursor */
        if (dirty) { paint(r, &tex, &tw, &th); dirty = 0; }
        while (SDL_PollEvent(&ev))
            if (!am_deck_filter(&ev)) cfg_event(&ev, &ctx);
        am_deck_flush(cfg_event, &ctx);     /* Steam Deck: keys that were not Steam's copies */
    }
    am_texjob_shutdown();
    if (tex) SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(r);
    SDL_DestroyWindow(s_win);
    SDL_Quit();
    return 0;
}
