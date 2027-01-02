/*
 * am_prompts.c -- button symbols that match what the player holds.
 *
 * The game draws its button prompts from pictures (texture atlases) that hold
 * the Xbox controller's buttons among other art. When something else is in use
 * d3d11_backend.c samples a copy of such a picture with the symbols painted
 * over: a PlayStation or Nintendo controller's, a current Xbox one's (LT, RT,
 * LB, RB in place of L, R, white and black), or the keys bound to them. This
 * file knows where the symbols are and draws them (am_ui_prompt, the menu's
 * own drawing); the pictures are told by their content's hash.
 *
 * Which: the setting, or by itself the device pressed last. A racing wheel's
 * buttons, having no common names, show as the numbers the wheel buttons page
 * has for them; what it has no input for, as the keyboard's key. The
 * on-screen controls carry the game's own names, so they keep its symbols.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_prompts.h"
#include "am_ui.h"

/* SDL_GamepadType, SDL 3 */
enum { PAD_PS3 = 4, PAD_PS4, PAD_PS5, PAD_SWITCH, PAD_JOY_L, PAD_JOY_R, PAD_JOY_PAIR, PAD_GAMECUBE };
/* the setting's values */
enum { PICK_AUTO, PICK_XBOX, PICK_PS, PICK_NINTENDO, PICK_KEYS, PICK_ORIGINAL };

static volatile LONG s_pick;
static volatile LONG s_pad = -1;              /* the last controller's symbols; -1 none yet */
#ifdef __ANDROID__
static volatile LONG s_used = AM_P_ORIGINAL;  /* the on-screen controls */
#else
static volatile LONG s_used = AM_P_KEYS;
#endif

/* ---- where the symbols are ------------------------------------------------- */

typedef struct { uint8_t b, x, y, w, h; } Cell;
enum { A = AM_PB_A, B = AM_PB_B, X = AM_PB_X, Y = AM_PB_Y, L = AM_PB_L, R = AM_PB_R, W = AM_PB_WHITE, K = AM_PB_BLACK,
       ST = AM_PB_START, BK = AM_PB_BACK };

#define ROW(v) {A,1,v,30,30}, {B,33,v,30,30}, {X,65,v,30,30}, {Y,97,v,30,30}, {L,133,v,22,30}, {R,165,v,22,30}
#define WK {W,193,65,30,30}, {K,225,65,30,30}
static const Cell C_MENU[]   = { ROW(65), WK, {0} };
static const Cell C_CAMERA[] = { ROW(65), WK, {ST,1,197,30,22}, {0} };
static const Cell C_PAINT[]  = { ROW(1), {0} };
static const Cell C_TOOLS[]  = { {K,161,81,30,30}, {W,193,129,30,30}, {0} };
static const Cell C_RACE[]   = { {X,99,65,30,30}, {Y,131,65,30,30}, {B,163,65,30,30}, {L,104,97,22,30}, {R,134,97,22,30},
                                 {W,163,97,30,30}, {K,195,97,30,30}, {ST,169,137,59,16}, {BK,169,161,53,16}, {0} };
static const Cell C_REPLAY[] = { {X,2,106,30,30}, {Y,34,106,30,30}, {B,66,106,30,30}, {L,7,138,22,30}, {R,37,138,22,30},
                                 {W,66,138,30,30}, {K,98,138,30,30}, {ST,48,238,59,16}, {BK,112,238,53,16}, {0} };
static const Cell C_OPTION[] = { {A,199,2,25,25}, {B,199,30,25,25}, {X,199,58,25,25}, {Y,199,86,25,25}, {0} };
static const Cell C_CONFIG[] = { {L,202,86,16,24}, {R,202,114,16,24}, {W,197,141,26,26}, {K,197,169,26,26},
                                 {BK,185,201,53,16}, {ST,182,229,59,16}, {0} };
static const Cell C_LIVE[]   = { {ST,146,236,60,16}, {A,210,234,20,20}, {B,234,234,20,20}, {0} };
static const Cell C_START[]  = { {ST,40,60,59,16}, {0} };
static const Cell C_WATCH[]  = { {L,51,68,22,30}, {R,51,100,22,30}, {W,223,188,30,30}, {K,223,221,30,30}, {0} };
static const Cell C_THEATER[]= { {X,6,102,20,20}, {Y,38,102,20,20}, {B,70,102,20,20}, {A,102,102,20,20}, {L,199,4,18,24},
                                 {R,231,4,18,24}, {W,227,35,26,26}, {ST,194,120,60,16}, {BK,194,140,53,17}, {0} };
static const Cell C_SMALL[]  = { {A,2,2,16,16}, {B,34,2,16,16}, {X,66,2,16,16}, {Y,98,2,16,16}, {W,2,34,16,16},
                                 {K,34,34,16,16}, {BK,64,34,20,16}, {0} };
static const Cell C_BACK[]   = { {BK,197,236,53,16}, {0} };

typedef struct { uint64_t hash; const Cell *c; uint32_t under; } Atlas;   /* under: the opaque colour behind, 0 clear */
static const Atlas ATLAS[] = {
    { 0x2d5ef188299c9976ull, C_MENU, 0 },    { 0x0f038580fa90cb2cull, C_MENU, 0 },    { 0x91e3b5db276ad19bull, C_CAMERA, 0 },
    { 0x5e9b8f9c3f3207aeull, C_PAINT, 0 },   { 0x92c7231e75c249afull, C_TOOLS, 0 },   { 0xc1a467fcabe982adull, C_RACE, 0 },
    { 0x2b03d3daa3ac6c5full, C_OPTION, 0 },  { 0xc2f192d3cf0fc454ull, C_OPTION, 0 },  { 0xd806708b698d8120ull, C_CONFIG, 0 },
    { 0x0a5339441739136eull, C_LIVE, 0xFFA5A9BBu }, { 0x0fbaa888cfee382aull, C_START, 0 },
    { 0x437162990881d3bbull, C_WATCH, 0 },   { 0x7e9fd2b95fabcfdaull, C_WATCH, 0 },   { 0x9726cf911a1a701eull, C_THEATER, 0 },
    { 0x7547a3f975ccc33bull, C_SMALL, 0 },   { 0xd479981348092f27ull, C_BACK, 0 },
    /* a race's replay, one a course */
    { 0x37150fb6e67ea5a8ull, C_REPLAY, 0 },  { 0x4ee8f90367f682c0ull, C_REPLAY, 0 },  { 0xa081efe5288986d0ull, C_REPLAY, 0 },
    { 0x51a6fd4609f020a6ull, C_REPLAY, 0 },  { 0x5f45a7bb8b6a5c0dull, C_REPLAY, 0 },  { 0xd9553348de55a6c7ull, C_REPLAY, 0 },
    { 0x60ad0702f3093088ull, C_REPLAY, 0 },  { 0x81cab6105360288full, C_REPLAY, 0 },  { 0xa11ca853325444ecull, C_REPLAY, 0 },
    { 0xa3fa63a6382700e0ull, C_REPLAY, 0 },  { 0xaa37004df4a23ae9ull, C_REPLAY, 0 },  { 0xb48e6d187eb456caull, C_REPLAY, 0 },
    { 0xf7935be442e1d78cull, C_REPLAY, 0 },  { 0xfab8a9a4d8434364ull, C_REPLAY, 0 },  { 0x484b8b17e606fd8cull, C_REPLAY, 0 },
    { 0x4b23fee94fdc3766ull, C_REPLAY, 0 },  { 0xb1cb3ab570012076ull, C_REPLAY, 0 },
};
#define ATLASES ((int)(sizeof ATLAS / sizeof ATLAS[0]))

int am_prompts_atlas(uint64_t hash)
{
    int i;
    for (i = 0; hash && i < ATLASES; i++)
        if (ATLAS[i].hash == hash) return i + 1;
    return 0;
}

/* ---- which ------------------------------------------------------------------ */

static int of_type(int t)
{
    switch (t) {
    case PAD_PS3: return AM_P_PS3;
    case PAD_PS4: return AM_P_PS4;
    case PAD_PS5: return AM_P_PS5;
    case PAD_SWITCH: case PAD_JOY_L: case PAD_JOY_R: case PAD_JOY_PAIR: return AM_P_SWITCH;
    case PAD_GAMECUBE: return AM_P_GAMECUBE;
    case AM_PAD_RETRO: return AM_P_RETRO;
    default: return AM_P_XBOX;
    }
}

void am_prompts_choice(int index) { InterlockedExchange(&s_pick, index); }
void am_prompts_used_pad(int t) { InterlockedExchange(&s_pad, of_type(t)); InterlockedExchange(&s_used, of_type(t)); }
void am_prompts_pad_style(int t)
{
    LONG was = InterlockedExchange(&s_pad, of_type(t));
    InterlockedCompareExchange(&s_used, of_type(t), was);     /* only if a controller is what is in use */
}
void am_prompts_used_keys(void) { InterlockedExchange(&s_used, AM_P_KEYS); }
void am_prompts_used_wheel(void) { InterlockedExchange(&s_used, AM_P_WHEEL); }
void am_prompts_used_touch(void) { InterlockedExchange(&s_used, AM_P_ORIGINAL); }

int am_prompts_pad(void)
{
    int p = s_pad, ps = p >= AM_P_PS3 && p <= AM_P_PS5, nin = p == AM_P_SWITCH || p == AM_P_GAMECUBE || p == AM_P_RETRO;
    switch (s_pick) {                         /* a make picked: the controller's own names if it is of that make */
    case PICK_XBOX: return AM_P_XBOX;
    case PICK_PS: return ps ? p : AM_P_PS4;
    case PICK_NINTENDO: return nin ? p : AM_P_SWITCH;
    case PICK_ORIGINAL: return AM_P_ORIGINAL;
    default: return p < 0 ? AM_P_ORIGINAL : p;
    }
}

int am_prompts_now(void)
{
    return s_pick == PICK_AUTO ? (int)s_used : s_pick == PICK_KEYS ? AM_P_KEYS : am_prompts_pad();
}

static volatile LONG s_swap;
void am_prompts_swap(int swap) { InterlockedExchange(&s_swap, swap); }

/* Not the keys', nor the on-screen controls', which are as marked. The game's own symbols picked for a controller: theirs. */
int am_prompts_swapped(void)
{
    int used = s_used;
    if (used == AM_P_ORIGINAL || am_prompts_now() >= AM_P_KEYS) return 0;
    if (am_prompts_now() == AM_P_ORIGINAL && used >= AM_P_KEYS) return 0;
    return (int)s_swap;
}

/* ---- the symbols, drawn ------------------------------------------------------- */

typedef struct { uint8_t b, w, h; uint32_t *px; } Icon;
#define ICONS 48

static SRWLOCK s_lock = SRWLOCK_INIT;
static Icon s_icon[ICONS];                    /* under s_lock */
static int s_icons;
static volatile LONG s_version;               /* 0: the game's own */
static AmKeyMap s_map;                        /* under s_lock */
static AmPromptWheel s_wheel;                 /* under s_lock */
static volatile LONG s_map_new = 1;

void am_prompts_keys(const AmKeyMap *m)
{
    AcquireSRWLockExclusive(&s_lock);
    s_map = *m;
    ReleaseSRWLockExclusive(&s_lock);
    InterlockedExchange(&s_map_new, 1);
}

void am_prompts_wheel(const AmPromptWheel *w)
{
    int same;
    AcquireSRWLockExclusive(&s_lock);
    same = !memcmp(&s_wheel, w, sizeof *w);
    s_wheel = *w;
    ReleaseSRWLockExclusive(&s_lock);
    if (!same) InterlockedExchange(&s_map_new, 1);
}

/* The Xbox controller's own art serves where the symbol is the same. */
static int same(int set, int b, int swap)
{
    if (am_ui_swapped(b, swap) != b) return 0;
    return set == AM_P_ORIGINAL || (set == AM_P_XBOX && b != AM_PB_L && b != AM_PB_R && b != AM_PB_WHITE && b != AM_PB_BLACK);
}

static const char *key_of(const AmKeyMap *m, int b)
{
    static const char *const NAME[] = { "", "A", "B", "X", "Y", "L", "R", "WHT", "BLK", "START", "BACK" };
    int a;
    for (a = 0; a < am_action_count; a++)
        if (!strcmp(am_actions[a].button, NAME[b])) {
            int vk = m->vk[a][0] ? m->vk[a][0] : m->vk[a][1];
            const char *n = vk ? am_key_name(vk) : NULL;
            return n ? n : "-";
        }
    return "-";
}

/* One symbol on black and on white, SS times larger: the two give its colour and how much it covers. */
#define SS 3
static uint32_t *draw_icon(int set, int b, int w, int h, const char *key)
{
    int W1 = w * AM_PROMPT_SCALE, H1 = h * AM_PROMPT_SCALE, W2 = W1 * SS, H2 = H1 * SS, i, x, y, sx, sy;
    uint32_t *out = (uint32_t *)calloc((size_t)W1 * H1, 4), *bits[2] = { NULL, NULL };
    HDC dc[2];
    HBITMAP bmp[2];
    HGDIOBJ old[2];
    BITMAPINFO bi;
    RECT r;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = W2; bi.bmiHeader.biHeight = -H2;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    SetRect(&r, 0, 0, W2, H2);
    for (i = 0; i < 2; i++) {
        HBRUSH br = CreateSolidBrush(i ? RGB(255, 255, 255) : RGB(0, 0, 0));
        dc[i] = CreateCompatibleDC(NULL);
        bmp[i] = CreateDIBSection(dc[i], &bi, DIB_RGB_COLORS, (void **)&bits[i], NULL, 0);
        old[i] = SelectObject(dc[i], bmp[i]);
        FillRect(dc[i], &r, br);
        DeleteObject(br);
        am_ui_prompt(dc[i], &r, set, b, key);
    }
    GdiFlush();
    for (y = 0; out && bits[0] && bits[1] && y < H1; y++)
        for (x = 0; x < W1; x++) {
            int c[3] = { 0, 0, 0 }, white = 0, cover;
            for (sy = 0; sy < SS; sy++)
                for (sx = 0; sx < SS; sx++) {
                    size_t at = (size_t)(y * SS + sy) * W2 + x * SS + sx;
                    uint32_t k = bits[0][at], v = bits[1][at];
                    c[0] += k & 255; c[1] += k >> 8 & 255; c[2] += k >> 16 & 255;
                    white += v >> 8 & 255;
                }
            cover = 255 * SS * SS - (white - c[1]);          /* of 255 * SS * SS */
            if (cover <= 0) { out[y * W1 + x] = 0x000A0A0Au; continue; }
            if (cover > 255 * SS * SS) cover = 255 * SS * SS;
            for (i = 0; i < 3; i++) { c[i] = (int)((double)c[i] * 255 / cover + 0.5); if (c[i] > 255) c[i] = 255; }
            out[y * W1 + x] = (uint32_t)((cover + SS * SS / 2) / (SS * SS)) << 24 | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | (uint32_t)c[0];
        }
    for (i = 0; i < 2; i++) { SelectObject(dc[i], old[i]); DeleteObject(bmp[i]); DeleteDC(dc[i]); }
    return out;
}

void am_prompts_tick(void)
{
    static int shown = AM_P_ORIGINAL, shown_swap, count;
    int set = am_prompts_now(), swap = am_prompts_swapped(), map_new, i, n = 0;
    Icon made[ICONS];
    AmKeyMap m;
    AmPromptWheel wh;
    map_new = InterlockedExchange(&s_map_new, 0) != 0;
    if (set == shown && swap == shown_swap && !(map_new && set >= AM_P_KEYS)) return;
    AcquireSRWLockShared(&s_lock);
    m = s_map;
    wh = s_wheel;
    ReleaseSRWLockShared(&s_lock);
    for (i = 0; i < ATLASES; i++) {
        const Cell *c;
        for (c = ATLAS[i].c; c->b; c++) {
            int k, as = set;
            const char *key = NULL;
            if (same(set, c->b, swap)) continue;
            for (k = 0; k < n && !(made[k].b == c->b && made[k].w == c->w && made[k].h == c->h); k++) ;
            if (k < n || n == ICONS) continue;
            made[n].b = c->b; made[n].w = c->w; made[n].h = c->h;
            if (set == AM_P_WHEEL && !(key = wh.s[c->b])[0]) as = AM_P_KEYS;
            if (as == AM_P_KEYS) key = key_of(&m, c->b);
            made[n].px = draw_icon(as, am_ui_swapped(c->b, swap), c->w, c->h, key);
            if (made[n].px) n++;
        }
    }
    AcquireSRWLockExclusive(&s_lock);
    for (i = 0; i < s_icons; i++) free(s_icon[i].px);
    memcpy(s_icon, made, sizeof made[0] * n);
    s_icons = n;
    s_version = set == AM_P_ORIGINAL && !swap ? 0 : ++count;
    ReleaseSRWLockExclusive(&s_lock);
    shown = set;
    shown_swap = swap;
    {
        static const char *const NAME[] = { "the game's own", "Xbox", "PlayStation 3", "PlayStation 4", "PlayStation 5",
                                            "Nintendo", "GameCube", "handheld, Nintendo layout", "keyboard", "racing wheel" };
        fprintf(stderr, "[PROMPTS] button symbols: %s%s%s\n", NAME[set], swap & 1 ? ", A-B swapped" : "", swap & 2 ? ", X-Y swapped" : "");
    }
}

int am_prompts_version(void) { return (int)s_version; }

int am_prompts_each(int atlas, void (*put)(void *ctx, int x, int y, int w, int h, const uint32_t *px), void *ctx)
{
    const Atlas *a = &ATLAS[atlas - 1];
    const Cell *c;
    int k, v;
    AcquireSRWLockShared(&s_lock);
    v = (int)s_version;
    for (c = a->c; c->b; c++)
        for (k = 0; k < s_icons; k++) {
            const Icon *i = &s_icon[k];
            const int S = AM_PROMPT_SCALE;
            const int m = S / 2, w = i->w * S, h = i->h * S, fw = w + 2 * m, fh = h + 2 * m;   /* half a texel around: the old one's soft edge */
            uint32_t *flat;
            int x, y, sh;
            if (i->b != c->b || i->w != c->w || i->h != c->h) continue;
            if ((flat = (uint32_t *)malloc((size_t)fw * fh * 4)) == NULL) break;
            for (y = 0; y < fh; y++)
                for (x = 0; x < fw; x++) {
                    int in = x >= m && y >= m && x < fw - m && y < fh - m;
                    uint32_t q = in ? i->px[(y - m) * w + x - m] : 0x000A0A0Au, al = q >> 24, o = 0xFF000000u;
                    for (sh = 0; a->under && sh < 24; sh += 8)         /* on the picture's own ground */
                        o |= (((q >> sh & 255) * al + (a->under >> sh & 255) * (255 - al) + 127) / 255) << sh;
                    flat[y * fw + x] = a->under ? o : q;
                }
            put(ctx, c->x * S - m, c->y * S - m, fw, fh, flat);
            free(flat);
            break;
        }
    ReleaseSRWLockShared(&s_lock);
    return v;
}
