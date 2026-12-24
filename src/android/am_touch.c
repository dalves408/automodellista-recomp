/*
 * am_touch.c -- on-screen controls for playing without a controller (Android).
 *
 * The first controller's buttons under the fingers: the stick and the d-pad at the left, A B X Y at the right as on the
 * pad, the triggers above them, BACK, START and the gear for the settings at the top. The toolkit's pad
 * reader adds them to the first controller (g_sdl3pad_touch), so the game, its menus and ours see one pad.
 *
 * They hide when a real controller is used and come back with a touch. AM_TOUCH=0: never; a device without a
 * touchscreen has none.
 */
#ifdef __ANDROID__
#include "am_touch.h"
#include "sdl3_pad.h"
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { P_STICK, P_KNOB, P_UP, P_DOWN, P_LEFT, P_RIGHT, P_A, P_B, P_X, P_Y, P_LT, P_RT, P_BACK, P_START, P_GEAR, P_N };

extern int (*g_sdl3pad_touch)(XINPUT_GAMEPAD *);
extern unsigned long long sdl3pad_last_press_ns(void);

typedef struct { SDL_FingerID id; int used, stick; float x, y; } Finger;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static Finger s_f[10];
static struct { float x, y, r; } s_c[P_N];      /* centres and half sizes */
static int s_w, s_h, s_shown = -1;              /* -1: not decided yet */
static unsigned s_down;                         /* bit per piece */
static float s_kx, s_ky;                        /* the stick, -1..1, y down */
static Uint64 s_touch_ns;

static int allowed(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("AM_TOUCH");
        int n = 0;
        SDL_free(SDL_GetTouchDevices(&n));
        if (e && e[0] == '0') on = 0;
        else if (n > 0) on = 1;
        else return 0;                          /* none yet: asked again */
    }
    return on;
}

static void put(int p, float x, float y, float r) { s_c[p].x = x; s_c[p].y = y; s_c[p].r = r; }

static void place(int w, int h)
{
    float u, d = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()), m;
    if (w == s_w && h == s_h) return;
    s_w = w; s_h = h;
    if (d <= 0) d = 1;
    u = 66 * d;                                 /* a button: 66 dp, about 10 mm, unless the screen is small or huge */
    if (u > h * 0.165f) u = h * 0.165f;
    if (u < h * 0.105f) u = h * 0.105f;
    m = u * 0.35f;
    put(P_STICK, m + u * 1.25f, h - m - u * 1.25f, u * 1.25f);
    put(P_KNOB, 0, 0, u * 0.55f);
    {   /* the d-pad, over the stick */
        float x = m + u * 1.25f, y = h - m - u * 3.75f, o = u * 0.68f, r = u * 0.36f;
        put(P_UP, x, y - o, r); put(P_DOWN, x, y + o, r); put(P_LEFT, x - o, y, r); put(P_RIGHT, x + o, y, r);
    }
    {
        float x = w - m - u * 1.55f, y = h - m - u * 1.55f, o = u * 0.98f, r = u * 0.55f;
        put(P_A, x, y + o, r); put(P_B, x + o, y, r); put(P_X, x - o, y, r); put(P_Y, x, y - o, r);
        put(P_LT, x - o * 1.05f, y - u * 2.45f, r); put(P_RT, x + o * 1.05f, y - u * 2.45f, r);
    }
    put(P_BACK, w * 0.5f - u * 1.1f, u * 0.5f, u * 0.38f);
    put(P_START, w * 0.5f, u * 0.5f, u * 0.38f);
    put(P_GEAR, w * 0.5f + u * 1.1f, u * 0.5f, u * 0.38f);
}

static float dist(int p, float x, float y) { return hypotf(x - s_c[p].x, y - s_c[p].y); }

/* The button under a finger: the nearest whose circle, a third larger than drawn, it is in. */
static int under(float x, float y)
{
    int p, best = -1;
    float b = 1.34f;
    for (p = P_UP; p < P_N; p++) {
        float q = dist(p, x, y) / s_c[p].r;
        if (q < b) { b = q; best = p; }
    }
    return best;
}

static void again(void)                         /* what the fingers hold; under s_lock */
{
    int i;
    s_down = 0; s_kx = s_ky = 0;
    for (i = 0; i < 10; i++) {
        Finger *f = &s_f[i];
        if (!f->used) continue;
        if (f->stick) {
            float reach = s_c[P_STICK].r * 0.8f;
            float x = (f->x - s_c[P_STICK].x) / reach, y = (f->y - s_c[P_STICK].y) / reach, l = hypotf(x, y);
            if (l > 1) { x /= l; y /= l; }
            s_kx = x; s_ky = y;
            s_down |= 1u << P_KNOB;
        } else {
            int p = under(f->x, f->y);
            if (p >= 0 && p != P_GEAR) s_down |= 1u << p;
        }
    }
}

int am_touch_event(const SDL_Event *ev, int w, int h)
{
    float x = ev->tfinger.x * w, y = ev->tfinger.y * h;
    int i, r = 1, up = ev->type == SDL_EVENT_FINGER_UP || ev->type == SDL_EVENT_FINGER_CANCELED;
    if (!allowed()) return 0;
    pthread_mutex_lock(&s_lock);
    place(w, h);
    for (i = 0; i < 10 && !(s_f[i].used && s_f[i].id == ev->tfinger.fingerID); i++) ;
    if (ev->type == SDL_EVENT_FINGER_DOWN) {
        int hidden = s_shown == 0;
        s_touch_ns = SDL_GetTicksNS();
        s_shown = 1;
        if (hidden) ;                           /* this one only brings them back */
        else if (under(x, y) == P_GEAR) r = 2;
        else {
            if (i == 10) for (i = 0; i < 10 && s_f[i].used; i++) ;
            if (i < 10) {
                s_f[i].used = 1; s_f[i].id = ev->tfinger.fingerID;
                s_f[i].stick = dist(P_STICK, x, y) < s_c[P_STICK].r * 1.25f && under(x, y) < 0;
                s_f[i].x = x; s_f[i].y = y;
            }
        }
    } else if (i < 10) {
        if (up) s_f[i].used = 0;
        else { s_f[i].x = x; s_f[i].y = y; }
        s_touch_ns = SDL_GetTicksNS();
    } else r = 0;
    again();
    pthread_mutex_unlock(&s_lock);
    return r;
}

void am_touch_release(void)
{
    pthread_mutex_lock(&s_lock);
    memset(s_f, 0, sizeof s_f);
    again();
    pthread_mutex_unlock(&s_lock);
}

/* The toolkit's pad reader, for the first controller. */
static int merge(XINPUT_GAMEPAD *g)
{
    static const struct { int p; WORD b; } B[] = {
        { P_UP, XINPUT_GAMEPAD_DPAD_UP }, { P_DOWN, XINPUT_GAMEPAD_DPAD_DOWN }, { P_LEFT, XINPUT_GAMEPAD_DPAD_LEFT },
        { P_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT }, { P_A, XINPUT_GAMEPAD_A }, { P_B, XINPUT_GAMEPAD_B },
        { P_X, XINPUT_GAMEPAD_X }, { P_Y, XINPUT_GAMEPAD_Y }, { P_BACK, XINPUT_GAMEPAD_BACK },
        { P_START, XINPUT_GAMEPAD_START } };
    unsigned i, d;
    int on;
    pthread_mutex_lock(&s_lock);
    on = s_shown > 0; d = s_down;
    if (on) {
        for (i = 0; i < sizeof B / sizeof B[0]; i++) if (d >> B[i].p & 1) g->wButtons |= B[i].b;
        if (d >> P_LT & 1) g->bLeftTrigger = 255;
        if (d >> P_RT & 1) g->bRightTrigger = 255;
        if (d >> P_KNOB & 1) { g->sThumbLX = (SHORT)(s_kx * 32767); g->sThumbLY = (SHORT)(-s_ky * 32767); }
    }
    pthread_mutex_unlock(&s_lock);
    return on;
}

int am_touch_pieces(AmTouchPiece *out, int max, int w, int h)
{
    int p, n = 0;
    if (!allowed()) return 0;
    g_sdl3pad_touch = merge;
    {
        unsigned long long pad = sdl3pad_last_press_ns();
        pthread_mutex_lock(&s_lock);
        if (s_shown < 0) s_shown = 1;
        if (pad > s_touch_ns && s_shown) { s_shown = 0; memset(s_f, 0, sizeof s_f); again(); }
    }
    place(w, h);
    if (s_shown > 0)
        for (p = 0; p < P_N && n < max; p++, n++) {
            float x = s_c[p].x, y = s_c[p].y, r = s_c[p].r;
            if (p == P_KNOB) {
                x = s_c[P_STICK].x + s_kx * s_c[P_STICK].r * 0.7f;
                y = s_c[P_STICK].y + s_ky * s_c[P_STICK].r * 0.7f;
            }
            r = floorf(r);
            out[n].id = p; out[n].pressed = (int)(s_down >> p & 1);
            out[n].x = floorf(x - r); out[n].y = floorf(y - r); out[n].w = out[n].h = r * 2;
        }
    pthread_mutex_unlock(&s_lock);
    return n;
}

/* ---- the pictures ---- */

/* Letters of straight strokes on a grid 4 wide and 6 high: pairs of points, a pen-up between strings. */
static const char *glyph(char c)
{
    switch (c) {
    case 'A': return "0620 2046 1434";
    case 'B': return "0006 0030 3041 4142 4233 0333 3344 4445 4536 3606";
    case 'C': return "4130 3010 1001 0105 0516 1636 3645";
    case 'K': return "0006 4003 1346";
    case 'L': return "0006 0646";
    case 'R': return "0006 0030 3041 4142 4233 3303 2346";
    case 'S': return "4130 3010 1001 0102 0213 1333 3344 4445 4536 3616 1605";
    case 'T': return "0040 2026";
    case 'X': return "0046 4006";
    case 'Y': return "0023 4023 2326";
    }
    return "";
}

static float seg(float px, float py, float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay, t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypotf(px - ax - t * dx, py - ay - t * dy);
}

/* Distance from the text's strokes, at (x, y) with (0, 0) its middle; size: a letter's height. */
static float text_dist(const char *t, float x, float y, float size)
{
    float k = size / 6, best = 1e9f, x0 = -((int)strlen(t) * 5.6f - 1.6f) * 0.5f * k;
    for (; *t; t++, x0 += 5.6f * k) {
        const char *g = glyph(*t);
        for (; *g; g += g[4] ? 5 : 4) {
            float d = seg(x, y, x0 + (g[0] - '0') * k, (g[1] - '3') * k, x0 + (g[2] - '0') * k, (g[3] - '3') * k);
            if (d < best) best = d;
        }
    }
    return best;
}

static float cover(float d) { return d < -0.5f ? 1 : d > 0.5f ? 0 : 0.5f - d; }   /* a pixel's share inside an edge */

void am_touch_picture(int id, int pressed, unsigned int *px, int size)
{
    static const char *const NAME[P_N] = { [P_A] = "A", [P_B] = "B", [P_X] = "X", [P_Y] = "Y", [P_LT] = "LT",
                                           [P_RT] = "RT", [P_BACK] = "BACK", [P_START] = "START" };
    static const unsigned COLOR[P_N] = { [P_A] = 0x7CD67C, [P_B] = 0xF08080, [P_X] = 0x86B4F8, [P_Y] = 0xF4D860 };
    float R = size * 0.5f, line = size * 0.022f + 0.8f;
    unsigned col = COLOR[id] ? COLOR[id] : 0xFFFFFF;
    int ix, iy;
    for (iy = 0; iy < size; iy++)
        for (ix = 0; ix < size; ix++) {
            float x = ix + 0.5f - R, y = iy + 0.5f - R, r = hypotf(x, y), ink = 0, a, fill;
            fill = cover(r - (R - 1)) * (pressed ? 0.62f : id == P_STICK ? 0.22f : 0.36f);
            ink = cover(fabsf(r - (R - 1 - line)) - line) * 0.75f;
            if (NAME[id]) {
                size_t n = strlen(NAME[id]);
                float hgt = size * (n == 1 ? 0.42f : n == 2 ? 0.30f : 0.16f);
                float g = cover(text_dist(NAME[id], x, y, hgt) - hgt * 0.085f - 0.3f) * 0.95f;
                if (g > ink) ink = g;
            } else if (id >= P_UP && id <= P_RIGHT) {   /* an arrow: a triangle that points its way */
                float f = id == P_UP ? -y : id == P_DOWN ? y : id == P_LEFT ? -x : x;
                float s = fabsf(id == P_UP || id == P_DOWN ? x : y), e = R * 0.42f;
                float d1 = -f - e * 0.6f, d2 = (s * 1.732f + f - e * 1.1f) * 0.5f;
                float g = cover(d1 > d2 ? d1 : d2) * 0.95f;
                if (g > ink) ink = g;
            } else if (id == P_GEAR) {
                float edge = R * (cosf(atan2f(y, x) * 8) > 0.25f ? 0.68f : 0.52f);
                float d1 = r - edge, d2 = R * 0.22f - r;
                float g = cover(d1 > d2 ? d1 : d2) * 0.95f;
                if (g > ink) ink = g;
            }
            if (id == P_KNOB) { ink = ink > 0.5f ? ink : 0; fill *= 1.3f; }
            a = ink + fill * (1 - ink);
            {
                float dark = pressed ? 0.75f : 0.0f;    /* pressed: a light disc */
                unsigned c, v = (unsigned)(a * 255 + 0.5f) << 24;
                for (c = 0; c < 24; c += 8) {
                    float k = (float)(col >> c & 255) / 255;
                    v |= (unsigned)((ink * k + fill * (1 - ink) * dark * k) * 255 + 0.5f) << c;
                }
                px[iy * size + ix] = v;
            }
        }
}
#endif
