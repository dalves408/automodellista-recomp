/**
 * Auto Modellista: the race HUD at the edges of a wide screen.
 *
 * Under Hor+ (AM_ASPECT, d3d11_backend.c) all 2D is drawn in the middle 4:3
 * columns, so the race HUD would sit around the centre of a 16:9 picture.
 * This moves the race HUD's pieces out by the side padding (320 * (1/k - 1)
 * guest pixels, about 106.7 at 16:9): left pieces to the left edge, right
 * pieces to the right edge, as on a 4:3 TV. Menus and other screens are not
 * touched.
 *
 * Ported from apexJCL/automodellista-recomp (src/hud_mod.c, config/hud.toml,
 * design D2-D5), which did it through its toolkit fork's mod API and HUD
 * layer. Here it is plain wrappers (am_overrides.c): every 2D draw of the
 * game goes through one small library of twelve entries, 0x10E180..0x10E6F0,
 * each taking one command struct (cdecl, [esp+4]) in 640x480 guest pixels.
 * The wrapper looks at its return address (the call site), shifts the
 * struct's x fields when the site is one of the race HUD's, calls the
 * generated body (sub_X_gen) and puts the fields back: the game owns the
 * struct and may draw it again.
 *
 * The lap times' digits go through a helper, sub_00022B20 (draw_time), which
 * the result screens call too; its wrapper marks the race HUD's call so the
 * entries it reaches shift with it.
 *
 * AM_HUD=0 turns it off; AM_HUD_MARGIN=N (guest pixels) pulls the HUD in
 * from the edges.
 *
 * The tachometer and gear are 3D pieces, not 2D: their projection moves
 * them (gauge_to_corner in am_overrides.c, by am_hud_gauge_dx). The speed's
 * digits are 2D and go with them.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "recomp/gen/recomp_types.h"
#include "am_autosave.h"

extern float am_hor_pad(void);        /* d3d11_backend.c: 0 when Hor+ is off */
extern float am_hor_crop(void);       /* d3d11_backend.c: what the race zoom cuts per side, 0 when off */
#ifdef __ANDROID__
extern int   am_touch_shown(void);    /* am_touch.c: the on-screen buttons are up */
#endif

#define VA_MAP_CARS 0x00022D76u

enum { SIDE_NONE = 0, SIDE_LEFT = 1, SIDE_RIGHT = 2, SIDE_SPLIT = 3, SIDE_GAUGE = 4 };

/* The race HUD's call sites (return addresses), from the source project's
 * level-1 capture over a race (config/hud.toml). */
static const struct { uint32_t ret; int side; } k_sites[] = {
    { 0x00022E61u, SIDE_LEFT  },   /* lap times: sub_00022DB0's six draw_time calls */
    { 0x00022E31u, SIDE_SPLIT },   /* 22 static labels, both sides: by position */
    { 0x00022DECu, SIDE_RIGHT },   /* course map */
    { VA_MAP_CARS, SIDE_RIGHT },   /* the cars on the course map (sub_00022CE0) */
    { 0x00022E8Eu, SIDE_RIGHT },   /* lap count label */
    { 0x00022518u, SIDE_GAUGE },   /* the speed, beside the tachometer (sub_000224C0) */
};

/* The twelve entries' command structs (design D2): where each point's x is.
 * f32: x is a float, else a signed 16-bit. blit: offset 4 is a width, not a
 * second point's x, so only offset 0 moves. */
#define NO 0xFF
static const struct {
    uint32_t va;
    uint8_t  f32, blit, npts, x[3];
} k_draws[] = {
    { 0x0010E180u, 0, 0, 2, { 0x00, 0x04, NO   } },   /* line */
    { 0x0010E1E0u, 0, 0, 2, { 0x00, 0x04, NO   } },   /* rectangle */
    { 0x0010E210u, 0, 0, 2, { 0x00, 0x04, NO   } },   /* rectangle, four colours */
    { 0x0010E270u, 0, 1, 2, { 0x00, 0x04, NO   } },   /* blit 1:1: x y w h */
    { 0x0010E2A0u, 0, 1, 2, { 0x00, 0x04, NO   } },   /* blit scaled: x y w h */
    { 0x0010E2D0u, 0, 0, 3, { 0x00, 0x04, 0x08 } },   /* triangle */
    { 0x0010E300u, 0, 0, 3, { 0x00, 0x04, 0x08 } },   /* triangle, three colours */
    { 0x0010E4B0u, 1, 0, 3, { 0x00, 0x10, 0x20 } },   /* triangle, f32 xyzw */
    { 0x0010E540u, 1, 0, 3, { 0x00, 0x10, 0x20 } },   /* textured triangle, f32 */
    { 0x0010E690u, 1, 0, 2, { 0x00, 0x10, NO   } },   /* rectangle, f32 */
    { 0x0010E6C0u, 1, 0, 2, { 0x00, 0x10, NO   } },   /* textured rectangle, f32 */
    { 0x0010E6F0u, 1, 0, 2, { 0x00, 0x10, NO   } },   /* textured rectangle + colour */
};
#undef NO
#define N_DRAWS (sizeof k_draws / sizeof k_draws[0])
#define CANVAS_MID 320.0f

/* The race HUD call draw_time is in, for the entries it reaches. Guest
 * threads draw one at a time, but keep it per thread anyway. */
#if defined(_MSC_VER)
static __declspec(thread) int t_site;
#else
static __thread int t_site;
#endif

/* AM_HUD, or the F1 menu's race display as it is changed (am_overlay.c). */
static volatile int s_hud_on = -1;

void am_hud_set_edges(int on) { s_hud_on = on ? 1 : 0; }

static float hud_shift(void)
{
    static int read;
    static float margin;
    float pad, in;
    if (!read) {
        const char *e = getenv("AM_HUD");
        const char *m = getenv("AM_HUD_MARGIN");
        read = 1;
        if (s_hud_on < 0) s_hud_on = !(e && e[0] == '0');
        margin = m ? (float)atof(m) : 0.0f;
        if (margin < 0) margin = 0;
    }
    /* To the edge of what the zoom shows. On a 4:3 screen the zoom cuts into
     * the game's own 640 columns: there the HUD moves in by what it cuts,
     * either setting (both are the original layout at 4:3). */
    pad = am_hor_pad() - am_hor_crop();
    in = pad < 0.0f ? pad : 0.0f;
    if (!s_hud_on) return in;
    pad -= margin;
    return pad > in ? pad : in;
}

/* The gauges' shift. Android's on-screen buttons are in that corner: while
 * they show, the gauges stay beside the middle. */
static float gauge_shift(void)
{
    float shift = hud_shift();
#ifdef __ANDROID__
    if (shift > 0.0f && am_touch_shown()) return 0.0f;
#endif
    return shift;
}

/* The same in clip space (half a 640-wide frame is 1). */
float am_hud_gauge_dx(void) { return gauge_shift() / 320.0f; }

/* A replay (the menu block's state 0x7C; 0xAE, the theater's) draws its own course map, beside the middle. */
static int replay_on(void)
{
    uint32_t m = MEM32(0x918DA0u), st = m ? MEM32(m + 0x30) : 0;
    return st == 0x7C || st == 0xAE;
}

static int site_side(uint32_t ret)
{
    size_t i;
    for (i = 0; i < sizeof k_sites / sizeof k_sites[0]; i++)
        if (k_sites[i].ret == ret)
            return ret == VA_MAP_CARS && replay_on() ? SIDE_NONE : k_sites[i].side;
    return SIDE_NONE;
}

/* sub_00022B20, draw_time: mark the race HUD's call. */
void am_hud_draw_time(void (*gen)(void))
{
    int saved = t_site;
    int side = site_side(MEM32(g_esp));
    if (side != SIDE_NONE)
        t_site = side;
    gen();
    t_site = saved;
}

/* One of the twelve 2D entries. */
void am_hud_entry(uint32_t va, void (*gen)(void))
{
    uint32_t arg, saved[3];
    float shift, sum = 0.0f;
    int side, i, n, row = -1;
    am_autosave_tick();                      /* every screen draws some: the game's thread, between two of its own calls */

    side = site_side(MEM32(g_esp));
    if (side == SIDE_NONE)
        side = t_site;
    if (side == SIDE_NONE || (shift = side == SIDE_GAUGE ? gauge_shift() : hud_shift()) == 0.0f) {
        gen();
        return;
    }
    for (i = 0; i < (int)N_DRAWS; i++)
        if (k_draws[i].va == va) { row = i; break; }
    arg = MEM32(g_esp + 4);
    if (row < 0 || !arg) {
        gen();
        return;
    }
    n = k_draws[row].blit ? 1 : k_draws[row].npts;

    /* The labels call draws both sides: a piece right of the middle goes
     * right (design D5). A blit's centre is x + w/2. */
    if (side == SIDE_SPLIT) {
        if (k_draws[row].blit) {
            sum = (float)(int16_t)MEM16(arg) + 0.5f * (float)(int16_t)MEM16(arg + 4);
            side = sum > CANVAS_MID ? SIDE_RIGHT : SIDE_LEFT;
        } else {
            for (i = 0; i < k_draws[row].npts; i++) {
                uint32_t a = arg + k_draws[row].x[i];
                if (k_draws[row].f32) { uint32_t u = MEM32(a); float f; memcpy(&f, &u, 4); sum += f; }
                else sum += (float)(int16_t)MEM16(a);
            }
            side = sum / k_draws[row].npts > CANVAS_MID ? SIDE_RIGHT : SIDE_LEFT;
        }
    }
    if (side == SIDE_LEFT)
        shift = -shift;

    for (i = 0; i < n; i++) {
        uint32_t a = arg + k_draws[row].x[i];
        if (k_draws[row].f32) {
            float f;
            saved[i] = MEM32(a);
            memcpy(&f, &saved[i], 4);
            f += shift;
            memcpy((void *)&MEM32(a), &f, 4);
        } else {
            int v;
            saved[i] = MEM16(a);
            v = (int16_t)saved[i] + (int)(shift + (shift < 0 ? -0.5f : 0.5f));
            MEM16(a) = (uint16_t)(int16_t)v;
        }
    }
    gen();
    for (i = 0; i < n; i++) {
        uint32_t a = arg + k_draws[row].x[i];
        if (k_draws[row].f32) MEM32(a) = saved[i];
        else MEM16(a) = (uint16_t)saved[i];
    }
}
