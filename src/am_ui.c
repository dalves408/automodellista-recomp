/*
 * am_ui.c -- see am_ui.h. Plain GDI, so the same code draws Config.exe's
 * window and the game's menu overlay.
 */
#include <stdio.h>
#include <string.h>

#include "am_ui.h"

#define C_FRAME      RGB(98, 66, 160)       /* the options screens' purple */
#define C_FRAME_DK   RGB(58, 38, 112)
#define C_PANEL      RGB(238, 239, 245)
#define C_SCAN       RGB(226, 228, 238)
#define C_GHOST      RGB(229, 231, 240)
#define C_RING       RGB(162, 52, 60)
#define C_PILL       RGB(160, 166, 206)
#define C_PILL_HOV   RGB(178, 184, 222)
#define C_PILL_EDGE  RGB(36, 62, 140)
#define C_INSET      RGB(104, 114, 176)
#define C_INSET_SEL  RGB(38, 86, 172)
#define C_SHADOW     RGB(64, 70, 118)
#define C_TAG        RGB(36, 88, 166)
#define C_GREEN      RGB(34, 186, 60)
#define C_INFO       RGB(6, 12, 62)
#define C_INFO_LINE  RGB(46, 58, 128)

int am_px(const AmFonts *f, int v) { return (int)(v * f->s + 0.5f); }

static HFONT mkfont(int px, int weight, const char *face, int italic)
{
    return CreateFontA(-px, 0, 0, 0, weight, italic, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0,
                       CLEARTYPE_QUALITY, 0, face);
}

void am_fonts_make(AmFonts *f, float scale)
{
    if (scale < 0.45f) scale = 0.45f;
    f->s = scale;
    f->title = mkfont(am_px(f, 40), FW_BLACK, "Segoe UI Black", 0);
    f->tag = mkfont(am_px(f, 22), FW_BLACK, "Segoe UI Black", 0);
    f->row = mkfont(am_px(f, 19), FW_BLACK, "Segoe UI Black", 0);
    f->small = mkfont(am_px(f, 13), FW_BOLD, "Segoe UI", 0);
    f->head = mkfont(am_px(f, 21), FW_BOLD, "Bahnschrift Condensed", 0);
    f->info = mkfont(am_px(f, 16), FW_BOLD, "Consolas", 0);
    f->key = mkfont(am_px(f, 15), FW_BOLD, "Segoe UI", 0);
}

void am_fonts_free(AmFonts *f)
{
    DeleteObject(f->title); DeleteObject(f->tag); DeleteObject(f->row); DeleteObject(f->small);
    DeleteObject(f->head); DeleteObject(f->info); DeleteObject(f->key);
    memset(f, 0, sizeof *f);
}

/* Labels and values are UTF-8 (the language names are not ASCII):
 * drawn as UTF-16, whatever the PC's code page. */
static int utf16(const char *s, WCHAR *w, int cap)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, w, cap);
    if (n <= 0) { w[0] = 0; return 0; }
    return n - 1;
}

void am_ui_text(HDC dc, HFONT font, COLORREF c, const RECT *r, const char *s, UINT fmt)
{
    RECT t = *r;
    WCHAR w[256];
    int n = utf16(s, w, 256);
    HGDIOBJ o = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, w, n, &t, fmt | DT_NOPREFIX);
    SelectObject(dc, o);
}

/* White lettering with the game's dark drop shadow. */
static void shadow_text(HDC dc, const AmFonts *f, HFONT font, COLORREF c, const RECT *r, const char *s, UINT fmt)
{
    RECT sh = *r;
    int d = am_px(f, 2) < 1 ? 1 : am_px(f, 2);
    OffsetRect(&sh, d / 2 + 1, d);
    am_ui_text(dc, font, C_SHADOW, &sh, s, fmt);
    am_ui_text(dc, font, c, r, s, fmt);
}

static int text_w(HDC dc, HFONT font, const char *s)
{
    SIZE sz;
    WCHAR w[256];
    int n = utf16(s, w, 256);
    HGDIOBJ o = SelectObject(dc, font);
    GetTextExtentPoint32W(dc, w, n, &sz);
    SelectObject(dc, o);
    return sz.cx;
}

static void fill(HDC dc, int l, int t, int r, int b, COLORREF c)
{
    RECT rc;
    HBRUSH br = CreateSolidBrush(c);
    SetRect(&rc, l, t, r, b);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

static void round_rect(HDC dc, const RECT *r, int rad, COLORREF fillc, COLORREF edge, int width)
{
    HBRUSH br = CreateSolidBrush(fillc);
    HPEN pen = CreatePen(PS_INSIDEFRAME, width < 1 ? 1 : width, edge);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    RoundRect(dc, r->left, r->top, r->right, r->bottom, rad, rad);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(br); DeleteObject(pen);
}

static void circle(HDC dc, int cx, int cy, int rad, COLORREF fillc, COLORREF edge, int width)
{
    HBRUSH br = CreateSolidBrush(fillc);
    HPEN pen = CreatePen(PS_SOLID, width < 1 ? 1 : width, edge);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    Ellipse(dc, cx - rad, cy - rad, cx + rad, cy + rad);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(br); DeleteObject(pen);
}

static void tri(HDC dc, int cx, int cy, int s, int dir, COLORREF c)
{
    POINT p[3];
    HBRUSH b = CreateSolidBrush(c);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
    p[0].x = cx + dir * s; p[0].y = cy;
    p[1].x = cx - dir * s; p[1].y = cy - s;
    p[2].x = cx - dir * s; p[2].y = cy + s;
    Polygon(dc, p, 3);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(pen);
}

/* ---- backdrop ------------------------------------------------------------ */

void am_ui_backdrop_ex(HDC dc, const AmFonts *f, const RECT *r, RECT *screen, int emblem)
{
    int w = r->right - r->left, h = r->bottom - r->top;
    int mx = w * 7 / 100, my = h * 6 / 100, y, x, sq;
    RECT s;
    HRGN clip;

    fill(dc, r->left, r->top, r->right, r->bottom, C_FRAME);
    /* the pale stripes down the frame's sides, as in the game */
    for (x = 0; x < mx * 2 / 3; x += am_px(f, 6) + 1)
        fill(dc, r->left + x, r->top + my / 2, r->left + x + am_px(f, 3), r->bottom - my / 2, RGB(112, 82, 172));
    SetRect(&s, r->left + mx, r->top + my, r->right - mx, r->bottom - my * 3 / 2);
    {   /* the bulged screen: a thick dark rim, then the panel */
        RECT rim = s;
        InflateRect(&rim, am_px(f, 8), am_px(f, 8));
        round_rect(dc, &rim, am_px(f, 90), C_FRAME_DK, C_FRAME_DK, 1);
        round_rect(dc, &s, am_px(f, 80), C_PANEL, RGB(200, 202, 220), am_px(f, 2));
    }
    clip = CreateRoundRectRgn(s.left + 2, s.top + 2, s.right - 2, s.bottom - 2, am_px(f, 80), am_px(f, 80));
    SelectClipRgn(dc, clip);
    for (y = s.top; y < s.bottom; y += am_px(f, 5) + 1)
        fill(dc, s.left, y, s.right, y + am_px(f, 2), C_SCAN);
    {   /* the faint sweep and the ghosted "a" behind the menu */
        HPEN pen = CreatePen(PS_SOLID, am_px(f, 46), C_GHOST);
        HGDIOBJ op = SelectObject(dc, pen);
        MoveToEx(dc, s.left + (s.right - s.left) * 45 / 100, s.top, NULL);
        LineTo(dc, s.right, s.top + (s.bottom - s.top) * 80 / 100);
        SelectObject(dc, op);
        DeleteObject(pen);
    }
    if (emblem && s.right - s.left > am_px(f, 600)) {     /* full-size panels only: the quit prompt is too small */
        HFONT big = mkfont(am_px(f, 420), FW_BLACK, "Segoe UI Black", 0);
        RECT g = s;
        g.left += (s.right - s.left) * 52 / 100;
        g.top -= am_px(f, 120);
        am_ui_text(dc, big, C_GHOST, &g, "a", DT_LEFT | DT_TOP | DT_SINGLELINE);
        DeleteObject(big);
    }
    if (emblem && s.right - s.left > am_px(f, 600)) {   /* the red ring emblem, right of the menu */
        int cx = s.left + (s.right - s.left) * 74 / 100, cy = s.top + (s.bottom - s.top) * 46 / 100;
        int rad = am_px(f, 118), k;
        HPEN pen = CreatePen(PS_SOLID, am_px(f, 26), C_RING);
        HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Ellipse(dc, cx - rad, cy - rad, cx + rad, cy + rad);
        SelectObject(dc, op);
        DeleteObject(pen);
        pen = CreatePen(PS_SOLID, am_px(f, 3), AM_C_WHITE);
        op = SelectObject(dc, pen);
        rad -= am_px(f, 5);
        Ellipse(dc, cx - rad, cy - rad, cx + rad, cy + rad);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);
        for (k = 0; k < 4; k++) {               /* the four clamps */
            int dx = (k == 0) - (k == 2), dy = (k == 1) - (k == 3);
            int tx = cx + dx * am_px(f, 118), ty = cy + dy * am_px(f, 118), t = am_px(f, 16);
            RECT tb;
            SetRect(&tb, tx - t, ty - t, tx + t, ty + t);
            round_rect(dc, &tb, am_px(f, 6), C_RING, AM_C_WHITE, am_px(f, 2));
            circle(dc, tx, ty, am_px(f, 4), AM_C_WHITE, AM_C_WHITE, 1);
        }
    }
    SelectClipRgn(dc, NULL);
    DeleteObject(clip);

    /* the manual's checkered flag, along the bottom of the frame */
    sq = am_px(f, 9) < 3 ? 3 : am_px(f, 9);
    y = r->bottom - my * 3 / 2 + am_px(f, 16);
    for (x = r->left + mx; x + sq <= r->right - mx; x += sq) {
        int k = (x - r->left - mx) / sq;
        fill(dc, x, y, x + sq, y + sq, k & 1 ? RGB(0, 0, 0) : AM_C_WHITE);
        fill(dc, x, y + sq, x + sq, y + 2 * sq, k & 1 ? AM_C_WHITE : RGB(0, 0, 0));
    }
    if (screen) *screen = s;
}

void am_ui_backdrop(HDC dc, const AmFonts *f, const RECT *r, RECT *screen)
{
    am_ui_backdrop_ex(dc, f, r, screen, 1);
}

/* ---- tags, rows, buttons ------------------------------------------------ */

static int s_tag_tight;                         /* taken off a tag's sides */
int am_ui_tag_width(HDC dc, const AmFonts *f, const char *text, int big)
{
    return text_w(dc, big ? f->title : f->tag, text) + am_px(f, big ? 64 : 44) - s_tag_tight;
}
void am_ui_tags_tight(const AmFonts *f, int px)
{
    s_tag_tight = px < 0 ? 0 : px > am_px(f, 22) ? am_px(f, 22) : px;
}

int am_ui_tag(HDC dc, const AmFonts *f, int x, int y, const char *text, int big, int active, int hover, RECT *out)
{
    HFONT font = big ? f->title : f->tag;
    int h = am_px(f, big ? 58 : 38), w = am_ui_tag_width(dc, f, text, big);
    RECT r, in, t;
    COLORREF body = active ? C_TAG : (hover ? C_PILL_HOV : C_PILL);
    SetRect(&r, x, y, x + w, y + h);
    round_rect(dc, &r, am_px(f, 18), active ? AM_C_GOLD : C_PILL_EDGE, RGB(20, 30, 80), am_px(f, 2));
    in = r;
    InflateRect(&in, -am_px(f, 5), -am_px(f, 5));
    in.left += am_px(f, 8);
    round_rect(dc, &in, am_px(f, 12), body, body, 1);
    /* the lighter band under the lettering */
    fill(dc, in.left + am_px(f, 6), in.bottom - am_px(f, big ? 12 : 9), in.right - am_px(f, 6),
         in.bottom - am_px(f, big ? 8 : 6), active ? RGB(70, 126, 206) : RGB(186, 190, 226));
    t = in;
    t.bottom -= am_px(f, 4);
    shadow_text(dc, f, font, AM_C_WHITE, &t, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (out) *out = r;
    return w;
}

/* The gold coupling and the rail out to the frame, on one side of a row. */
static void hose(HDC dc, const AmFonts *f, int edge, int dir, int cy, int rh, int rail_end)
{
    int body = am_px(f, 66), nut = am_px(f, 26), bh = rh * 56 / 100, nh = rh * 84 / 100;
    int x_nut0 = edge + dir * am_px(f, 2), x_nut1 = x_nut0 + dir * nut;
    int x_b0 = x_nut1, x_b1 = x_b0 + dir * body, k;
    RECT nr, br;
    int rl = dir > 0 ? x_b1 : rail_end, rr = dir > 0 ? rail_end : x_b1;
    if ((dir > 0 && rail_end > x_b1) || (dir < 0 && rail_end < x_b1)) {
        fill(dc, rl, cy - am_px(f, 9), rr, cy + am_px(f, 9), RGB(0, 0, 0));
        fill(dc, rl, cy - am_px(f, 6), rr, cy + am_px(f, 6), AM_C_WHITE);
        fill(dc, rl, cy - am_px(f, 1), rr, cy + am_px(f, 1) + 1, RGB(0, 0, 0));
    }
    SetRect(&br, dir > 0 ? x_b0 : x_b1, cy - bh / 2, dir > 0 ? x_b1 : x_b0, cy + bh / 2);
    round_rect(dc, &br, am_px(f, 6), AM_C_GOLD, RGB(0, 0, 0), am_px(f, 2));
    for (k = 1; k < 8; k++) {                   /* the threads */
        int xx = br.left + (br.right - br.left) * k / 9;
        fill(dc, xx, br.top + 2, xx + am_px(f, 2), br.bottom - 2, RGB(150, 100, 10));
    }
    SetRect(&nr, dir > 0 ? x_nut0 : x_nut1, cy - nh / 2, dir > 0 ? x_nut1 : x_nut0, cy + nh / 2);
    round_rect(dc, &nr, am_px(f, 5), RGB(250, 196, 50), RGB(0, 0, 0), am_px(f, 2));
    fill(dc, nr.left + am_px(f, 5), nr.top + am_px(f, 4), nr.right - am_px(f, 5), nr.top + am_px(f, 7),
         RGB(255, 236, 150));
}

static void pill(HDC dc, const AmFonts *f, const RECT *row, int selected, int hover, int rail_l, int rail_r)
{
    int rh = row->bottom - row->top;
    if (selected) {
        LOGBRUSH lb;
        DWORD dash[2];
        HPEN pen;
        HGDIOBJ op, ob;
        if (rail_l || rail_r) {
            hose(dc, f, row->left, -1, (row->top + row->bottom) / 2, rh, rail_l);
            hose(dc, f, row->right, 1, (row->top + row->bottom) / 2, rh, rail_r);
        }
        round_rect(dc, row, rh, AM_C_NAVY, RGB(0, 0, 0), am_px(f, 5));
        lb.lbStyle = BS_SOLID; lb.lbColor = AM_C_GOLD; lb.lbHatch = 0;
        dash[0] = (DWORD)am_px(f, 14); dash[1] = (DWORD)am_px(f, 9);
        pen = ExtCreatePen(PS_GEOMETRIC | PS_USERSTYLE | PS_ENDCAP_FLAT, (DWORD)(am_px(f, 3) < 1 ? 1 : am_px(f, 3)),
                           &lb, 2, dash);
        op = SelectObject(dc, pen);
        ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, row->left + am_px(f, 2), row->top + am_px(f, 2), row->right - am_px(f, 2),
                  row->bottom - am_px(f, 2), rh - am_px(f, 4), rh - am_px(f, 4));
        SelectObject(dc, op); SelectObject(dc, ob);
        DeleteObject(pen);
    } else
        round_rect(dc, row, rh, hover ? C_PILL_HOV : C_PILL, C_PILL_EDGE, am_px(f, 3));
}

void am_ui_row(HDC dc, const AmFonts *f, const RECT *row, const char *label, const char *value,
               int selected, int hover, int rail_l, int rail_r, RECT *prev, RECT *next)
{
    int rh = row->bottom - row->top, iw = (row->right - row->left) * 46 / 100;
    RECT lr = *row, in, v, a;
    pill(dc, f, row, selected, hover, rail_l, rail_r);
    lr.left += rh * 2 / 3;
    lr.right = row->right - iw - am_px(f, 6);
    shadow_text(dc, f, f->row, AM_C_WHITE, &lr, label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SetRect(&in, row->right - iw, row->top + am_px(f, 5), row->right - am_px(f, 8), row->bottom - am_px(f, 5));
    round_rect(dc, &in, in.bottom - in.top, selected ? C_INSET_SEL : C_INSET,
               selected ? C_INSET_SEL : C_INSET, 1);
    SetRect(&a, in.left, in.top, in.left + (in.bottom - in.top) + am_px(f, 6), in.bottom);
    if (selected) tri(dc, (a.left + a.right) / 2, (a.top + a.bottom) / 2, am_px(f, 7), -1, C_GREEN);
    if (prev) *prev = a;
    SetRect(&a, in.right - (in.bottom - in.top) - am_px(f, 6), in.top, in.right, in.bottom);
    if (selected) tri(dc, (a.left + a.right) / 2, (a.top + a.bottom) / 2, am_px(f, 7), 1, C_GREEN);
    if (next) *next = a;
    SetRect(&v, in.left + (in.bottom - in.top), in.top, in.right - (in.bottom - in.top), in.bottom);
    shadow_text(dc, f, f->row, AM_C_WHITE, &v, value, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOCLIP);
}

void am_ui_button(HDC dc, const AmFonts *f, const RECT *r, const char *text, int selected, int hover,
                  int rail_l, int rail_r)
{
    pill(dc, f, r, selected, hover, rail_l, rail_r);
    shadow_text(dc, f, f->row, selected ? AM_C_GOLD : AM_C_WHITE, r, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void am_ui_button_off(HDC dc, const AmFonts *f, const RECT *r, const char *text)
{
    round_rect(dc, r, r->bottom - r->top, RGB(210, 212, 228), RGB(170, 174, 204), am_px(f, 3));
    am_ui_text(dc, f->row, RGB(150, 154, 184), r, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void am_ui_inset(HDC dc, const AmFonts *f, const RECT *r, int focused)
{
    round_rect(dc, r, r->bottom - r->top, C_INFO, focused ? AM_C_GOLD : RGB(90, 100, 170), am_px(f, focused ? 3 : 2));
}

void am_ui_section(HDC dc, const AmFonts *f, const RECT *r, const char *text)
{
    RECT t = *r;
    int cy = (r->top + r->bottom) / 2 + am_px(f, 2), w;
    HPEN pen;
    HGDIOBJ op;
    circle(dc, r->left + am_px(f, 8), cy, am_px(f, 6), AM_C_WHITE, AM_C_RED, am_px(f, 3));
    t.left += am_px(f, 22);
    am_ui_text(dc, f->head, AM_C_INDIGO, &t, text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    w = text_w(dc, f->head, text);
    pen = CreatePen(PS_DOT, 1, AM_C_INDIGO);
    op = SelectObject(dc, pen);
    SetBkMode(dc, TRANSPARENT);
    MoveToEx(dc, t.left + w + am_px(f, 10), cy, NULL);
    LineTo(dc, r->right, cy);
    SelectObject(dc, op);
    DeleteObject(pen);
}

void am_ui_infobox(HDC dc, const AmFonts *f, const RECT *r, const char *text, int warn)
{
    /* Three typed lines, each on its own band between the rules, as in the
     * game; the text is wrapped by hand to keep it on them. */
    int lh = (r->bottom - r->top) / 3, k, line = 0, maxw = r->right - r->left - am_px(f, 48);
    WCHAR wt[512];
    const WCHAR *p = wt;
    HGDIOBJ o;
    utf16(text, wt, 512);
    round_rect(dc, r, am_px(f, 10), C_INFO, RGB(90, 100, 170), am_px(f, 3));
    for (k = 1; k < 3; k++)
        fill(dc, r->left + am_px(f, 8), r->top + lh * k, r->right - am_px(f, 8), r->top + lh * k + am_px(f, 2),
             C_INFO_LINE);
    o = SelectObject(dc, f->info);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, warn ? AM_C_GOLD : AM_C_WHITE);
    while (*p && line < 3) {
        int n = 0, fit = 0, cut;
        SIZE sz;
        RECT t;
        while (p[n]) n++;                       /* WCHAR is 16-bit on Linux too: no wcslen */
        GetTextExtentExPointW(dc, p, n, maxw, &fit, NULL, &sz);
        cut = fit;
        if (fit < n) {                          /* back to the last space (Japanese has none: where it fills) */
            while (cut > 0 && p[cut] != L' ') cut--;
            if (cut == 0) cut = fit;
        }
        if (cut <= 0) cut = 1;
        SetRect(&t, r->left + am_px(f, 24), r->top + lh * line, r->right - am_px(f, 24), r->top + lh * (line + 1));
        DrawTextW(dc, p, cut, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        p += cut;
        while (*p == L' ') p++;
        line++;
    }
    SelectObject(dc, o);
}

/* ---- button symbols ------------------------------------------------------- */

static int s_prompts = AM_P_ORIGINAL;
static int s_swap;
static char s_wheel_ok[12], s_wheel_back[12];
void am_ui_prompts(int set, int swap) { s_prompts = set; s_swap = swap; }
void am_ui_wheel(const char *ok, const char *back)
{
    snprintf(s_wheel_ok, sizeof s_wheel_ok, "%s", ok);
    snprintf(s_wheel_back, sizeof s_wheel_back, "%s", back);
}
int am_ui_swapped(int b, int swap)
{
    if ((swap & 1) && (b == AM_PB_A || b == AM_PB_B)) return AM_PB_A + AM_PB_B - b;
    if ((swap & 2) && (b == AM_PB_X || b == AM_PB_Y)) return AM_PB_X + AM_PB_Y - b;
    return b;
}

/* A letter or word as large as fits in w x h, h its capitals' line; narrow lettering. */
static void fit_text(HDC dc, const RECT *r, int w, int h, COLORREF c, const char *s)
{
    int px = h, tw;
    HFONT f = mkfont(px, FW_BOLD, "Bahnschrift Condensed", 0);
    tw = text_w(dc, f, s);
    if (tw > w && tw > 0) {
        DeleteObject(f);
        px = px * w / tw;
        f = mkfont(px < 4 ? 4 : px, FW_BOLD, "Bahnschrift Condensed", 0);
    }
    am_ui_text(dc, f, c, r, s, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP);
    DeleteObject(f);
}

static void stroke(HDC dc, int x0, int y0, int x1, int y1, int width, COLORREF c)
{
    HPEN pen = CreatePen(PS_SOLID, width, c);
    HGDIOBJ o = SelectObject(dc, pen);
    MoveToEx(dc, x0, y0, NULL);
    LineTo(dc, x1, y1);
    SelectObject(dc, o);
    DeleteObject(pen);
}

/* A black or coloured slab with a word on it: the shoulder buttons, START and the like. */
static void slab(HDC dc, const RECT *r, int rad, COLORREF c, COLORREF edge, int ew, COLORREF ink, const char *s)
{
    int w = r->right - r->left, h = r->bottom - r->top;
    round_rect(dc, r, rad, c, edge, ew);
    fit_text(dc, r, w - 2 * ew - w / 9, (h < w * 9 / 10 ? h : w * 9 / 10) * 9 / 10, ink, s);
}

/* The short name of a key, for a cap no larger than a button. */
static const char *key_short(const char *k)
{
    static const char *const N[][2] = { { "Backspace", "Bksp" }, { "Left Shift", "LShift" }, { "Right Shift", "RShift" },
        { "Left Ctrl", "LCtrl" }, { "Right Ctrl", "RCtrl" }, { "Left Alt", "LAlt" }, { "Right Alt", "RAlt" },
        { "Caps Lock", "Caps" }, { "Page Up", "PgUp" }, { "Page Down", "PgDn" }, { "Insert", "Ins" } };
    int i;
    for (i = 0; i < (int)(sizeof N / sizeof N[0]); i++) if (!strcmp(k, N[i][0])) return N[i][1];
    return k;
}

/* An arrow for a key or a d-pad direction of that name; 0: it is not one. */
static int arrow(HDC dc, int cx, int cy, int s, COLORREF c, const char *name)
{
    int i = !strcmp(name, "Up") ? 1 : !strcmp(name, "Down") ? 2 : !strcmp(name, "Left") ? 3 : !strcmp(name, "Right") ? 4 : 0;
    int u = i == 1 ? -s : i == 2 ? s : 0, v = i == 3 ? -s : i == 4 ? s : 0;
    if (!i) return 0;
    stroke(dc, cx - v, cy - u, cx + v, cy + u, s / 3, c);
    stroke(dc, cx + v, cy + u, cx + (v ? 0 : -s), cy + (u ? 0 : -s), s / 3, c);
    stroke(dc, cx + v, cy + u, cx + (v ? 0 : s), cy + (u ? 0 : s), s / 3, c);
    return 1;
}

void am_ui_prompt(HDC dc, const RECT *r, int set, int b, const char *key)
{
    static const char *const SHOULDER[][4] = {     /* L, R, white (the right shoulder), black (the left one) */
        { "L", "R", "", "" }, { "LT", "RT", "RB", "LB" }, { "L2", "R2", "R1", "L1" }, { "L2", "R2", "R1", "L1" },
        { "L2", "R2", "R1", "L1" }, { "ZL", "ZR", "R", "L" }, { "L", "R", "Z", "ZL" }, { "ZL", "ZR", "R", "L" } };
    static const char *const MIDDLE[][2] = { { "START", "BACK" }, { "START", "BACK" }, { "START", "SELECT" },
        { "OPTIONS", "SHARE" }, { "OPTIONS", "CREATE" }, { "+", "-" }, { "START", "-" }, { "+", "-" } };
    const COLORREF ink = RGB(255, 255, 255), dark = RGB(10, 10, 10);
    int w = r->right - r->left, h = r->bottom - r->top, d = w < h ? w : h, cx = (r->left + r->right) / 2,
        cy = (r->top + r->bottom) / 2, rad = d / 2 - 1, i;
    RECT q = *r;
    if (set == AM_P_KEYS) {                        /* a key cap: a dark side, a light top */
        int e = d / 24 + 1;
        key = key_short(key ? key : "-");
        if (w > h * 2) {                           /* a wide place: no wider than the word needs */
            HFONT f = mkfont(h * 7 / 10, FW_BOLD, "Bahnschrift Condensed", 0);
            int kw = text_w(dc, f, key) + h * 7 / 10;
            DeleteObject(f);
            if (kw < h * 3 / 2) kw = h * 3 / 2;
            if (kw < w) { q.left = cx - kw / 2; q.right = q.left + kw; }
        }
        round_rect(dc, &q, d / 3, RGB(150, 154, 168), dark, e);
        InflateRect(&q, -d / 14, -d / 14);
        q.bottom -= d / 16;
        round_rect(dc, &q, d / 4, RGB(250, 250, 252), RGB(250, 250, 252), 1);
        w = q.right - q.left; h = q.bottom - q.top; cx = (q.left + q.right) / 2; cy = (q.top + q.bottom) / 2;
        if (!arrow(dc, cx, cy, (w < h ? w : h) * 3 / 10, dark, key)) fit_text(dc, &q, w - w / 8, h * 8 / 10, dark, key);
        return;
    }
    if (set == AM_P_WHEEL) {                       /* a round button with its number, or a pedal's name on a plate */
        int pedal = key && (key[0] == 'G' || key[0] == 'B');
        if (!key) key = "-";
        if (pedal) {
            if (w > h * 2) InflateRect(&q, h - w / 2, 0);
            else InflateRect(&q, 0, -h / 7);
            slab(dc, &q, d / 5, dark, ink, d / 20 + 1, ink, key);
        } else {
            circle(dc, cx, cy, rad, dark, dark, 1);
            circle(dc, cx, cy, rad - d / 16, RGB(62, 64, 70), ink, d / 20 + 1);
            q.left = cx - rad; q.right = cx + rad; q.top = cy - rad; q.bottom = cy + rad;
            if (!arrow(dc, cx, cy, rad / 2, ink, key)) fit_text(dc, &q, rad * 27 / 20, rad * 3 / 2, ink, key);
        }
        return;
    }
    switch (b) {
    case AM_PB_A: case AM_PB_B: case AM_PB_X: case AM_PB_Y:
        i = b - AM_PB_A;
        if (set >= AM_P_PS3 && set <= AM_P_PS5) {      /* the game's own colours for them (its PlayStation art) */
            int s = rad * 52 / 100, t = rad / 6 + 1;
            circle(dc, cx, cy, rad, dark, dark, 1);
            if (b == AM_PB_A) {
                stroke(dc, cx - s, cy - s, cx + s, cy + s, t, RGB(160, 150, 255));
                stroke(dc, cx - s, cy + s, cx + s, cy - s, t, RGB(160, 150, 255));
            } else if (b == AM_PB_B) {
                circle(dc, cx, cy, rad * 60 / 100, dark, RGB(255, 92, 92), t);
            } else if (b == AM_PB_X) {
                stroke(dc, cx - s, cy - s, cx + s, cy - s, t, RGB(250, 150, 245));
                stroke(dc, cx + s, cy - s, cx + s, cy + s, t, RGB(250, 150, 245));
                stroke(dc, cx + s, cy + s, cx - s, cy + s, t, RGB(250, 150, 245));
                stroke(dc, cx - s, cy + s, cx - s, cy - s, t, RGB(250, 150, 245));
            } else {
                int hw = rad * 62 / 100, up = rad * 66 / 100, dn = rad * 40 / 100;
                stroke(dc, cx, cy - up, cx + hw, cy + dn, t, RGB(40, 250, 150));
                stroke(dc, cx + hw, cy + dn, cx - hw, cy + dn, t, RGB(40, 250, 150));
                stroke(dc, cx - hw, cy + dn, cx, cy - up, t, RGB(40, 250, 150));
            }
        } else {                                       /* a letter: by place, bottom, right, left, top */
            static const char *const NIN[2][4] = { { "B", "A", "Y", "X" }, { "A", "X", "B", "Y" } };
            static const COLORREF GC[4] = { RGB(0, 196, 126), RGB(206, 208, 214), RGB(236, 20, 70), RGB(206, 208, 214) };
            static const COLORREF XB[4] = { RGB(10, 180, 11), RGB(216, 10, 10), RGB(10, 92, 226), RGB(244, 208, 20) };
            static const char *const XL[4] = { "A", "B", "X", "Y" };
            int gc = set == AM_P_GAMECUBE, xb = set < AM_P_PS3;
            circle(dc, cx, cy, rad, dark, dark, 1);
            circle(dc, cx, cy, rad - d / 14, xb ? XB[i] : gc ? GC[i] : RGB(62, 64, 70), xb ? XB[i] : gc ? GC[i] : ink, d / 24 + 1);
            q.left = cx - rad; q.right = cx + rad; q.top = cy - rad; q.bottom = cy + rad;
            fit_text(dc, &q, rad * 3 / 2, rad * 3 / 2, xb || (gc && (i & 1)) ? dark : ink, xb || set == AM_P_RETRO ? XL[i] : NIN[gc][i]);
        }
        break;
    case AM_PB_L: case AM_PB_R: case AM_PB_WHITE: case AM_PB_BLACK:
        if (w > h * 9 / 10) InflateRect(&q, 0, -h / 7);   /* as wide as the place, less tall */
        slab(dc, &q, d / 4, dark, dark, 1, ink, SHOULDER[set][b - AM_PB_L]);
        break;
    default:
        if (set == AM_P_SWITCH || set == AM_P_RETRO || (set == AM_P_GAMECUBE && b == AM_PB_BACK)) {     /* + and - */
            int s = rad * 55 / 100, t = rad / 4 + 1;
            circle(dc, cx, cy, rad, ink, ink, 1);
            circle(dc, cx, cy, rad - d / 14, dark, dark, 1);
            stroke(dc, cx - s, cy, cx + s, cy, t, ink);
            if (b == AM_PB_START) stroke(dc, cx, cy - s, cx, cy + s, t, ink);
        } else {
            if (w < h * 3 / 2) InflateRect(&q, 0, -h / 8);
            slab(dc, &q, q.bottom - q.top, dark, ink, d / 16 + 1, ink, MIDDLE[set][b == AM_PB_BACK]);
        }
    }
}

/* The symbol for button b at the left end x of a line; its width. dry: only the width. */
static int prompt_at(HDC dc, int x, int cy, int h, int b, const char *key, int dry)
{
    RECT r;
    int w = h, set = s_prompts;
    if (set == AM_P_WHEEL) {
        const char *in = b == AM_PB_A ? s_wheel_ok : b == AM_PB_B ? s_wheel_back : "";
        if (in[0]) key = in; else set = AM_P_KEYS;
    }
    if (set == AM_P_KEYS && key[1]) w = h * 2;
    else if (set == AM_P_WHEEL) w = key[0] == 'G' || key[0] == 'B' ? h * 2 : h;
    else if ((b == AM_PB_START || b == AM_PB_BACK) && s_prompts != AM_P_SWITCH && s_prompts != AM_P_RETRO) w = h * 2;
    SetRect(&r, x, cy - h / 2, x + w, cy - h / 2 + h);
    if (!dry) am_ui_prompt(dc, &r, set, b, key);
    return w;
}

static void face_button(HDC dc, const AmFonts *f, int cx, int cy, int rad, COLORREF c, const char *letter,
                        COLORREF ink)
{
    RECT t;
    HFONT font = mkfont(rad * 3 / 2, FW_BLACK, "Segoe UI Black", 0);
    circle(dc, cx, cy, rad, c, RGB(0, 0, 0), am_px(f, 2));
    SetRect(&t, cx - rad, cy - rad - 1, cx + rad, cy + rad);
    am_ui_text(dc, font, ink, &t, letter, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    DeleteObject(font);
}

/* One "word: (symbol)" of the legend, ending at x_right; returns its width. */
static int legend_item(HDC dc, const AmFonts *f, HFONT font, int rad, int x_right, int y, const char *word, int a, int measure)
{
    int x = x_right, h = am_px(f, 28), b = am_ui_swapped(a ? AM_PB_A : AM_PB_B, s_swap);
    RECT t;
    char s[48];
    if (s_prompts > AM_P_XBOX) {
        const char *key = a ? "Enter" : "Esc";
        x -= prompt_at(dc, x, y + h / 2, rad * 2, b, key, 1);
        if (!measure) prompt_at(dc, x, y + h / 2, rad * 2, b, key, 0);
    } else {
        x -= rad * 2;
        if (!measure) face_button(dc, f, x + rad, y + h / 2, rad, b == AM_PB_A ? C_GREEN : AM_C_RED, b == AM_PB_A ? "A" : "B", AM_C_WHITE);
    }
    snprintf(s, sizeof s, "%s:", word);
    x -= text_w(dc, font, s) + am_px(f, 6);
    if (!measure) {
        SetRect(&t, x, y, x + 400, y + h);
        am_ui_text(dc, font, RGB(0, 0, 0), &t, s, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    return x_right - x;
}

int am_ui_legend_width(HDC dc, const AmFonts *f, const char *ok, const char *back)
{
    int rad = am_px(f, 10), w = 0;
    if (back) w += legend_item(dc, f, f->small, rad, 0, 0, back, 0, 1) + am_px(f, 10);
    if (ok) w += legend_item(dc, f, f->small, rad, 0, 0, ok, 1, 1);
    return w;
}

void am_ui_legend(HDC dc, const AmFonts *f, int x_left, int x_right, int y, const char *ok, const char *back)
{
    HFONT fonts[3];
    int i, w = 0, rad = 0;
    fonts[0] = f->tag; fonts[1] = f->key; fonts[2] = f->small;
    for (i = 0; i < 3; i++) {                     /* key caps are wide: smaller until it clears the page tags */
        rad = am_px(f, 14 - i * 2);
        w = back ? legend_item(dc, f, fonts[i], rad, x_right, y, back, 0, 1) + am_px(f, 18 - i * 4) : 0;
        if (i == 2 || !ok || x_right - w - legend_item(dc, f, fonts[i], rad, x_right, y, ok, 1, 1) >= x_left) break;
    }
    if (back) legend_item(dc, f, fonts[i], rad, x_right, y, back, 0, 0);
    if (ok) legend_item(dc, f, fonts[i], rad, x_right - w, y, ok, 1, 0);
}

void am_ui_glyph(HDC dc, const AmFonts *f, int x, int cy, int h, const char *b)
{
    int rad = h / 2, cx = x + rad;
    RECT r, t;
    if (b[0] && !b[1] && strchr("ABXY", b[0])) {
        static const char *const FACE[] = { "A", "B", "X", "Y" };
        int i = b[0] == 'A' ? 0 : b[0] == 'B' ? 1 : b[0] == 'X' ? 2 : 3;
        b = FACE[am_ui_swapped(AM_PB_A + i, s_swap) - AM_PB_A];
    }
    if (s_prompts != AM_P_ORIGINAL && s_prompts != AM_P_KEYS && s_prompts != AM_P_WHEEL) {
        static const char *const N[] = { "A", "B", "X", "Y", "L", "R", "WHT", "BLK", "START", "BACK" };
        int i;
        for (i = 0; i < 10; i++)
            if (!strcmp(b, N[i])) { prompt_at(dc, x, cy, h, AM_PB_A + i, NULL, 0); return; }
    }
    if (!strcmp(b, "A")) face_button(dc, f, cx, cy, rad, C_GREEN, "A", AM_C_WHITE);
    else if (!strcmp(b, "B")) face_button(dc, f, cx, cy, rad, AM_C_RED, "B", AM_C_WHITE);
    else if (!strcmp(b, "X")) face_button(dc, f, cx, cy, rad, RGB(30, 92, 220), "X", AM_C_WHITE);
    else if (!strcmp(b, "Y")) face_button(dc, f, cx, cy, rad, RGB(244, 204, 24), "Y", RGB(0, 0, 0));
    else if (!strcmp(b, "BLK")) {
        circle(dc, cx, cy, rad, RGB(10, 10, 10), RGB(0, 0, 0), 1);
        circle(dc, cx - rad / 3, cy - rad / 3, rad / 4, AM_C_WHITE, AM_C_WHITE, 1);
    } else if (!strcmp(b, "WHT")) {
        circle(dc, cx, cy, rad, AM_C_WHITE, RGB(0, 0, 0), am_px(f, 2));
        circle(dc, cx - rad / 3, cy - rad / 3, rad / 4, RGB(60, 60, 60), RGB(60, 60, 60), 1);
    } else if (!strcmp(b, "L") || !strcmp(b, "R")) {
        SetRect(&r, cx - rad * 3 / 4, cy - rad, cx + rad * 3 / 4, cy + rad);
        round_rect(dc, &r, am_px(f, 6), RGB(10, 10, 10), RGB(0, 0, 0), 1);
        am_ui_text(dc, f->key, AM_C_WHITE, &r, b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (!strcmp(b, "BACK") || !strcmp(b, "START")) {
        int w = h * 2;
        SetRect(&r, x, cy - rad * 2 / 3, x + w, cy + rad * 2 / 3);
        round_rect(dc, &r, r.bottom - r.top, RGB(40, 40, 40), RGB(0, 0, 0), 1);
        {
            HFONT tiny = mkfont(h * 4 / 10, FW_BOLD, "Segoe UI", 0);
            am_ui_text(dc, tiny, AM_C_WHITE, &r, b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            DeleteObject(tiny);
        }
    } else if (b[0] == 'L' && b[1] == 'S') {      /* the left stick, pushed */
        circle(dc, cx, cy, rad, RGB(70, 70, 80), RGB(0, 0, 0), am_px(f, 2));
        circle(dc, cx, cy, rad * 6 / 10, RGB(120, 120, 132), RGB(0, 0, 0), 1);
        tri(dc, cx + (b[2] == '<' ? -rad / 3 : rad / 3), cy, rad / 3, b[2] == '<' ? -1 : 1, AM_C_WHITE);
    } else if (b[0] == 'D') {                     /* the d-pad, one arm lit */
        int a = rad * 2 / 5;
        COLORREF g = RGB(70, 70, 80), lit = AM_C_WHITE;
        fill(dc, cx - a, cy - rad, cx + a, cy + rad, g);
        fill(dc, cx - rad, cy - a, cx + rad, cy + a, g);
        if (b[1] == '^') fill(dc, cx - a + 2, cy - rad + 2, cx + a - 2, cy - a, lit);
        if (b[1] == 'v') fill(dc, cx - a + 2, cy + a, cx + a - 2, cy + rad - 2, lit);
        if (b[1] == '<') fill(dc, cx - rad + 2, cy - a + 2, cx - a, cy + a - 2, lit);
        if (b[1] == '>') fill(dc, cx + a, cy - a + 2, cx + rad - 2, cy + a - 2, lit);
    } else {
        SetRect(&t, x, cy - rad, x + h, cy + rad);
        am_ui_text(dc, f->key, RGB(0, 0, 0), &t, b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void am_ui_keyslot(HDC dc, const AmFonts *f, const RECT *r, const char *name, int selected, const char *listening,
                   int hover)
{
    int rh = r->bottom - r->top;
    if (listening) {
        round_rect(dc, r, rh, AM_C_GOLD, RGB(0, 0, 0), am_px(f, 2));
        am_ui_text(dc, f->key, AM_C_NAVY, r, listening, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    round_rect(dc, r, rh, selected ? AM_C_NAVY : (hover ? RGB(214, 222, 250) : RGB(246, 247, 252)),
               selected ? AM_C_GOLD : RGB(120, 128, 182), am_px(f, selected ? 3 : 2));
    am_ui_text(dc, f->key, selected ? AM_C_WHITE : (name ? AM_C_NAVY : RGB(150, 154, 184)), r,
               name ? name : "-", DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}
