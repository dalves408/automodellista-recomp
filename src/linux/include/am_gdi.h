/*
 * Linux: the part of Win32 GDI the menus draw with (src/am_ui.c, am_menu.c,
 * am_overlay.c, am_music_title.c, config_main.c), implemented in
 * src/linux/am_gdi.c on 32-bit top-down bitmaps: anti-aliased shapes, pens
 * (solid, inside-frame, dotted, dashed), one rounded clip region, and text
 * through stb_truetype with the system's fonts (fontconfig's fc-match picks
 * the closest to each Windows face name). Included by the shim <windows.h>.
 */
#ifndef AM_GDI_H
#define AM_GDI_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void *HGDIOBJ, *HPEN, *HBRUSH, *HFONT, *HRGN;

#define RGB(r, g, b)  ((COLORREF)(((BYTE)(r)) | ((WORD)((BYTE)(g)) << 8) | ((DWORD)(BYTE)(b) << 16)))
#define GetRValue(c)  ((BYTE)(c))
#define GetGValue(c)  ((BYTE)((c) >> 8))
#define GetBValue(c)  ((BYTE)((c) >> 16))

#define LF_FACESIZE 32
typedef struct {
    LONG lfHeight, lfWidth, lfEscapement, lfOrientation, lfWeight;
    BYTE lfItalic, lfUnderline, lfStrikeOut, lfCharSet, lfOutPrecision, lfClipPrecision, lfQuality,
         lfPitchAndFamily;
    char lfFaceName[LF_FACESIZE];
} LOGFONTA;
typedef struct { UINT lbStyle; COLORREF lbColor; ULONG_PTR lbHatch; } LOGBRUSH;
typedef struct {
    LONG tmHeight, tmAscent, tmDescent, tmInternalLeading, tmExternalLeading, tmAveCharWidth,
         tmMaxCharWidth, tmWeight, tmOverhang, tmDigitizedAspectX, tmDigitizedAspectY;
    BYTE tmFirstChar, tmLastChar, tmDefaultChar, tmBreakChar, tmItalic, tmUnderlined, tmStruckOut,
         tmPitchAndFamily, tmCharSet;
} TEXTMETRICA;
typedef struct { WORD fract; short value; } FIXED;
typedef struct { FIXED eM11, eM12, eM21, eM22; } MAT2;
typedef struct {
    UINT gmBlackBoxX, gmBlackBoxY;
    POINT gmptGlyphOrigin;
    short gmCellIncX, gmCellIncY;
} GLYPHMETRICS;
typedef struct {
    DWORD biSize; LONG biWidth, biHeight; WORD biPlanes, biBitCount;
    DWORD biCompression, biSizeImage; LONG biXPelsPerMeter, biYPelsPerMeter;
    DWORD biClrUsed, biClrImportant;
} BITMAPINFOHEADER;
typedef struct { BYTE rgbBlue, rgbGreen, rgbRed, rgbReserved; } RGBQUAD;
typedef struct { BITMAPINFOHEADER bmiHeader; RGBQUAD bmiColors[1]; } BITMAPINFO;

#define FW_NORMAL 400
#define FW_SEMIBOLD 600
#define FW_BOLD 700
#define FW_HEAVY 900
#define FW_BLACK 900
#define DEFAULT_CHARSET 1
#define OUT_TT_PRECIS 4
#define OUT_TT_ONLY_PRECIS 7
#define ANTIALIASED_QUALITY 4
#define CLEARTYPE_QUALITY 5
#define TRANSPARENT 1
#define OPAQUE 2
#define TA_LEFT 0
#define TA_TOP 0
#define TA_RIGHT 2
#define TA_CENTER 6
#define TA_BOTTOM 8
#define TA_BASELINE 24
#define DT_TOP 0
#define DT_LEFT 0
#define DT_CENTER 1
#define DT_RIGHT 2
#define DT_VCENTER 4
#define DT_BOTTOM 8
#define DT_WORDBREAK 0x10
#define DT_SINGLELINE 0x20
#define DT_NOCLIP 0x100
#define DT_CALCRECT 0x400
#define DT_NOPREFIX 0x800
#define DT_END_ELLIPSIS 0x8000
#define PS_SOLID 0
#define PS_DASH 1
#define PS_DOT 2
#define PS_NULL 5
#define PS_INSIDEFRAME 6
#define PS_USERSTYLE 7
#define PS_ENDCAP_FLAT 0x200
#define PS_GEOMETRIC 0x10000
#define PS_STYLE_MASK 0xF
#define BS_SOLID 0
#define BS_NULL 1
#define NULL_BRUSH 5
#define NULL_PEN 8
#define WHITE_BRUSH 0
#define BLACK_BRUSH 4
#define DIB_RGB_COLORS 0
#define BI_RGB 0
#define GGO_METRICS 0
#define GDI_ERROR 0xFFFFFFFFu
#define SRCCOPY 0x00CC0020

/* The mouse messages am_menu.c takes (the Linux window hands it these). */
#ifndef WM_MOUSEMOVE
#define WM_MOUSEMOVE   0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP   0x0202
#define WM_LBUTTONDBLCLK 0x0203
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP   0x0205
#define WM_MOUSEWHEEL  0x020A
#endif

HFONT   CreateFontA(int h, int w, int esc, int orient, int weight, DWORD italic, DWORD underline,
                    DWORD strike, DWORD charset, DWORD outprec, DWORD clipprec, DWORD quality,
                    DWORD pitch, const char *face);
HFONT   CreateFontIndirectA(const LOGFONTA *lf);
HPEN    CreatePen(int style, int width, COLORREF c);
HPEN    ExtCreatePen(DWORD style, DWORD width, const LOGBRUSH *lb, DWORD nstyle, const DWORD *dashes);
HBRUSH  CreateSolidBrush(COLORREF c);
HGDIOBJ GetStockObject(int i);
BOOL    DeleteObject(HGDIOBJ o);
HGDIOBJ SelectObject(HDC dc, HGDIOBJ o);
int     GetObjectA(HGDIOBJ o, int size, void *out);
HDC     CreateCompatibleDC(HDC dc);
BOOL    DeleteDC(HDC dc);
HBITMAP CreateDIBSection(HDC dc, const BITMAPINFO *bi, UINT usage, void **bits, HANDLE sec, DWORD off);
HBITMAP CreateCompatibleBitmap(HDC dc, int w, int h);
BOOL    GdiFlush(void);
int     SetBkMode(HDC dc, int mode);
COLORREF SetTextColor(HDC dc, COLORREF c);
UINT    SetTextAlign(HDC dc, UINT align);
BOOL    MoveToEx(HDC dc, int x, int y, POINT *old);
BOOL    LineTo(HDC dc, int x, int y);
int     FillRect(HDC dc, const RECT *r, HBRUSH br);
BOOL    RoundRect(HDC dc, int l, int t, int r, int b, int w, int h);
BOOL    Ellipse(HDC dc, int l, int t, int r, int b);
BOOL    Rectangle(HDC dc, int l, int t, int r, int b);
BOOL    Polygon(HDC dc, const POINT *p, int n);
HRGN    CreateRoundRectRgn(int l, int t, int r, int b, int w, int h);
HRGN    CreateRectRgn(int l, int t, int r, int b);
int     SelectClipRgn(HDC dc, HRGN rgn);
BOOL    TextOutA(HDC dc, int x, int y, const char *s, int n);
int     DrawTextW(HDC dc, const WCHAR *s, int n, RECT *r, UINT fmt);
int     DrawTextA(HDC dc, const char *s, int n, RECT *r, UINT fmt);
BOOL    GetTextExtentPoint32W(HDC dc, const WCHAR *s, int n, SIZE *sz);
BOOL    GetTextExtentPoint32A(HDC dc, const char *s, int n, SIZE *sz);
BOOL    GetTextExtentExPointW(HDC dc, const WCHAR *s, int n, int maxw, int *fit, int *dx, SIZE *sz);
BOOL    GetTextMetricsA(HDC dc, TEXTMETRICA *tm);
int     GetTextFaceA(HDC dc, int n, char *out);
DWORD   GetGlyphOutlineA(HDC dc, UINT ch, UINT fmt, GLYPHMETRICS *gm, DWORD n, void *buf, const MAT2 *m);
BOOL    BitBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, DWORD rop);

/* The bitmap selected into a DC: pixels (0xAARRGGBB, top-down), size. */
uint32_t *am_gdi_bits(HDC dc, int *w, int *h);

static inline BOOL SetRect(RECT *r, int l, int t, int ri, int b)
{ r->left = l; r->top = t; r->right = ri; r->bottom = b; return TRUE; }
static inline BOOL OffsetRect(RECT *r, int dx, int dy)
{ r->left += dx; r->right += dx; r->top += dy; r->bottom += dy; return TRUE; }
static inline BOOL InflateRect(RECT *r, int dx, int dy)
{ r->left -= dx; r->right += dx; r->top -= dy; r->bottom += dy; return TRUE; }

#ifdef __cplusplus
}
#endif
#endif
