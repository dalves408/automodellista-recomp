/*
 * am_music_title.c -- the player's song names on the select BGM screen.
 *
 * The screen's title bubble ("Take it!") is a picture: one 256x256 sheet holds
 * every name, two columns of 128x24 cells, row by row:
 *
 *     random   Stout Heart       (BGM 10)
 *     BGM 01   ...
 *     ...      outer limit       (BGM 15)
 *     BGM 09   mute
 *
 * am_title_sheet() makes a copy of the game's sheet, `scale` times larger, with
 * the player's names drawn into their songs' cells (a Windows font, dark like
 * the game's letters) and the other cells enlarged from the game's own. A name
 * too wide for its cell is drawn narrower, then smaller, then cut with "...".
 */
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define CELL_W  128
#define CELL_H  24
#define MARGIN  2         /* each side: the game's widest name is 124 of 128 */

static const char *const k_faces[] = { "Bahnschrift SemiBold Condensed", "Bahnschrift Condensed", "Arial Narrow", "Arial" };

/* The cell of race song n (1..15): its column and row. */
static void cell_of(int n, int *col, int *row)
{
    if (n <= 9) { *col = 0; *row = n; }
    else { *col = 1; *row = n - 10; }
}

/* One pixel of the game's sheet, enlarged (premultiplied, bilinear). */
static uint32_t enlarge(const uint32_t *src, uint32_t w, uint32_t h, float fx, float fy)
{
    int x0, y0, x1, y1, i;
    float ax, ay, acc[4] = { 0, 0, 0, 0 };
    fx -= 0.5f; fy -= 0.5f;
    x0 = (int)floorf(fx); y0 = (int)floorf(fy);
    ax = fx - x0; ay = fy - y0;
    x1 = x0 + 1; y1 = y0 + 1;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 >= (int)w) x1 = w - 1; if (y1 >= (int)h) y1 = h - 1;
    if (x0 >= (int)w) x0 = w - 1; if (y0 >= (int)h) y0 = h - 1;
    {
        const uint32_t p[4] = { src[y0 * w + x0], src[y0 * w + x1], src[y1 * w + x0], src[y1 * w + x1] };
        const float k[4] = { (1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay };
        for (i = 0; i < 4; i++) {
            float a = (float)(p[i] >> 24) / 255.0f;
            acc[0] += k[i] * a * (float)((p[i] >> 16) & 255);
            acc[1] += k[i] * a * (float)((p[i] >> 8) & 255);
            acc[2] += k[i] * a * (float)(p[i] & 255);
            acc[3] += k[i] * a;
        }
    }
    if (acc[3] <= 0.0f) return 0x000A0A0Au;
    {   /* letters: sharper edges than plain enlarging gives (the edge stays where it was) */
        float c = acc[3], s = (c - 0.5f) * 2.2f + 0.5f;
        if (s < 0.0f) s = 0.0f;
        if (s > 1.0f) s = 1.0f;
        acc[0] *= s / c; acc[1] *= s / c; acc[2] *= s / c; acc[3] = s;
        if (s <= 0.0f) return 0x000A0A0Au;
    }
    return (uint32_t)(acc[3] * 255.0f + 0.5f) << 24 | (uint32_t)(acc[0] / acc[3] + 0.5f) << 16 |
           (uint32_t)(acc[1] / acc[3] + 0.5f) << 8 | (uint32_t)(acc[2] / acc[3] + 0.5f);
}

static HFONT make_font(const char *face, int em, int width)
{
    LOGFONTA lf;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = -em;
    lf.lfWidth = width;
    lf.lfWeight = strstr(face, "SemiBold") ? FW_SEMIBOLD : FW_BOLD;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_ONLY_PRECIS;
    lf.lfQuality = ANTIALIASED_QUALITY;
    strncpy(lf.lfFaceName, face, LF_FACESIZE - 1);
    return CreateFontIndirectA(&lf);
}

/* The first of k_faces Windows has, by its exact name. */
static const char *pick_face(HDC dc)
{
    static const char *face;
    int i;
    if (face) return face;
    for (i = 0; i < (int)(sizeof k_faces / sizeof k_faces[0]); i++) {
        HFONT f = make_font(k_faces[i], 40, 0), old = (HFONT)SelectObject(dc, f);
        char got[LF_FACESIZE] = "";
        GetTextFaceA(dc, sizeof got, got);
        SelectObject(dc, old); DeleteObject(f);
        if (!_stricmp(got, k_faces[i])) return face = k_faces[i];
    }
    return face = "Arial";
}

/* Height from the top of a 'd' to the baseline, at em size em. */
static int ascent_of(HDC dc, const char *face, int em)
{
    static const MAT2 m = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    GLYPHMETRICS gm;
    HFONT f = make_font(face, em, 0), old = (HFONT)SelectObject(dc, f);
    int a = GetGlyphOutlineA(dc, 'd', GGO_METRICS, &gm, 0, NULL, &m) == GDI_ERROR ? em * 7 / 10 : gm.gmptGlyphOrigin.y;
    SelectObject(dc, old); DeleteObject(f);
    return a;
}

typedef struct { HFONT font; int width; char text[64]; } Fit;

/* The font and text that fit `want` pixels: full size, then narrower (down to 60%), then smaller (down to
 * 70% of the height), then cut with "...". */
static void fit(HDC dc, const char *face, int em, const char *name, int want, Fit *out)
{
    int avg, w100, n = (int)strlen(name), cut, pass;
    TEXTMETRICA tm;
    SIZE sz;
    HFONT f = make_font(face, em, 0), old = (HFONT)SelectObject(dc, f);
    GetTextMetricsA(dc, &tm);
    avg = tm.tmAveCharWidth;
    SelectObject(dc, old); DeleteObject(f);
    if (n > 63) n = 63;
    for (cut = n; cut > 0; cut--) {
        if (cut == n) { memcpy(out->text, name, n); out->text[n] = 0; }
        else { memcpy(out->text, name, cut); while (cut > 0 && out->text[cut - 1] == ' ') cut--; strcpy(out->text + cut, "..."); }
        for (pass = 0; pass < 2; pass++) {
            int e = pass ? em * 7 / 10 : em, wpx;
            f = make_font(face, e, 0); old = (HFONT)SelectObject(dc, f);
            GetTextMetricsA(dc, &tm);
            GetTextExtentPoint32A(dc, out->text, (int)strlen(out->text), &sz);
            SelectObject(dc, old); DeleteObject(f);
            w100 = sz.cx;
            if (w100 <= want) { out->font = make_font(face, e, 0); out->width = w100; return; }
            wpx = (int)((double)tm.tmAveCharWidth * want / w100);
            if (wpx * 10 >= tm.tmAveCharWidth * 6) {          /* narrower: GDI scales the glyphs across */
                f = make_font(face, e, wpx); old = (HFONT)SelectObject(dc, f);
                GetTextExtentPoint32A(dc, out->text, (int)strlen(out->text), &sz);
                SelectObject(dc, old);
                while (sz.cx > want && wpx > 1) {             /* rounding: a step narrower */
                    DeleteObject(f); f = make_font(face, e, --wpx); old = (HFONT)SelectObject(dc, f);
                    GetTextExtentPoint32A(dc, out->text, (int)strlen(out->text), &sz);
                    SelectObject(dc, old);
                }
                out->font = f; out->width = sz.cx; return;
            }
        }
        if (cut == n) cut = n;   /* next: cut */
    }
    (void)avg;
    out->font = make_font(face, em, 0); out->width = 0; out->text[0] = 0;
}

/* How many characters of a typical name fit at full size, and at the narrowest (for the README). */
void am_title_limits(int *full, int *squeezed)
{
    HDC dc = CreateCompatibleDC(NULL);
    const char *face = pick_face(dc);
    int em, a, n;
    const int S = 4, want = (CELL_W - 2 * MARGIN) * S;
    char probe[80];
    a = ascent_of(dc, face, 100);
    em = (17 * S * 100 + a / 2) / a;
    *full = *squeezed = 0;
    for (n = 1; n < 64; n++) {
        Fit ft;
        int i;
        for (i = 0; i < n; i++) probe[i] = "My Song Title Goes Here"[i % 23];
        probe[n] = 0;
        fit(dc, face, em, probe, want, &ft);
        if (!strcmp(ft.text, probe)) {
            HFONT old = (HFONT)SelectObject(dc, ft.font);
            LOGFONTA lf; GetObjectA(ft.font, sizeof lf, &lf);
            if (lf.lfWidth == 0 && lf.lfHeight == -em) *full = n;
            *squeezed = n;
            SelectObject(dc, old);
        }
        DeleteObject(ft.font);
    }
    DeleteDC(dc);
}

uint32_t *am_title_sheet(const uint32_t *src, uint32_t w, uint32_t h, const char *const names[15], int S)
{
    uint32_t W = w * S, H = h * S, x, y, *out;
    HDC dc;
    HBITMAP bmp, oldb;
    BITMAPINFO bi;
    uint32_t *bits = NULL;
    const char *face;
    int n, em, a;
    if (w != 256 || h != 256 || S < 1) return NULL;
    if ((out = (uint32_t *)malloc((size_t)W * H * 4)) == NULL) return NULL;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            out[y * W + x] = S == 1 ? src[y * w + x] : enlarge(src, w, h, (x + 0.5f) / S, (y + 0.5f) / S);

    dc = CreateCompatibleDC(NULL);
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = CELL_W * S;
    bi.bmiHeader.biHeight = -CELL_H * S;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!bmp || !bits) { DeleteDC(dc); return out; }
    oldb = (HBITMAP)SelectObject(dc, bmp);
    face = pick_face(dc);
    a = ascent_of(dc, face, 100);
    em = (17 * S * 100 + a / 2) / a;       /* the game's letters: 'd' 17 texels from top to baseline */
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SetTextAlign(dc, TA_BASELINE | TA_LEFT);

    for (n = 1; n <= 15; n++) {
        int col, row, cx, cy;
        Fit ft;
        HFONT oldf;
        if (!names[n - 1] || !names[n - 1][0]) continue;
        cell_of(n, &col, &row);
        memset(bits, 0, (size_t)CELL_W * S * CELL_H * S * 4);
        fit(dc, face, em, names[n - 1], (CELL_W - 2 * MARGIN) * S, &ft);
        oldf = (HFONT)SelectObject(dc, ft.font);
        TextOutA(dc, (CELL_W * S - ft.width) / 2, 19 * S, ft.text, (int)strlen(ft.text));   /* baseline: texel row 18 */
        GdiFlush();
        SelectObject(dc, oldf);
        DeleteObject(ft.font);
        for (cy = 0; cy < CELL_H * S; cy++)
            for (cx = 0; cx < CELL_W * S; cx++) {
                uint32_t cov = (bits[cy * CELL_W * S + cx] >> 8) & 255;   /* green: no ClearType colour fringes */
                out[(row * CELL_H * S + cy) * W + col * CELL_W * S + cx] = cov << 24 | 0x000A0A0Au;
            }
    }
    SelectObject(dc, oldb);
    DeleteObject(bmp);
    DeleteDC(dc);
    return out;
}
