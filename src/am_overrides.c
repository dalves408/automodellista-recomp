/**
 * Auto Modellista: hand-written replacements for generated functions.
 *
 * Every function defined here as `void sub_XXXXXXXX(void)` is skipped by the
 * recompiler (scripts/regen.ps1 passes this file to --exclude-manual), so all
 * generated callers and the dispatch table reach these versions instead.
 * After adding or removing one, re-run:  .\scripts\regen.ps1 -RecompOnly
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "recomp/gen/recomp_types.h"

/* CRT sqrt (double), guest 0x001EEB84.
 *
 * Called through float wrappers like sub_001067D0. For a negative argument the
 * original takes the CRT's floating-point error path (sub_001F2347 ->
 * sub_001F789D -> sub_001F3423), which crashed in the attract demo: the guest
 * esp ended up above the top of the main stack and a write went to a garbage
 * address (0xC0B62C6E). The game ignores the error anyway, so compute the
 * result natively: NaN for a negative input, as the x87 would produce.
 *
 * Convention (from the callers): cdecl, double argument at [esp+4] above the
 * return address, result returned in st(0). */
void sub_001EEB84(void)
{
    double x = MEMD(g_esp + 4);
    double r = sqrt(x);

    g_fp_top = (g_fp_top + 7) & 7;      /* fld: push result onto the x87 stack */
    g_fp_stack[g_fp_top] = r;
    g_esp += 4;                         /* ret (caller pops the argument) */
}

/* ── The race HUD at the edges of a wide screen (src/am_hud.c) ──────────
 *
 * The twelve 2D library entries and the lap-time helper, wrapped: the
 * generated bodies stay as sub_X_gen (the recompiler sees the extern
 * declarations below) and every caller reaches these. Each passes its
 * own address so am_hud.c knows the command struct's layout. */
extern void am_hud_entry(uint32_t va, void (*gen)(void));
extern void am_hud_draw_time(void (*gen)(void));


extern void sub_0010E180_gen(void);
extern void sub_0010E1E0_gen(void);
extern void sub_0010E210_gen(void);
extern void sub_0010E270_gen(void);
extern void sub_0010E2A0_gen(void);
extern void sub_0010E2D0_gen(void);
extern void sub_0010E300_gen(void);
extern void sub_0010E4B0_gen(void);
extern void sub_0010E540_gen(void);
extern void sub_0010E690_gen(void);
extern void sub_0010E6C0_gen(void);
extern void sub_0010E6F0_gen(void);
extern void sub_00022B20_gen(void);

void sub_0010E180(void) { am_hud_entry(0x0010E180u, sub_0010E180_gen); }
void sub_0010E1E0(void) { am_hud_entry(0x0010E1E0u, sub_0010E1E0_gen); }
void sub_0010E210(void) { am_hud_entry(0x0010E210u, sub_0010E210_gen); }
void sub_0010E270(void) { am_hud_entry(0x0010E270u, sub_0010E270_gen); }
void sub_0010E2A0(void) { am_hud_entry(0x0010E2A0u, sub_0010E2A0_gen); }
void sub_0010E2D0(void) { am_hud_entry(0x0010E2D0u, sub_0010E2D0_gen); }
void sub_0010E300(void) { am_hud_entry(0x0010E300u, sub_0010E300_gen); }
void sub_0010E4B0(void) { am_hud_entry(0x0010E4B0u, sub_0010E4B0_gen); }
void sub_0010E540(void) { am_hud_entry(0x0010E540u, sub_0010E540_gen); }
void sub_0010E690(void) { am_hud_entry(0x0010E690u, sub_0010E690_gen); }
void sub_0010E6C0(void) { am_hud_entry(0x0010E6C0u, sub_0010E6C0_gen); }
void sub_0010E6F0(void) { am_hud_entry(0x0010E6F0u, sub_0010E6F0_gen); }
void sub_00022B20(void) { am_hud_draw_time(sub_00022B20_gen); }

/* ── Xbox Live: the console dashboard check, answered "current" ──────────
 *
 * sub_0017F4F8 (called once, from 0x00285A3A as Xbox Live starts) is the
 * XDK's dashboard check: it reads the certificate version of the disc's
 * d:\dashupdate.xbe, then of y:\xboxdash.xbe and y:\XODash\xonlinedash.xbe
 * (the console's dashboard and its Xbox Live part on the system partition),
 * and when either is missing or older it launches d:\dashupdate.xbe to
 * install a newer one (sub_0017F13F: XLaunchNewImage, then the title exits
 * through HalReturnToFirmware(2)). A PC has no console dashboard, so every
 * "Xbox Live" pick on the main menu closed the game. The dashboard is never
 * used here (accounts come from Setup Insignia.exe), and the title's own
 * XOnline code signs in without it, as Counter-Strike's and Halo 2's do, so
 * the check reports it current. cdecl, one argument, result unused: return. */
void sub_0017F4F8(void)
{
    g_esp += 4;                         /* ret (caller pops its argument) */
}

/* ── The 3D projection builder (sub_001075D0): Hor+ culling ──────────────
 *
 * sub_001075D0(index, far, near, fov radians, aspect) builds a perspective
 * matrix into the table at 0x4453F0 (64 bytes an entry) and makes it current.
 * The game culls by these projections: with Hor+ a 4:3 one dropped what only
 * the screen's sides show, so objects popped in and out there.
 *
 * Its callers (the call's return address):
 *   0x1C225  the race camera (sub_0001C050, aspect from camera +0x34)
 *   0x124762 the scene's projection, every frame
 *   0x1C959  3D menu pieces (sub_0001C890: the main menu's help box)
 *   0x1C458  the HUD's 3D tachometer (sub_0001C3B0)
 *   0x1C3A7  only in races (the fly-over and the race)
 *   0xE723F, 0x1C4E2  other menus
 * Under Hor+ only the scene's two (0x1C225, 0x124762) are built at the
 * screen's aspect, so the sides keep their objects and the picture is the
 * same; the others place their pieces by 4:3 sums, and built wide they came
 * out narrow (the help box off its text, a small tachometer), so they stay
 * 4:3. AM_WIDE_CULL=0 keeps every one 4:3.
 *
 * 0x1C3A7 also tells the back end a race is on screen (am_race_seen): races
 * are zoomed to fill the screen's height (d3d11_backend.c, frame_zoom). */
extern void sub_001075D0_gen(void);
extern float am_d3d11_wide_aspect(void);
volatile int am_race_seen;
void sub_001075D0(void)
{
    float a, wide = am_d3d11_wide_aspect();
    uint32_t u = MEM32(g_esp + 0x14), ret = MEM32(g_esp);
    memcpy(&a, &u, 4);
    if (ret == 0x1C3A7u) am_race_seen = 1;
    if (wide > 0.0f && a > 1.333f && a < 1.334f && (ret == 0x1C225u || ret == 0x124762u)) {
        memcpy(&u, &wide, 4);
        MEM32(g_esp + 0x14) = u;        /* the caller's argument: cdecl, it pops it */
    }
    sub_001075D0_gen();
}
