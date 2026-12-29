/*
 * config_main.c -- Config.exe: the game's settings menu (am_menu.c) in a
 * window of its own, for changing things before starting the game. Same
 * pages, same look and the same automodellista.ini as the in-game F1 menu.
 * "play" starts automodellista_recomp.exe from this folder.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "am_menu.h"
#include "am_texjob.h"

static HWND s_wnd;

static void cfg_close(void) { if (s_wnd) PostMessageA(s_wnd, WM_CLOSE, 0, 0); }

static void cfg_play(void)
{
    char exe[MAX_PATH], dir[MAX_PATH], *slash;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    GetModuleFileNameA(NULL, dir, sizeof dir);
    slash = strrchr(dir, '\\');
    if (slash) *slash = 0;
    snprintf(exe, sizeof exe, "%s\\automodellista_recomp.exe", dir);
    am_texjob_shutdown();                /* a texture download stops (what came is kept) */
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(exe, NULL, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        cfg_close();
    } else
        MessageBoxA(s_wnd, "automodellista_recomp.exe was not found next to Config.exe.",
                    "Auto Modellista Config", MB_OK | MB_ICONWARNING);
}

/* The XBOX LIVE page: Setup Insignia.exe, beside this program. */
static void cfg_insignia(void)
{
    char exe[MAX_PATH + 32], cmd[MAX_PATH + 40], dir[MAX_PATH], *slash;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    GetModuleFileNameA(NULL, dir, sizeof dir);
    slash = strrchr(dir, '\\');
    if (slash) *slash = 0;
    snprintf(exe, sizeof exe, "%s\\Setup Insignia.exe", dir);
    snprintf(cmd, sizeof cmd, "\"%s\"", exe);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        cfg_close();
    } else
        MessageBoxA(s_wnd, "Setup Insignia.exe was not found next to Config.exe.",
                    "Auto Modellista Config", MB_OK | MB_ICONWARNING);
}

static void paint(HWND h)
{
    PAINTSTRUCT ps;
    RECT cr;
    HDC dc = BeginPaint(h, &ps), mem;
    HBITMAP bm, old;
    GetClientRect(h, &cr);
    mem = CreateCompatibleDC(dc);
    bm = CreateCompatibleBitmap(dc, cr.right, cr.bottom);
    old = SelectObject(mem, bm);
    am_menu_draw(mem, cr.right, cr.bottom);
    BitBlt(dc, 0, 0, cr.right, cr.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bm);
    DeleteDC(mem);
    EndPaint(h, &ps);
}

static int side_vk(WPARAM vk, LPARAM l)
{
    int ext = (int)((l >> 24) & 1);
    if (vk == VK_SHIFT)
        return MapVirtualKeyA((UINT)((l >> 16) & 0xFF), MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? VK_RSHIFT : VK_LSHIFT;
    if (vk == VK_CONTROL) return ext ? VK_RCONTROL : VK_LCONTROL;
    if (vk == VK_MENU) return ext ? VK_RMENU : VK_LMENU;
    return (int)vk;
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_PAINT: paint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: InvalidateRect(h, NULL, FALSE); return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        mm->ptMinTrackSize.x = 720; mm->ptMinTrackSize.y = 520;
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (m == WM_SYSKEYDOWN && w == VK_F4) break;
        if (w == VK_ESCAPE && !am_menu_listening()) { cfg_close(); return 0; }
        am_menu_key(side_vk(w, l));
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_LBUTTONDBLCLK:
        if (am_menu_mouse(m == WM_LBUTTONDBLCLK ? WM_LBUTTONDOWN : m, (short)LOWORD(l), (short)HIWORD(l), 0))
            InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        if (am_menu_mouse(m, 0, 0, GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1)) InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_TIMER: {                     /* the TEXTURES page follows the installer */
        static int was_busy;
        int busy = am_texjob_busy();
        if (busy || was_busy) InvalidateRect(h, NULL, FALSE);
        was_busy = busy;
        return 0;
    }
    case WM_DESTROY: am_texjob_shutdown(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc;
    AmMenuHost host;
    MSG msg;
    RECT r = { 0, 0, 960, 640 };
    (void)prev; (void)cmd;
    SetProcessDPIAware();
    memset(&host, 0, sizeof host);
    host.close = cfg_close;
    host.play = cfg_play;
    host.tex_info = am_texjob_info;
    host.tex_go = am_texjob_go;
    host.insignia = cfg_insignia;
    am_texjob_init();
    am_menu_init(&host);
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    wc.lpszClassName = "AMConfig";
    wc.style = CS_DBLCLKS;
    RegisterClassA(&wc);
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    s_wnd = CreateWindowA("AMConfig", "Auto Modellista Config", WS_OVERLAPPEDWINDOW,
                          CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    if (!s_wnd) return 1;
    ShowWindow(s_wnd, show);
    SetTimer(s_wnd, 1, 250, NULL);
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}
