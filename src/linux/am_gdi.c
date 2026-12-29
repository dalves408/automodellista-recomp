/*
 * am_gdi.c -- see src/linux/include/am_gdi.h.
 *
 * Every shape becomes a path of straight edges and is filled by one scanline
 * filler with 4 sub-scanlines and exact horizontal coverage, so edges are
 * anti-aliased (GDI's are not; text is, as ClearType's is). Pens are filled
 * paths too: a ring for a solid outline, quads for dashes and lines.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <pthread.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/stat.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../../external/stb/stb_truetype.h"

enum { K_PEN = 1, K_BRUSH, K_FONT, K_BITMAP, K_RGN };

typedef struct { int kind; int stock; } Obj;

typedef struct {
    Obj o;
    int style;             /* PS_* (PS_STYLE_MASK) */
    int inside;            /* PS_INSIDEFRAME */
    float width;
    COLORREF c;
    int ndash;
    float dash[8];
} Pen;

typedef struct { Obj o; int null; COLORREF c; } Brush;

typedef struct {
    unsigned char *data;
    stbtt_fontinfo info;
    char path[512];
    int index;
    float win_asc, win_desc, avg, upem;   /* font units */
} FontFile;

typedef struct {
    Obj o;
    LOGFONTA lf;
    FontFile *file;
    float sx, sy;          /* pixels per font unit */
    int asc, desc, avgw;   /* pixels */
} Font;

typedef struct { Obj o; uint32_t *bits; int w, h; int owned; } Bitmap;

typedef struct { Obj o; RECT r; float rx, ry; } Rgn;

typedef struct {
    Bitmap *bmp;
    Pen *pen;
    Brush *brush;
    Font *font;
    COLORREF text;
    UINT align;
    POINT cur;
    int has_clip;
    Rgn clip;
} Dc;

static Pen s_black_pen = { { K_PEN, 1 }, PS_SOLID, 0, 1, 0, 0, { 0 } };
static Pen s_null_pen = { { K_PEN, 1 }, PS_NULL, 0, 0, 0, 0, { 0 } };
static Brush s_null_brush = { { K_BRUSH, 1 }, 1, 0 };
static Brush s_white_brush = { { K_BRUSH, 1 }, 0, 0xFFFFFF };
static Brush s_black_brush = { { K_BRUSH, 1 }, 0, 0 };
static Bitmap s_one = { { K_BITMAP, 1 }, NULL, 1, 1, 0 };
static uint32_t s_one_px;
static Font *s_default_font;

static pthread_mutex_t s_font_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---- paths and the filler --------------------------------------------------- */

typedef struct { float x, y; } Pt;
typedef struct {
    Pt *p; int n, cap;
    int *cs; int nc, ccap;      /* contour starts */
} Path;

static void path_free(Path *pa) { free(pa->p); free(pa->cs); memset(pa, 0, sizeof *pa); }

static void path_begin(Path *pa)
{
    if (pa->nc == pa->ccap) {
        pa->ccap = pa->ccap ? pa->ccap * 2 : 16;
        pa->cs = (int *)realloc(pa->cs, sizeof(int) * pa->ccap);
    }
    pa->cs[pa->nc++] = pa->n;
}

static void path_pt(Path *pa, float x, float y)
{
    if (pa->n == pa->cap) {
        pa->cap = pa->cap ? pa->cap * 2 : 128;
        pa->p = (Pt *)realloc(pa->p, sizeof(Pt) * pa->cap);
    }
    pa->p[pa->n].x = x; pa->p[pa->n].y = y; pa->n++;
}

static int contour_end(const Path *pa, int c) { return c + 1 < pa->nc ? pa->cs[c + 1] : pa->n; }

/* Every contour turned the same way, for a union (non-zero) fill. */
static void path_orient(Path *pa)
{
    int c;
    for (c = 0; c < pa->nc; c++) {
        int s = pa->cs[c], e = contour_end(pa, c), i;
        double a = 0;
        for (i = s; i < e; i++) {
            const Pt *p = &pa->p[i], *q = &pa->p[i + 1 < e ? i + 1 : s];
            a += (double)p->x * q->y - (double)q->x * p->y;
        }
        if (a < 0)
            for (i = 0; i < (e - s) / 2; i++) {
                Pt t = pa->p[s + i]; pa->p[s + i] = pa->p[e - 1 - i]; pa->p[e - 1 - i] = t;
            }
    }
}

/* The clip region's row: x from *x0 to *x1 is inside (pixel centres). */
static int clip_row(const Dc *d, float y, float *x0, float *x1)
{
    const Rgn *g = &d->clip;
    float l = (float)g->r.left, r = (float)g->r.right, t = (float)g->r.top, b = (float)g->r.bottom, dx = 0;
    if (y < t || y >= b) return 0;
    if (g->rx > 0 && g->ry > 0) {
        float cy = -1;
        if (y < t + g->ry) cy = t + g->ry - y;
        else if (y > b - g->ry) cy = y - (b - g->ry);
        if (cy >= 0) {
            float k = cy / g->ry;
            dx = g->rx * (1.0f - sqrtf(k < 1 ? 1 - k * k : 0));
        }
    }
    *x0 = l + dx; *x1 = r - dx;
    return 1;
}

static void blend_px(uint32_t *p, COLORREF c, float a)
{
    uint32_t v = *p;
    int ia, r, g, b;
    if (a <= 0.0f) return;
    if (a >= 1.0f) { *p = (v & 0xFF000000u) | (uint32_t)GetRValue(c) << 16 | (uint32_t)GetGValue(c) << 8 | GetBValue(c); return; }
    ia = (int)(a * 256.0f + 0.5f);
    r = (int)((v >> 16) & 255); g = (int)((v >> 8) & 255); b = (int)(v & 255);
    r += ((GetRValue(c) - r) * ia) >> 8;
    g += ((GetGValue(c) - g) * ia) >> 8;
    b += ((GetBValue(c) - b) * ia) >> 8;
    *p = (v & 0xFF000000u) | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

/* A coverage row onto the bitmap, through the clip region. */
static void put_row(Dc *d, int y, const float *cov, int x0, int x1, COLORREF c)
{
    uint32_t *row = d->bmp->bits + (size_t)y * d->bmp->w;
    float cl = -1e9f, cr = 1e9f;
    int x;
    if (d->has_clip && !clip_row(d, y + 0.5f, &cl, &cr)) return;
    for (x = x0; x < x1; x++) {
        float a = cov[x];
        if (a <= 0.002f) continue;
        if (x + 0.5f < cl || x + 0.5f > cr) continue;
        blend_px(&row[x], c, a > 1 ? 1 : a);
    }
}

typedef struct { float x; int w; } Cross;
static int cross_cmp(const void *a, const void *b)
{
    float d = ((const Cross *)a)->x - ((const Cross *)b)->x;
    return d < 0 ? -1 : d > 0;
}

static void span_add(float *cov, int w, float x0, float x1, float a)
{
    int i0, i1, i;
    if (x0 < 0) x0 = 0;
    if (x1 > (float)w) x1 = (float)w;
    if (x1 <= x0) return;
    i0 = (int)x0; i1 = (int)x1;
    if (i0 == i1) { cov[i0] += (x1 - x0) * a; return; }
    cov[i0] += ((float)(i0 + 1) - x0) * a;
    for (i = i0 + 1; i < i1; i++) cov[i] += a;
    if (i1 < w) cov[i1] += (x1 - (float)i1) * a;
}

#define SUBS 4
static void fill_path(Dc *d, Path *pa, COLORREF c, int evenodd)
{
    int W = d->bmp->w, H = d->bmp->h, y, ymin, ymax, i, cap = 0, xmin, xmax;
    float fy0 = 1e9f, fy1 = -1e9f, fx0 = 1e9f, fx1 = -1e9f;
    float *cov;
    Cross *cr = NULL;
    if (!pa->n || !d->bmp->bits) return;
    if (!evenodd) path_orient(pa);
    for (i = 0; i < pa->n; i++) {
        if (pa->p[i].y < fy0) fy0 = pa->p[i].y;
        if (pa->p[i].y > fy1) fy1 = pa->p[i].y;
        if (pa->p[i].x < fx0) fx0 = pa->p[i].x;
        if (pa->p[i].x > fx1) fx1 = pa->p[i].x;
    }
    ymin = (int)floorf(fy0); ymax = (int)ceilf(fy1);
    xmin = (int)floorf(fx0); xmax = (int)ceilf(fx1) + 1;
    if (d->has_clip) {
        if (ymin < d->clip.r.top) ymin = d->clip.r.top;
        if (ymax > d->clip.r.bottom) ymax = d->clip.r.bottom;
    }
    if (ymin < 0) ymin = 0;
    if (ymax > H) ymax = H;
    if (xmin < 0) xmin = 0;
    if (xmax > W) xmax = W;
    if (ymin >= ymax || xmin >= xmax) return;
    cov = (float *)calloc((size_t)W + 1, sizeof(float));
    if (!cov) return;
    for (y = ymin; y < ymax; y++) {
        int s, any = 0;
        for (s = 0; s < SUBS; s++) {
            float sy = (float)y + ((float)s + 0.5f) / SUBS;
            int nc = 0, c2, k, wind = 0;
            for (c2 = 0; c2 < pa->nc; c2++) {
                int st = pa->cs[c2], e = contour_end(pa, c2);
                for (k = st; k < e; k++) {
                    const Pt *a = &pa->p[k], *b = &pa->p[k + 1 < e ? k + 1 : st];
                    int dir;
                    float x;
                    if (a->y == b->y) continue;
                    if (a->y < b->y) { if (sy < a->y || sy >= b->y) continue; dir = 1; }
                    else { if (sy < b->y || sy >= a->y) continue; dir = -1; }
                    x = a->x + (sy - a->y) * (b->x - a->x) / (b->y - a->y);
                    if (nc == cap) { cap = cap ? cap * 2 : 64; cr = (Cross *)realloc(cr, sizeof(Cross) * cap); }
                    cr[nc].x = x; cr[nc].w = dir; nc++;
                }
            }
            if (nc < 2) continue;
            qsort(cr, nc, sizeof(Cross), cross_cmp);
            for (k = 0; k + 1 < nc; k++) {
                int inside;
                wind += cr[k].w;
                inside = evenodd ? ((k + 1) & 1) : wind != 0;
                if (inside) { span_add(cov, W, cr[k].x, cr[k + 1].x, 1.0f / SUBS); any = 1; }
            }
        }
        if (any) {
            put_row(d, y, cov, xmin, xmax, c);
            memset(cov + xmin, 0, sizeof(float) * (size_t)(xmax - xmin));
        }
    }
    free(cov);
    free(cr);
}

/* ---- shapes as paths ------------------------------------------------------------ */

static void add_round_rect(Path *pa, float l, float t, float r, float b, float rx, float ry)
{
    int n, i, k;
    if (r - l <= 0 || b - t <= 0) return;
    if (rx > (r - l) / 2) rx = (r - l) / 2;
    if (ry > (b - t) / 2) ry = (b - t) / 2;
    path_begin(pa);
    if (rx < 0.5f || ry < 0.5f) {
        path_pt(pa, l, t); path_pt(pa, r, t); path_pt(pa, r, b); path_pt(pa, l, b);
        return;
    }
    n = 4 + (int)((rx > ry ? rx : ry) / 3);
    if (n > 40) n = 40;
    for (k = 0; k < 4; k++) {
        float cx = (k == 0 || k == 3) ? r - rx : l + rx;
        float cy = (k < 2) ? b - ry : t + ry;
        for (i = 0; i <= n; i++) {
            float a = (float)(k * 90 + i * 90.0 / n) * 3.14159265f / 180.0f;
            path_pt(pa, cx + rx * cosf(a), cy + ry * sinf(a));
        }
    }
}

static void add_circle(Path *pa, float cx, float cy, float rad)
{
    add_round_rect(pa, cx - rad, cy - rad, cx + rad, cy + rad, rad, rad);
}

static void add_quad(Path *pa, Pt a, Pt b, float h)
{
    float dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy), nx, ny;
    if (len < 1e-4f) return;
    nx = -dy / len * h; ny = dx / len * h;
    path_begin(pa);
    path_pt(pa, a.x + nx, a.y + ny); path_pt(pa, b.x + nx, b.y + ny);
    path_pt(pa, b.x - nx, b.y - ny); path_pt(pa, a.x - nx, a.y - ny);
}

/* A pen along a polyline: quads, dashed by the pen's pattern; solid wide
 * pens get round joins and caps (a cosmetic/geometric GDI pen's default). */
static void stroke(Dc *d, const Pt *p, int n, int closed, const Pen *pen)
{
    Path pa = { 0 };
    float h = pen->width / 2, phase = 0;
    int i, di = 0, on = 1, segs = closed ? n : n - 1;
    if (pen->style == PS_NULL || n < 2) return;
    for (i = 0; i < segs; i++) {
        Pt a = p[i], b = p[(i + 1) % n];
        float dx = b.x - a.x, dy = b.y - a.y, len = sqrtf(dx * dx + dy * dy), pos = 0;
        if (len < 1e-4f) continue;
        if (!pen->ndash) {
            add_quad(&pa, a, b, h);
            if (pen->width > 1.5f && (closed || i > 0)) add_circle(&pa, a.x, a.y, h);
            continue;
        }
        while (pos < len) {
            float left = pen->dash[di] - phase, step = len - pos < left ? len - pos : left;
            if (on) {
                Pt s, e;
                s.x = a.x + dx * pos / len; s.y = a.y + dy * pos / len;
                e.x = a.x + dx * (pos + step) / len; e.y = a.y + dy * (pos + step) / len;
                add_quad(&pa, s, e, h);
            }
            pos += step; phase += step;
            if (phase >= pen->dash[di] - 1e-4f) { phase = 0; di = (di + 1) % pen->ndash; on = !on; }
        }
    }
    if (!pen->ndash && pen->width > 1.5f && !closed) {
        add_circle(&pa, p[0].x, p[0].y, h);
        add_circle(&pa, p[n - 1].x, p[n - 1].y, h);
    }
    fill_path(d, &pa, pen->c, 0);
    path_free(&pa);
}

/* The outline of a rounded box, as points (for dashed pens). */
static int round_rect_pts(Pt **out, float l, float t, float r, float b, float rx, float ry)
{
    Path pa = { 0 };
    add_round_rect(&pa, l, t, r, b, rx, ry);
    *out = pa.p;
    free(pa.cs);
    return pa.n;
}

static void shape(Dc *d, float l, float t, float r, float b, float rx, float ry)
{
    const Pen *pen = d->pen;
    if (r < l) { float x = l; l = r; r = x; }
    if (b < t) { float x = t; t = b; b = x; }
    if (!d->brush->null) {
        Path pa = { 0 };
        add_round_rect(&pa, l, t, r, b, rx, ry);
        fill_path(d, &pa, d->brush->c, 0);
        path_free(&pa);
    }
    if (pen->style == PS_NULL) return;
    if (pen->ndash) {
        Pt *p = NULL;
        float h = pen->inside ? pen->width / 2 : 0;
        int n = round_rect_pts(&p, l + h, t + h, r - h, b - h, rx - h, ry - h);
        stroke(d, p, n, 1, pen);
        free(p);
    } else {
        Path pa = { 0 };
        float o = pen->inside ? 0 : pen->width / 2, i = pen->inside ? pen->width : pen->width / 2;
        add_round_rect(&pa, l - o, t - o, r + o, b + o, rx > 0 ? rx + o : 0, ry > 0 ? ry + o : 0);
        if (r - l > 2 * i && b - t > 2 * i)
            add_round_rect(&pa, l + i, t + i, r - i, b - i, rx - i > 0 ? rx - i : 0, ry - i > 0 ? ry - i : 0);
        fill_path(d, &pa, pen->c, 1);
        path_free(&pa);
    }
}

/* ---- objects ---------------------------------------------------------------------- */

HPEN CreatePen(int style, int width, COLORREF c)
{
    Pen *p = (Pen *)calloc(1, sizeof *p);
    p->o.kind = K_PEN;
    p->style = style & PS_STYLE_MASK;
    p->inside = p->style == PS_INSIDEFRAME;
    if (p->inside) p->style = PS_SOLID;
    p->width = (float)(width < 1 ? 1 : width);
    p->c = c;
    if (p->style == PS_DOT) { p->ndash = 2; p->dash[0] = 2; p->dash[1] = 2; }
    else if (p->style == PS_DASH) { p->ndash = 2; p->dash[0] = 6; p->dash[1] = 3; }
    return p;
}

HPEN ExtCreatePen(DWORD style, DWORD width, const LOGBRUSH *lb, DWORD nstyle, const DWORD *dashes)
{
    Pen *p = (Pen *)CreatePen((int)(style & PS_STYLE_MASK) == PS_USERSTYLE ? PS_SOLID : (int)(style & PS_STYLE_MASK),
                              (int)width, lb ? lb->lbColor : 0);
    if ((style & PS_STYLE_MASK) == PS_USERSTYLE && dashes && nstyle) {
        DWORD i;
        p->ndash = (int)(nstyle > 8 ? 8 : nstyle);
        for (i = 0; i < (DWORD)p->ndash; i++) p->dash[i] = (float)(dashes[i] ? dashes[i] : 1);
    }
    return p;
}

HBRUSH CreateSolidBrush(COLORREF c)
{
    Brush *b = (Brush *)calloc(1, sizeof *b);
    b->o.kind = K_BRUSH;
    b->c = c;
    return b;
}

HGDIOBJ GetStockObject(int i)
{
    switch (i) {
    case NULL_BRUSH: return &s_null_brush;
    case NULL_PEN: return &s_null_pen;
    case WHITE_BRUSH: return &s_white_brush;
    case BLACK_BRUSH: return &s_black_brush;
    }
    return &s_black_pen;
}

BOOL DeleteObject(HGDIOBJ h)
{
    Obj *o = (Obj *)h;
    if (!o || o->stock) return TRUE;
    if (o->kind == K_BITMAP && ((Bitmap *)o)->owned) free(((Bitmap *)o)->bits);
    free(o);
    return TRUE;
}

static Dc *dc_of(HDC h) { return (Dc *)h; }

HDC CreateCompatibleDC(HDC unused)
{
    Dc *d = (Dc *)calloc(1, sizeof *d);
    (void)unused;
    s_one.bits = &s_one_px;
    d->bmp = &s_one;
    d->pen = &s_black_pen;
    d->brush = &s_white_brush;
    d->font = NULL;
    return d;
}

BOOL DeleteDC(HDC h) { free(h); return TRUE; }

HBITMAP CreateDIBSection(HDC dc, const BITMAPINFO *bi, UINT usage, void **bits, HANDLE sec, DWORD off)
{
    Bitmap *b;
    int w = bi->bmiHeader.biWidth, h = bi->bmiHeader.biHeight;
    (void)dc; (void)usage; (void)sec; (void)off;
    if (h < 0) h = -h;          /* top-down; a bottom-up one is drawn top-down too */
    if (w <= 0 || h <= 0 || bi->bmiHeader.biBitCount != 32) return NULL;
    b = (Bitmap *)calloc(1, sizeof *b);
    b->o.kind = K_BITMAP;
    b->w = w; b->h = h; b->owned = 1;
    b->bits = (uint32_t *)calloc((size_t)w * h, 4);
    if (!b->bits) { free(b); return NULL; }
    if (bits) *bits = b->bits;
    return b;
}

HBITMAP CreateCompatibleBitmap(HDC dc, int w, int h)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biBitCount = 32;
    return CreateDIBSection(dc, &bi, 0, NULL, NULL, 0);
}

uint32_t *am_gdi_bits(HDC h, int *w, int *hh)
{
    Dc *d = dc_of(h);
    if (w) *w = d->bmp->w;
    if (hh) *hh = d->bmp->h;
    return d->bmp == &s_one ? NULL : d->bmp->bits;
}

BOOL GdiFlush(void) { return TRUE; }

static Font *font_of(Dc *d);

HGDIOBJ SelectObject(HDC h, HGDIOBJ obj)
{
    Dc *d = dc_of(h);
    Obj *o = (Obj *)obj;
    void *old = NULL;
    if (!d || !o) return NULL;
    switch (o->kind) {
    case K_PEN: old = d->pen; d->pen = (Pen *)o; break;
    case K_BRUSH: old = d->brush; d->brush = (Brush *)o; break;
    case K_FONT: old = font_of(d); d->font = (Font *)o; break;
    case K_BITMAP: old = d->bmp; d->bmp = (Bitmap *)o; break;
    case K_RGN: SelectClipRgn(h, obj); return (HGDIOBJ)(intptr_t)1;
    }
    return old;
}

int SetBkMode(HDC h, int mode) { (void)h; (void)mode; return TRANSPARENT; }
COLORREF SetTextColor(HDC h, COLORREF c) { COLORREF o = dc_of(h)->text; dc_of(h)->text = c; return o; }
UINT SetTextAlign(HDC h, UINT a) { UINT o = dc_of(h)->align; dc_of(h)->align = a; return o; }

BOOL MoveToEx(HDC h, int x, int y, POINT *old)
{
    Dc *d = dc_of(h);
    if (old) *old = d->cur;
    d->cur.x = x; d->cur.y = y;
    return TRUE;
}

BOOL LineTo(HDC h, int x, int y)
{
    Dc *d = dc_of(h);
    Pt p[2];
    float k = d->pen->width <= 1.5f ? 0.5f : 0.0f;    /* a 1-pixel line on the pixel centres */
    p[0].x = d->cur.x + k; p[0].y = d->cur.y + k;
    p[1].x = x + k; p[1].y = y + k;
    stroke(d, p, 2, 0, d->pen);
    d->cur.x = x; d->cur.y = y;
    return TRUE;
}

int FillRect(HDC h, const RECT *r, HBRUSH br)
{
    Dc *d = dc_of(h);
    Brush *b = (Brush *)br;
    int x0 = r->left, x1 = r->right, y0 = r->top, y1 = r->bottom, y, x;
    if (!b || b->null || !d->bmp->bits) return 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > d->bmp->w) x1 = d->bmp->w;
    if (y1 > d->bmp->h) y1 = d->bmp->h;
    for (y = y0; y < y1; y++) {
        uint32_t *row = d->bmp->bits + (size_t)y * d->bmp->w;
        float cl = -1e9f, cr = 1e9f;
        if (d->has_clip && !clip_row(d, y + 0.5f, &cl, &cr)) continue;
        for (x = x0; x < x1; x++)
            if (x + 0.5f >= cl && x + 0.5f <= cr) blend_px(&row[x], b->c, 1.0f);
    }
    return 1;
}

BOOL RoundRect(HDC h, int l, int t, int r, int b, int w, int hh)
{
    shape(dc_of(h), (float)l, (float)t, (float)r, (float)b, w / 2.0f, hh / 2.0f);
    return TRUE;
}

BOOL Ellipse(HDC h, int l, int t, int r, int b)
{
    shape(dc_of(h), (float)l, (float)t, (float)r, (float)b, (r - l) / 2.0f, (b - t) / 2.0f);
    return TRUE;
}

BOOL Rectangle(HDC h, int l, int t, int r, int b)
{
    shape(dc_of(h), (float)l, (float)t, (float)r, (float)b, 0, 0);
    return TRUE;
}

BOOL Polygon(HDC h, const POINT *p, int n)
{
    Dc *d = dc_of(h);
    Pt *q;
    int i;
    if (n < 3) return FALSE;
    q = (Pt *)malloc(sizeof(Pt) * n);
    for (i = 0; i < n; i++) { q[i].x = (float)p[i].x; q[i].y = (float)p[i].y; }
    if (!d->brush->null) {
        Path pa = { 0 };
        path_begin(&pa);
        for (i = 0; i < n; i++) path_pt(&pa, q[i].x, q[i].y);
        fill_path(d, &pa, d->brush->c, 1);
        path_free(&pa);
    }
    stroke(d, q, n, 1, d->pen);
    free(q);
    return TRUE;
}

HRGN CreateRoundRectRgn(int l, int t, int r, int b, int w, int h)
{
    Rgn *g = (Rgn *)calloc(1, sizeof *g);
    g->o.kind = K_RGN;
    SetRect(&g->r, l, t, r, b);
    g->rx = w / 2.0f; g->ry = h / 2.0f;
    if (g->rx > (r - l) / 2.0f) g->rx = (r - l) / 2.0f;
    if (g->ry > (b - t) / 2.0f) g->ry = (b - t) / 2.0f;
    return g;
}

HRGN CreateRectRgn(int l, int t, int r, int b) { return CreateRoundRectRgn(l, t, r, b, 0, 0); }

int SelectClipRgn(HDC h, HRGN rgn)
{
    Dc *d = dc_of(h);
    if (!rgn) { d->has_clip = 0; return 1; }
    d->clip = *(Rgn *)rgn;
    d->has_clip = 1;
    return 2;
}

BOOL BitBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, DWORD rop)
{
    Dc *a = dc_of(dst), *b = dc_of(src);
    int j, i;
    (void)rop;
    for (j = 0; j < h; j++) {
        int dy = y + j, syy = sy + j;
        if (dy < 0 || dy >= a->bmp->h || syy < 0 || syy >= b->bmp->h) continue;
        for (i = 0; i < w; i++) {
            int dx = x + i, sxx = sx + i;
            if (dx < 0 || dx >= a->bmp->w || sxx < 0 || sxx >= b->bmp->w) continue;
            a->bmp->bits[(size_t)dy * a->bmp->w + dx] = b->bmp->bits[(size_t)syy * b->bmp->w + sxx];
        }
    }
    return TRUE;
}

/* ---- fonts ------------------------------------------------------------------------ */

static FontFile *s_files[32];
static int s_nfiles;
static FontFile *s_fallback[4];
static int s_nfallback = -1;

static uint16_t be16(const unsigned char *p) { return (uint16_t)(p[0] << 8 | p[1]); }

static FontFile *load_file(const char *path, int index)
{
    FILE *f;
    long n;
    FontFile *ff;
    int i, off;
    uint32_t os2;
    for (i = 0; i < s_nfiles; i++)
        if (!strcmp(s_files[i]->path, path) && s_files[i]->index == index) return s_files[i];
    if (s_nfiles == 32 || !(f = fopen(path, "rb"))) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    ff = (FontFile *)calloc(1, sizeof *ff);
#ifdef __ANDROID__                              /* the Japanese font is 19 MB: mapped, not read */
    ff->data = (unsigned char *)mmap(NULL, (size_t)n, PROT_READ, MAP_PRIVATE, fileno(f), 0);
    fclose(f);
    if (ff->data == MAP_FAILED) { free(ff); return NULL; }
    off = stbtt_GetFontOffsetForIndex(ff->data, index);
    if (off < 0 || !stbtt_InitFont(&ff->info, ff->data, off)) { munmap(ff->data, (size_t)n); free(ff); return NULL; }
#else
    ff->data = (unsigned char *)malloc((size_t)n);
    if (!ff->data || fread(ff->data, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(ff->data); free(ff); return NULL; }
    fclose(f);
    off = stbtt_GetFontOffsetForIndex(ff->data, index);
    if (off < 0 || !stbtt_InitFont(&ff->info, ff->data, off)) { free(ff->data); free(ff); return NULL; }
#endif
    snprintf(ff->path, sizeof ff->path, "%s", path);
    ff->index = index;
    {
        int a, d, g;
        stbtt_GetFontVMetrics(&ff->info, &a, &d, &g);
        ff->win_asc = (float)a; ff->win_desc = (float)-d;
    }
    ff->upem = (float)be16(ff->data + ff->info.head + 18);
    os2 = stbtt__find_table(ff->data, (stbtt_uint32)off, "OS/2");
    if (os2) {                                  /* GDI's metrics: usWinAscent/Descent, xAvgCharWidth */
        ff->avg = (float)(int16_t)be16(ff->data + os2 + 2);
        ff->win_asc = (float)be16(ff->data + os2 + 74);
        ff->win_desc = (float)be16(ff->data + os2 + 76);
    }
    if (ff->avg <= 0) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&ff->info, 'x', &adv, &lsb);
        ff->avg = (float)adv;
    }
    s_files[s_nfiles++] = ff;
    return ff;
}

/* fc-match's best file for a pattern; family: what it matched. */
static int fc_match(const char *pattern, char *file, size_t fn, int *index, char *family, size_t famn)
{
#ifdef __ANDROID__                              /* no fontconfig: scan_fallback, fallbacks */
    (void)pattern; (void)file; (void)fn; (void)index; (void)family; (void)famn;
    return 0;
#else
    char cmd[512], buf[1200];
    FILE *p;
    size_t got;
    char *a, *b;
    snprintf(cmd, sizeof cmd, "fc-match -f '%%{family[0]}\\n%%{file}\\n%%{index}\\n' '%s' 2>/dev/null", pattern);
    if (!(p = popen(cmd, "r"))) return 0;
    got = fread(buf, 1, sizeof buf - 1, p);
    pclose(p);
    buf[got] = 0;
    if (!(a = strchr(buf, '\n'))) return 0;
    *a++ = 0;
    if (!(b = strchr(a, '\n'))) return 0;
    *b++ = 0;
    snprintf(family, famn, "%s", buf);
    snprintf(file, fn, "%s", a);
    *index = atoi(b) & 0xFFFF;                  /* above that: a variable font's named instance */
    return file[0] != 0;
#endif
}

/* No fontconfig: a known file somewhere under the system's font folders. */
static int find_file(const char *dir, const char *name, char *out, size_t n, int depth)
{
    DIR *d;
    struct dirent *e;
    int found = 0;
    if (depth > 4 || !(d = opendir(dir))) return 0;
    while (!found && (e = readdir(d))) {
        char p[1024];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (!strcasecmp(e->d_name, name)) { snprintf(out, n, "%s", p); found = 1; break; }
        if (!stat(p, &st) && S_ISDIR(st.st_mode)) found = find_file(p, name, out, n, depth + 1);
    }
    closedir(d);
    return found;
}

static FontFile *scan_fallback(int bold, int mono)
{
#ifdef __ANDROID__
    /* The system's fonts. Newer versions keep Roboto's weights in one variable file, which stb_truetype draws as
     * Regular only: Source Sans Pro is there in bold. */
    static const char *const f_mono[] = { "DroidSansMono", NULL }, *const f_bold[] = { "Roboto-Bold", "SourceSansPro-Bold", "NotoSans-Bold", "Roboto-Regular", NULL },
                      *const f_reg[] = { "RobotoStatic-Regular", "Roboto-Regular", "SourceSansPro-Regular", NULL };
    const char *const *l = mono ? f_mono : bold ? f_bold : f_reg;
    for (; *l; l++) {
        char path[128];
        FontFile *f;
        snprintf(path, sizeof path, "/system/fonts/%s.ttf", *l);
        if ((f = load_file(path, 0))) return f;
    }
    return mono ? scan_fallback(bold, 0) : NULL;
#else
    static const char *const sans[] = { "DejaVuSans-Bold.ttf", "NotoSans-Bold.ttf", "LiberationSans-Bold.ttf",
                                        "DejaVuSans.ttf", "NotoSans-Regular.ttf", "LiberationSans-Regular.ttf" };
    static const char *const mon[] = { "DejaVuSansMono-Bold.ttf", "LiberationMono-Bold.ttf", "DejaVuSansMono.ttf" };
    const char *const *list = mono ? mon : sans;
    int n = mono ? 3 : 6, i;
    char path[1024];
    for (i = bold ? 0 : n / 2; i < n; i++) {
        FontFile *f;
        if ((find_file("/usr/share/fonts", list[i], path, sizeof path, 0)
             || find_file("/usr/local/share/fonts", list[i], path, sizeof path, 0))
            && (f = load_file(path, 0)))
            return f;
    }
    return mono ? scan_fallback(bold, 0) : NULL;
#endif
}

typedef struct { char face[LF_FACESIZE]; int weight, italic; FontFile *f; } FaceMap;
static FaceMap s_map[32];
static int s_nmap;

static int fc_weight(int w)
{
    return w >= 850 ? 210 : w >= 750 ? 205 : w >= 650 ? 200 : w >= 550 ? 180 : w >= 450 ? 100 : 80;
}

static FontFile *resolve(const char *face, int weight, int italic)
{
    char pat[256], file[1024], fam[256];
    int i, idx, fw = fc_weight(weight), mono, cond;
    FontFile *f = NULL;
    for (i = 0; i < s_nmap; i++)
        if (!strcasecmp(s_map[i].face, face) && s_map[i].weight == weight && s_map[i].italic == italic)
            return s_map[i].f;
    mono = strcasestr(face, "Consolas") || strcasestr(face, "Courier") || strcasestr(face, "Mono");
    cond = strcasestr(face, "Condensed") || strcasestr(face, "Narrow");
    /* the Windows font itself, when it is installed */
    snprintf(pat, sizeof pat, "%s:weight=%d%s", face, fw, italic ? ":slant=100" : "");
    if (fc_match(pat, file, sizeof file, &idx, fam, sizeof fam) && !strncasecmp(fam, face, strlen(fam))
        && strlen(fam) >= 5)
        f = load_file(file, idx);
    if (!f) {
        snprintf(pat, sizeof pat, "%s:weight=%d%s%s", mono ? "monospace" : "sans-serif", fw,
                 cond ? ":width=75" : "", italic ? ":slant=100" : "");
        if (fc_match(pat, file, sizeof file, &idx, fam, sizeof fam)) f = load_file(file, idx);
    }
    if (!f) f = scan_fallback(weight >= 600, mono);
    if (s_nmap < 32) {
        snprintf(s_map[s_nmap].face, LF_FACESIZE, "%s", face);
        s_map[s_nmap].weight = weight; s_map[s_nmap].italic = italic; s_map[s_nmap].f = f;
        s_nmap++;
    }
    if (f) fprintf(stderr, "[GDI] font \"%s\" %d: %s\n", face, weight, f->path);
    else fprintf(stderr, "[GDI] no font for \"%s\": install fontconfig and a sans-serif font\n", face);
    return f;
}

/* Fonts for the characters a face lacks (Japanese, ...). */
static void fallbacks(void)
{
    static const char *const pats[] = { "sans-serif:lang=ja:weight=200", "sans-serif:lang=ko:weight=200",
                                        "sans-serif:lang=zh-cn:weight=200", "sans-serif:weight=200" };
    int i;
    if (s_nfallback >= 0) return;
    s_nfallback = 0;
#ifdef __ANDROID__
    {
        FontFile *f = load_file("/system/fonts/NotoSansCJK-Regular.ttc", 0);      /* 0: the Japanese shapes */
        if (f) s_fallback[s_nfallback++] = f;
    }
#endif
    for (i = 0; i < 4; i++) {
        char file[1024], fam[256];
        int idx, k, dup = 0;
        FontFile *f = NULL;
        if (fc_match(pats[i], file, sizeof file, &idx, fam, sizeof fam)) f = load_file(file, idx);
        if (!f) {       /* Fedora's Noto CJK is a variable font with CFF2 outlines, which stb_truetype cannot draw */
            char tt[128];
            snprintf(tt, sizeof tt, "%s:fontformat=TrueType:variable=false", pats[i]);
            if (fc_match(tt, file, sizeof file, &idx, fam, sizeof fam)) f = load_file(file, idx);
        }
        if (!f) continue;
        for (k = 0; k < s_nfallback; k++) if (s_fallback[k] == f) dup = 1;
        if (!dup) s_fallback[s_nfallback++] = f;
    }
}

static void font_setup(Font *fo)
{
    FontFile *f;
    int px;
    pthread_mutex_lock(&s_font_lock);
    f = resolve(fo->lf.lfFaceName[0] ? fo->lf.lfFaceName : "Segoe UI", fo->lf.lfWeight ? fo->lf.lfWeight : 400,
                fo->lf.lfItalic);
    fallbacks();
    pthread_mutex_unlock(&s_font_lock);
    fo->file = f;
    if (!f) { fo->sx = fo->sy = 0; fo->asc = 12; fo->desc = 4; fo->avgw = 7; return; }
    px = fo->lf.lfHeight;
    if (px == 0) px = -16;
    if (px < 0) fo->sy = (float)-px / f->upem;                      /* the em */
    else fo->sy = (float)px / (f->win_asc + f->win_desc);           /* the cell */
    fo->sx = fo->sy;
    if (fo->lf.lfWidth > 0 && f->avg > 0) fo->sx = (float)fo->lf.lfWidth / f->avg;
    fo->asc = (int)(f->win_asc * fo->sy + 0.5f);
    fo->desc = (int)(f->win_desc * fo->sy + 0.5f);
    fo->avgw = (int)(f->avg * fo->sx + 0.5f);
}

HFONT CreateFontIndirectA(const LOGFONTA *lf)
{
    Font *f = (Font *)calloc(1, sizeof *f);
    f->o.kind = K_FONT;
    f->lf = *lf;
    font_setup(f);
    return f;
}

HFONT CreateFontA(int h, int w, int esc, int orient, int weight, DWORD italic, DWORD underline,
                  DWORD strike, DWORD charset, DWORD outprec, DWORD clipprec, DWORD quality,
                  DWORD pitch, const char *face)
{
    LOGFONTA lf;
    (void)esc; (void)orient; (void)underline; (void)strike; (void)charset; (void)outprec; (void)clipprec;
    (void)quality; (void)pitch;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = h; lf.lfWidth = w; lf.lfWeight = weight; lf.lfItalic = (BYTE)italic;
    snprintf(lf.lfFaceName, LF_FACESIZE, "%s", face ? face : "");
    return CreateFontIndirectA(&lf);
}

static Font *font_of(Dc *d)
{
    if (d->font) return d->font;
    if (!s_default_font) s_default_font = (Font *)CreateFontA(-16, 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, 0, 0, "Segoe UI");
    return s_default_font;
}

int GetObjectA(HGDIOBJ o, int size, void *out)
{
    Obj *ob = (Obj *)o;
    if (ob && ob->kind == K_FONT && size >= (int)sizeof(LOGFONTA)) {
        memcpy(out, &((Font *)ob)->lf, sizeof(LOGFONTA));
        return sizeof(LOGFONTA);
    }
    return 0;
}

/* The face (and its scale) that has codepoint cp. */
static int glyph_for(const Font *fo, int cp, FontFile **ff, float *sx, float *sy)
{
    int g, i;
    if (!fo->file) return 0;
    if ((g = stbtt_FindGlyphIndex(&fo->file->info, cp)) != 0 || cp < 0x80) {
        *ff = fo->file; *sx = fo->sx; *sy = fo->sy;
        return g;
    }
    for (i = 0; i < s_nfallback; i++)
        if ((g = stbtt_FindGlyphIndex(&s_fallback[i]->info, cp)) != 0) {
            FontFile *f = s_fallback[i];
            float em = fo->sy * fo->file->upem;               /* the same em size */
            *ff = f; *sy = em / f->upem; *sx = *sy * (fo->sx / fo->sy);
            return g;
        }
    *ff = fo->file; *sx = fo->sx; *sy = fo->sy;
    return 0;
}

static int advance(const Font *fo, int cp)
{
    FontFile *ff;
    float sx, sy;
    int g = glyph_for(fo, cp, &ff, &sx, &sy), adv, lsb;
    if (!fo->file) return fo->avgw;
    stbtt_GetGlyphHMetrics(&ff->info, g, &adv, &lsb);
    return (int)(adv * sx + 0.5f);                 /* GDI: whole pixels per character */
}

/* UTF-8 (the A functions) and UTF-16 (the W ones) to codepoints. */
static int cps_from_a(const char *s, int n, int *out, int cap)
{
    int i = 0, k = 0;
    if (n < 0) n = (int)strlen(s);
    while (i < n && k < cap) {
        unsigned c = (unsigned char)s[i];
        int cp = (int)c, len = 1;
        if (c >= 0xF0 && i + 3 < n + 1 && (s[i + 1] & 0xC0) == 0x80) { cp = (int)(((c & 7) << 18) | ((s[i + 1] & 63) << 12) | ((s[i + 2] & 63) << 6) | (s[i + 3] & 63)); len = 4; }
        else if (c >= 0xE0 && i + 2 < n + 1 && (s[i + 1] & 0xC0) == 0x80) { cp = (int)(((c & 15) << 12) | ((s[i + 1] & 63) << 6) | (s[i + 2] & 63)); len = 3; }
        else if (c >= 0xC0 && i + 1 < n && (s[i + 1] & 0xC0) == 0x80) { cp = (int)(((c & 31) << 6) | (s[i + 1] & 63)); len = 2; }
        out[k++] = cp; i += len;
    }
    return k;
}

static int cps_from_w(const WCHAR *s, int n, int *out, int cap)
{
    int i = 0, k = 0;
    if (n < 0) { n = 0; while (s[n]) n++; }
    while (i < n && k < cap) {
        int c = s[i++];
        if (c >= 0xD800 && c < 0xDC00 && i < n && s[i] >= 0xDC00 && s[i] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (s[i++] - 0xDC00);
        out[k++] = c;
    }
    return k;
}

static int width_of(const Font *fo, const int *cp, int n)
{
    int i, w = 0;
    for (i = 0; i < n; i++) w += advance(fo, cp[i]);
    return w;
}

/* Codepoints at a baseline, clipped to *box (and the region). */
static void draw_cps(Dc *d, const Font *fo, int x, int base, const int *cp, int n, const RECT *box)
{
    int i;
    float pen = (float)x;
    if (!fo->file || !d->bmp->bits) return;
    for (i = 0; i < n; i++) {
        FontFile *ff;
        float sx, sy, shift;
        int g = glyph_for(fo, cp[i], &ff, &sx, &sy), x0, y0, x1, y1, w, h, gx, gy, ox, oy;
        unsigned char *bm;
        shift = pen - floorf(pen);
        stbtt_GetGlyphBitmapBoxSubpixel(&ff->info, g, sx, sy, shift, 0, &x0, &y0, &x1, &y1);
        w = x1 - x0; h = y1 - y0;
        if (w > 0 && h > 0 && (bm = (unsigned char *)malloc((size_t)w * h))) {
            stbtt_MakeGlyphBitmapSubpixel(&ff->info, bm, w, h, w, sx, sy, shift, 0, g);
            ox = (int)floorf(pen) + x0; oy = base + y0;
            for (gy = 0; gy < h; gy++) {
                int yy = oy + gy;
                float cl = -1e9f, cr = 1e9f;
                if (yy < 0 || yy >= d->bmp->h) continue;
                if (box && (yy < box->top || yy >= box->bottom)) continue;
                if (d->has_clip && !clip_row(d, yy + 0.5f, &cl, &cr)) continue;
                for (gx = 0; gx < w; gx++) {
                    int xx = ox + gx;
                    unsigned a = bm[gy * w + gx];
                    if (!a || xx < 0 || xx >= d->bmp->w) continue;
                    if (box && (xx < box->left || xx >= box->right)) continue;
                    if (xx + 0.5f < cl || xx + 0.5f > cr) continue;
                    blend_px(&d->bmp->bits[(size_t)yy * d->bmp->w + xx], d->text, a / 255.0f);
                }
            }
            free(bm);
        }
        pen += (float)advance(fo, cp[i]);
    }
}

BOOL TextOutA(HDC h, int x, int y, const char *s, int n)
{
    Dc *d = dc_of(h);
    Font *fo = font_of(d);
    int cp[512], k = cps_from_a(s, n, cp, 512), w = width_of(fo, cp, k), base;
    if ((d->align & TA_BASELINE) == TA_BASELINE) base = y;
    else if (d->align & TA_BOTTOM) base = y - fo->desc;
    else base = y + fo->asc;
    if ((d->align & TA_CENTER) == TA_CENTER) x -= w / 2;
    else if (d->align & TA_RIGHT) x -= w;
    draw_cps(d, fo, x, base, cp, k, NULL);
    return TRUE;
}

static int draw_text(Dc *d, int *cp, int n, RECT *r, UINT fmt)
{
    Font *fo = font_of(d);
    int w, x, top, rw = r->right - r->left, lh = fo->asc + fo->desc;
    if ((fmt & DT_WORDBREAK) && !(fmt & (DT_SINGLELINE | DT_CALCRECT))) {
        /* GDI's word wrap: each line as much as fits, broken after the last space (or where it fills), and at
         * line feeds; lines below the rectangle are left out */
        int at = 0, y = r->top;
        while (at < n && y < r->bottom) {
            int end = at, space = -1, cut;
            RECT lr = *r;
            while (end < n && cp[end] != '\n' && width_of(fo, cp + at, end - at + 1) <= rw) {
                if (cp[end] == ' ') space = end;
                end++;
            }
            cut = end < n && cp[end] != '\n' && space > at ? space : end;
            if (cut == at) cut = at + 1;
            lr.top = y;
            draw_text(d, cp + at, cut - at, &lr, fmt & ~(DT_WORDBREAK | DT_END_ELLIPSIS));
            y += lh;
            at = cut;
            while (at < n && (cp[at] == ' ' || cp[at] == '\n')) at++;
        }
        return y - r->top;
    }
    w = width_of(fo, cp, n);
    if ((fmt & DT_END_ELLIPSIS) && w > rw) {
        int dots[3] = { '.', '.', '.' }, dw = width_of(fo, dots, 3);
        while (n > 0 && width_of(fo, cp, n) + dw > rw) n--;
        cp[n] = '.'; cp[n + 1] = '.'; cp[n + 2] = '.';
        n += 3;
        w = width_of(fo, cp, n);
    }
    if (fmt & DT_CALCRECT) { r->right = r->left + w; r->bottom = r->top + lh; return lh; }
    if (fmt & DT_CENTER) x = r->left + (rw - w) / 2;
    else if (fmt & DT_RIGHT) x = r->right - w;
    else x = r->left;
    if ((fmt & DT_SINGLELINE) && (fmt & DT_VCENTER)) top = r->top + (r->bottom - r->top - lh) / 2;
    else if ((fmt & DT_SINGLELINE) && (fmt & DT_BOTTOM)) top = r->bottom - lh;
    else top = r->top;
    draw_cps(d, fo, x, top + fo->asc, cp, n, (fmt & DT_NOCLIP) ? NULL : r);
    return lh;
}

int DrawTextW(HDC h, const WCHAR *s, int n, RECT *r, UINT fmt)
{
    int cp[1024], k = cps_from_w(s, n, cp, 1020);
    return draw_text(dc_of(h), cp, k, r, fmt);
}

int DrawTextA(HDC h, const char *s, int n, RECT *r, UINT fmt)
{
    int cp[1024], k = cps_from_a(s, n, cp, 1020);
    return draw_text(dc_of(h), cp, k, r, fmt);
}

BOOL GetTextExtentPoint32W(HDC h, const WCHAR *s, int n, SIZE *sz)
{
    Font *fo = font_of(dc_of(h));
    int cp[1024], k = cps_from_w(s, n, cp, 1024);
    sz->cx = width_of(fo, cp, k);
    sz->cy = fo->asc + fo->desc;
    return TRUE;
}

BOOL GetTextExtentPoint32A(HDC h, const char *s, int n, SIZE *sz)
{
    Font *fo = font_of(dc_of(h));
    int cp[1024], k = cps_from_a(s, n, cp, 1024);
    sz->cx = width_of(fo, cp, k);
    sz->cy = fo->asc + fo->desc;
    return TRUE;
}

/* fit counts UTF-16 units, as GDI does. */
BOOL GetTextExtentExPointW(HDC h, const WCHAR *s, int n, int maxw, int *fit, int *dx, SIZE *sz)
{
    Font *fo = font_of(dc_of(h));
    int i = 0, w = 0, k = 0;
    while (i < n) {
        int c = s[i], len = 1, a;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) { c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00); len = 2; }
        a = advance(fo, c);
        if (w + a <= maxw) k = i + len;
        w += a;
        if (dx) { dx[i] = w; if (len == 2) dx[i + 1] = w; }
        i += len;
    }
    if (fit) *fit = k;
    sz->cx = w;
    sz->cy = fo->asc + fo->desc;
    return TRUE;
}

BOOL GetTextMetricsA(HDC h, TEXTMETRICA *tm)
{
    Font *fo = font_of(dc_of(h));
    memset(tm, 0, sizeof *tm);
    tm->tmAscent = fo->asc;
    tm->tmDescent = fo->desc;
    tm->tmHeight = fo->asc + fo->desc;
    tm->tmAveCharWidth = fo->avgw;
    tm->tmMaxCharWidth = fo->avgw * 2;
    tm->tmWeight = fo->lf.lfWeight;
    tm->tmInternalLeading = fo->file ? tm->tmHeight - (int)(fo->file->upem * fo->sy + 0.5f) : 0;
    return TRUE;
}

int GetTextFaceA(HDC h, int n, char *out)
{
    Font *fo = font_of(dc_of(h));
    snprintf(out, (size_t)n, "%s", fo->lf.lfFaceName);   /* the face asked for: resolve() stands in for it */
    return (int)strlen(out);
}

DWORD GetGlyphOutlineA(HDC h, UINT ch, UINT fmt, GLYPHMETRICS *gm, DWORD n, void *buf, const MAT2 *m)
{
    Font *fo = font_of(dc_of(h));
    FontFile *ff;
    float sx, sy;
    int g, x0, y0, x1, y1;
    (void)n; (void)buf; (void)m;
    if (fmt != GGO_METRICS || !fo->file) return GDI_ERROR;
    g = glyph_for(fo, (int)ch, &ff, &sx, &sy);
    stbtt_GetGlyphBitmapBox(&ff->info, g, sx, sy, &x0, &y0, &x1, &y1);
    gm->gmBlackBoxX = (UINT)(x1 - x0); gm->gmBlackBoxY = (UINT)(y1 - y0);
    gm->gmptGlyphOrigin.x = x0; gm->gmptGlyphOrigin.y = -y0;
    gm->gmCellIncX = (short)advance(fo, (int)ch); gm->gmCellIncY = 0;
    return 0;
}
