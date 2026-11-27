/*
 * setup_compat.h -- what Insignia Setup (adapted from Halo2-Insig) needs from
 * its old project, for Auto Modellista: where the install keeps its data and
 * game files, and a small GDI look (deep blue, chamfered panels).
 *
 * Layout, as the game reads it (src/main.c), all beside the exe:
 *   <install>\automodellista_recomp.exe, Setup Insignia.exe
 *   <install>\SaveData\             saves, Identity\, DiskConfig.bin
 *                                    ([game] saves= in automodellista.ini moves it)
 *   the game files                   [game] dir= in automodellista.ini, else
 *                                    <install>\game\, else a development
 *                                    checkout's game_files\ above build\Release
 */
#ifndef AM_SETUP_COMPAT_H
#define AM_SETUP_COMPAT_H
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int am_exists(const char *p) { return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES; }

/* The data folder's name relative to the install (or absolute, from the ini). */
static const char *h2_data_name(void)
{
    static char name[MAX_PATH];
    if (!name[0]) {
        char ini[MAX_PATH], *sl;
        strcpy_s(name, sizeof name, "SaveData");
        if (GetModuleFileNameA(NULL, ini, sizeof ini) && (sl = strrchr(ini, '\\')) != NULL) {
            strcpy_s(sl + 1, ini + sizeof ini - (sl + 1), "automodellista.ini");
            GetPrivateProfileStringA("game", "saves", "SaveData", name, sizeof name, ini);
        }
    }
    return name;
}

static void h2_data_path(const char *root, const char *rel, char *out, size_t n)
{
    const char *d = h2_data_name();
    int abs = (d[0] && d[1] == ':') || d[0] == '\\';
    if (abs) {
        if (rel && *rel) snprintf(out, n, "%s\\%s", d, rel); else snprintf(out, n, "%s", d);
    } else {
        if (rel && *rel) snprintf(out, n, "%s\\%s\\%s", root, d, rel); else snprintf(out, n, "%s\\%s", root, d);
    }
}

static void h2_bin_path(const char *root, const char *program, char *out, size_t n)
{
    snprintf(out, n, "%s\\%s", root, program);
}

/* The game's default.xbe, as the game finds its folder (src/main.c). */
static void am_xbe_path(const char *root, char *out, size_t n)
{
    char ini[MAX_PATH], dir[MAX_PATH];
    int up;
    snprintf(ini, sizeof ini, "%s\\automodellista.ini", root);
    GetPrivateProfileStringA("game", "dir", "", dir, sizeof dir, ini);
    if (dir[0]) { snprintf(out, n, "%s\\default.xbe", dir); if (am_exists(out)) return; }
    snprintf(out, n, "%s\\game\\default.xbe", root);
    if (am_exists(out)) return;
    /* A development checkout: <repo>\build\Release\ -> <repo>\game_files\ */
    strcpy_s(dir, sizeof dir, root);
    for (up = 0; up < 3; up++) {
        char *sl = strrchr(dir, '\\');
        if (!sl) break;
        *sl = 0;
        snprintf(out, n, "%s\\game_files\\default.xbe", dir);
        if (am_exists(out)) return;
    }
    snprintf(out, n, "%s\\game\\default.xbe", root);
}

/* ---- look ---------------------------------------------------------------- */
typedef struct {
    float s;
    HFONT title, head, body, fine, key;
} UiFonts;

static HFONT am_font(int px, int weight)
{
    return CreateFontA(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
}

static void ui_fonts_make(UiFonts *f, float scale)
{
    f->s = scale;
    f->title = am_font((int)(34 * scale), FW_BOLD);
    f->head  = am_font((int)(19 * scale), FW_SEMIBOLD);
    f->body  = am_font((int)(17 * scale), FW_NORMAL);
    f->fine  = am_font((int)(14 * scale), FW_NORMAL);
    f->key   = am_font((int)(17 * scale), FW_BOLD);
}

static void ui_background(HDC dc, const RECT *r)
{
    int y, h = r->bottom - r->top;
    for (y = 0; y < h; y += 2) {
        RECT l = { r->left, r->top + y, r->right, r->top + y + 2 };
        int t = h ? y * 255 / h : 0;
        HBRUSH b = CreateSolidBrush(RGB(4 + t / 32, 18 + t / 12, 52 + t / 5));
        FillRect(dc, &l, b);
        DeleteObject(b);
    }
}

static void ui_chamfer(HDC dc, const RECT *r, int c, COLORREF fill, COLORREF border)
{
    POINT p[6];
    HBRUSH b = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
    p[0].x = r->left + c;  p[0].y = r->top;
    p[1].x = r->right - 1; p[1].y = r->top;
    p[2].x = r->right - 1; p[2].y = r->bottom - 1 - c;
    p[3].x = r->right - 1 - c; p[3].y = r->bottom - 1;
    p[4].x = r->left;      p[4].y = r->bottom - 1;
    p[5].x = r->left;      p[5].y = r->top + c;
    Polygon(dc, p, 6);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(pen);
}

static void ui_text(HDC dc, HFONT font, COLORREF color, const RECT *r, const char *s, UINT fmt)
{
    RECT t = *r;
    HGDIOBJ of = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextA(dc, s, -1, &t, fmt | DT_NOPREFIX);
    SelectObject(dc, of);
}

/* The title band; the extra arguments (tabs, legend) are Halo 2's and unused. */
static void ui_header(HDC dc, const UiFonts *f, const RECT *band, const char *title,
                      const char *const *tabs, int ntabs, int active, int tabs_focused,
                      int legend, RECT *tab_rects)
{
    RECT t = *band;
    (void)tabs; (void)ntabs; (void)active; (void)tabs_focused; (void)legend; (void)tab_rects;
    ui_chamfer(dc, band, 14, RGB(10, 40, 92), RGB(70, 140, 214));
    t.left += 20;
    ui_text(dc, f->title, RGB(242, 246, 251), &t, title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    t.right -= 20;
    ui_text(dc, f->fine, RGB(236, 214, 96), &t, "AUTO MODELLISTA  \xB7  XBOX LIVE (INSIGNIA)",
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

#endif
