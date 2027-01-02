/**
 * Auto Modellista: hand-written replacements for generated functions.
 *
 * Every function defined here as `void sub_XXXXXXXX(void)` is skipped by the
 * recompiler (scripts/regen.ps1 passes this file to --exclude-manual), so all
 * generated callers and the dispatch table reach these versions instead.
 * After adding or removing one, re-run:  .\scripts\regen.ps1 -RecompOnly
 */

#include <math.h>
#include <stdio.h>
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

/* ── Typing into the on-screen keyboard (src/am_typing.c) ───────────────
 *
 * Its two frame functions, wrapped: a real keyboard's key goes where the
 * game looks for a USB keyboard's. */
extern void am_typing_frame(void (*gen)(void));
extern void sub_00028610_gen(void);
extern void sub_00028700_gen(void);

void sub_00028610(void) { am_typing_frame(sub_00028610_gen); }
void sub_00028700(void) { am_typing_frame(sub_00028700_gen); }

/* ── What is not saved yet, and saving by itself (src/am_autosave.c) ────── */
extern void am_autosave_write(void (*gen)(void));
extern void am_autosave_read(void (*gen)(void));
extern void am_autosave_loaded(void (*gen)(void));
extern void sub_00012C00_gen(void);
extern void sub_00012C80_gen(void);
extern void sub_000E8980_gen(void);

void sub_00012C00(void) { am_autosave_write(sub_00012C00_gen); }
void sub_00012C80(void) { am_autosave_read(sub_00012C80_gen); }
void sub_000E8980(void) { am_autosave_loaded(sub_000E8980_gen); }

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

/* ── Saves from before a console identity ────────────────────────────────
 *
 * sub_00018810 loads a save file: 20 bytes of signature, then the data
 * scrambled with it. The signature is made with the console's key for this
 * title (XboxSignatureKey, its address at 0x2BC128), all zeros in a port
 * without a console identity. So after Setup Insignia every older save had
 * another console's signature and was refused (-8). Such a file is tried once
 * more with the zero key; the game signs it with the console's own key the
 * next time it saves. cdecl, five arguments. */
extern void sub_00018810_gen(void);
void sub_00018810(void)
{
    uint32_t esp0 = g_esp, frame[6], key[4], at, any = 0;
    int i;
    for (i = 0; i < 6; i++) frame[i] = MEM32(esp0 + 4 * i);
    sub_00018810_gen();
    if (g_eax != 0xFFFFFFF8u) return;
    at = MEM32(0x2BC128u);
    for (i = 0; i < 4; i++) any |= key[i] = MEM32(at + 4 * i);
    if (!any) return;
    for (i = 0; i < 4; i++) MEM32(at + 4 * i) = 0;
    for (i = 0; i < 6; i++) MEM32(esp0 + 4 * i) = frame[i];
    g_esp = esp0;
    sub_00018810_gen();
    for (i = 0; i < 4; i++) MEM32(at + 4 * i) = key[i];
    if (g_eax != 0xFFFFFFF8u) fprintf(stderr, "[SAVE] a save from before the console identity was accepted\n");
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
 *   0x1C458  the HUD's 3D gauges (sub_0001C3B0): the race's tachometer,
 *            moved to the corner (gauge_to_corner), the pause menu, other pieces
 *   0x1C3A7  only in races (the fly-over and the race)
 *   0xE723F, 0x1C4E2  other menus
 * Under Hor+ only the scene's two (0x1C225, 0x124762) are built at the
 * screen's aspect, so the sides keep their objects and the picture is the
 * same; the others place their pieces by 4:3 sums, and built wide they came
 * out narrow (the help box off its text, a small tachometer), so they stay
 * 4:3. AM_WIDE_CULL=0 keeps every one 4:3.
 *
 * Each projection's x scale (_11 / _34 of the matrix it built) goes to the
 * renderer, with whether it was built wide: a camera-facing piece drawn with
 * a 4:3 one (the HUD's 3D tachometer) has exactly that x scale, a wheel any
 * (am_d3d11_proj_note, draw_proj_k). Its depth terms go too: _33 / _34 and
 * the near plane (|_43 / _33|), which every vertex the game projects itself
 * keeps in its z and rhw (am_d3d11_depth_note, depth_kind). */
extern void sub_001075D0_gen(void);
extern float am_d3d11_wide_aspect(void);
extern void am_d3d11_proj_note(float sx, int wide);
extern void am_d3d11_depth_note(float q, float n, int wide);

/* The tachometer and gear at the edge of a wide screen, with the rest
 * of the race HUD (am_hud.c). They are 3D pieces (sub_0007ED40, first in the
 * race's HUD layer 7) drawn with sub_0001C3B0's camera; the layer's others
 * are 2D, which no projection moves. So where the race draws set that camera
 * up for the layer, the projection gets a sideways part: a piece lands as
 * much further right (x += dx w), its shape and perspective the same. The
 * pause menu, the countdown and the menus call sub_0001C3B0 from elsewhere
 * and keep the plain one. Then sub_00107380 makes it current again. */
extern float am_hud_gauge_dx(void);
extern void sub_00107380(void);
static void gauge_to_corner(uint32_t entry)
{
    uint32_t from = MEM32(g_ebp + 4), u;            /* sub_0001C3B0's caller */
    float dx, m31, m34;
    if (from != 0x3C256u && from != 0x3C25Du && from != 0x3B9F2u) return;
    if ((dx = am_hud_gauge_dx()) == 0.0f) return;
    u = MEM32(entry + 32); memcpy(&m31, &u, 4);
    u = MEM32(entry + 44); memcpy(&m34, &u, 4);
    m31 += dx * m34;
    memcpy(&u, &m31, 4);
    MEM32(entry + 32) = u;
    g_esp -= 4; MEM32(g_esp) = 0x20;
    g_esp -= 4; MEM32(g_esp) = 0x00107600u;         /* the return address its own call pushes */
    sub_00107380();
    g_esp += 4;
}

void sub_001075D0(void)
{
    float a, wide = am_d3d11_wide_aspect(), m11, m33, m34, m43;
    uint32_t u = MEM32(g_esp + 0x14), ret = MEM32(g_esp), entry = 0x4453F0u + (MEM32(g_esp + 4) << 6);
    int made_wide = 0;
    memcpy(&a, &u, 4);
    if (wide > 0.0f && a > 1.333f && a < 1.334f && (ret == 0x1C225u || ret == 0x124762u)) {
        memcpy(&u, &wide, 4);
        MEM32(g_esp + 0x14) = u;        /* the caller's argument: cdecl, it pops it */
        made_wide = 1;
    }
    sub_001075D0_gen();
    u = MEM32(entry + 0); memcpy(&m11, &u, 4);
    u = MEM32(entry + 44); memcpy(&m34, &u, 4);
    if (wide > 0.0f && m34 != 0.0f) am_d3d11_proj_note(fabsf(m11 / m34), made_wide);
    u = MEM32(entry + 40); memcpy(&m33, &u, 4);
    u = MEM32(entry + 56); memcpy(&m43, &u, 4);
    if (wide > 0.0f && m34 != 0.0f && m33 != 0.0f) am_d3d11_depth_note(m33 / m34, fabsf(m43 / m33), made_wide);
    if (ret == 0x1C458u) gauge_to_corner(entry);
}

/* ── The sign-in list without "Sign up" ────────────────────────────────
 *
 * The Xbox Live sign-in screen (Xbox Live and System Link alike) lists the
 * accounts, then a "Sign up" row: the input handler sub_0016DC10 builds the
 * rows each frame (0x16DD4A: ebx = the accounts, a flag byte a row at
 * edi + row + 0x87; under 8 rows the next gets flag 4, "Sign up", and ebx
 * one more), the list draw (sub_0016D560) draws message 25 for that row.
 * This port has no sign-up (an Insignia account is made or recovered with
 * Setup Insignia), so right after (its call to sub_0016CBC0, return
 * 0x16DDA2) the row is taken back: flag cleared, ebx one less, so the cursor
 * never reaches it and it is not drawn. With no account at all it stays (the
 * list's only row: the cursor needs one). AM_SIGNUP=1 keeps it. */
extern void sub_0016CBC0_gen(void);
void sub_0016CBC0(void)
{
    static int keep = -1;
    if (keep < 0) { const char *e = getenv("AM_SIGNUP"); keep = e && e[0] == '1'; }
    if (!keep && MEM32(g_esp) == 0x0016DDA2u && (int32_t)g_ebx >= 2 &&
        (MEM8(g_edi + g_ebx - 1 + 0x87) & 4)) {
        MEM8(g_edi + g_ebx - 1 + 0x87) &= (uint8_t)~4u;
        g_ebx--;
    }
    sub_0016CBC0_gen();
}

/* ── System Link: the XOnline API stubs am_lan.c answers ────────────────
 *
 * The game calls Xbox Live through the library's public stubs (each: ecx =
 * CXo, jmp method; docs/system-link.md). With System Link on, am_lan.c
 * answers these instead of Xbox Live; otherwise, and for calls that are not
 * its own, the generated stub runs as before. */
extern int  am_lan_on(void);
extern void am_lan_get_users_after(uint32_t users, uint32_t pcount);
extern int  am_lan_logon(void);
extern int  am_lan_task_continue(void);
extern int  am_lan_task_close(void);
extern int  am_lan_logon_result(void);
extern int  am_lan_get_logon_users(void);
extern int  am_lan_get_service_info(void);
extern void sub_0027FA16_gen(void);
extern void sub_0027FA21_gen(void);
extern void sub_0027FA00_gen(void);
extern void sub_0027FA0B_gen(void);
extern void sub_0027FA30_gen(void);
extern void sub_0027FA51_gen(void);
extern void sub_0027FA5C_gen(void);

void sub_0027FA16(void)                 /* XOnlineGetUsers(pUsers, pdwUsers) */
{
    uint32_t users = MEM32(g_esp + 4), pcount = MEM32(g_esp + 8);
    sub_0027FA16_gen();
    am_lan_get_users_after(users, pcount);
}
void sub_0027FA21(void) { if (!am_lan_logon()) sub_0027FA21_gen(); }            /* XOnlineLogon */
void sub_0027FA00(void) { if (!am_lan_task_continue()) sub_0027FA00_gen(); }    /* XOnlineTaskContinue */
void sub_0027FA0B(void) { if (!am_lan_task_close()) sub_0027FA0B_gen(); }       /* XOnlineTaskClose */
void sub_0027FA30(void) { if (!am_lan_logon_result()) sub_0027FA30_gen(); }     /* the logon task's result */
void sub_0027FA51(void) { if (!am_lan_get_logon_users()) sub_0027FA51_gen(); }  /* XOnlineGetLogonUsers */
void sub_0027FA5C(void) { if (!am_lan_get_service_info()) sub_0027FA5C_gen(); } /* XOnlineGetServiceInfo */

/* Friends, presence, notifications and stats: empty answers once signed in on
 * the LAN (am_lan_generic; the number is the stub's argument count). */
extern int am_lan_generic(uint32_t stub, int nargs);
extern void sub_0027FA93_gen(void);
extern void sub_0027FCEE_gen(void);
extern void sub_0027FD04_gen(void);
extern void sub_0027FD28_gen(void);
extern void sub_0027FD33_gen(void);
extern void sub_0027FD3E_gen(void);
extern void sub_0027FD49_gen(void);
extern void sub_0027FD54_gen(void);
extern void sub_0027FDA1_gen(void);
extern void sub_0027FDAC_gen(void);
extern void sub_0027FDB7_gen(void);
extern void sub_0027FDE4_gen(void);
extern void sub_0027FE05_gen(void);
extern void sub_0027FE26_gen(void);
extern void sub_0027FE31_gen(void);
extern void sub_0027FE3C_gen(void);
extern void sub_0027FE52_gen(void);
extern void sub_0027FE61_gen(void);
extern void sub_0027FE6C_gen(void);
extern void sub_0027FE8E_gen(void);
extern void sub_0027FEB0_gen(void);
extern void sub_0027FFD3_gen(void);
extern void sub_0027FFDE_gen(void);
extern void sub_0027FFE9_gen(void);
extern void sub_0027FFF8_gen(void);
extern void sub_00280007_gen(void);
extern void sub_00280016_gen(void);
void sub_0027FA93(void) { if (!am_lan_generic(0x0027FA93u, 1)) sub_0027FA93_gen(); }
void sub_0027FCEE(void) { if (!am_lan_generic(0x0027FCEEu, 1)) sub_0027FCEE_gen(); }
void sub_0027FD04(void) { if (!am_lan_generic(0x0027FD04u, 6)) sub_0027FD04_gen(); }
void sub_0027FD28(void) { if (!am_lan_generic(0x0027FD28u, 2)) sub_0027FD28_gen(); }
void sub_0027FD33(void) { if (!am_lan_generic(0x0027FD33u, 2)) sub_0027FD33_gen(); }
void sub_0027FD3E(void) { if (!am_lan_generic(0x0027FD3Eu, 3)) sub_0027FD3E_gen(); }
void sub_0027FD49(void) { if (!am_lan_generic(0x0027FD49u, 1)) sub_0027FD49_gen(); }
void sub_0027FD54(void) { if (!am_lan_generic(0x0027FD54u, 3)) sub_0027FD54_gen(); }
void sub_0027FDA1(void) { if (!am_lan_generic(0x0027FDA1u, 4)) sub_0027FDA1_gen(); }
void sub_0027FDAC(void) { if (!am_lan_generic(0x0027FDACu, 2)) sub_0027FDAC_gen(); }
void sub_0027FDB7(void) { if (!am_lan_generic(0x0027FDB7u, 4)) sub_0027FDB7_gen(); }
void sub_0027FDE4(void) { if (!am_lan_generic(0x0027FDE4u, 5)) sub_0027FDE4_gen(); }
void sub_0027FE05(void) { if (!am_lan_generic(0x0027FE05u, 5)) sub_0027FE05_gen(); }
void sub_0027FE26(void) { if (!am_lan_generic(0x0027FE26u, 3)) sub_0027FE26_gen(); }
void sub_0027FE31(void) { if (!am_lan_generic(0x0027FE31u, 3)) sub_0027FE31_gen(); }
void sub_0027FE3C(void) { if (!am_lan_generic(0x0027FE3Cu, 2)) sub_0027FE3C_gen(); }
void sub_0027FE52(void) { if (!am_lan_generic(0x0027FE52u, 6)) sub_0027FE52_gen(); }
void sub_0027FE61(void) { if (!am_lan_generic(0x0027FE61u, 2)) sub_0027FE61_gen(); }
void sub_0027FE6C(void) { if (!am_lan_generic(0x0027FE6Cu, 4)) sub_0027FE6C_gen(); }
void sub_0027FE8E(void) { if (!am_lan_generic(0x0027FE8Eu, 4)) sub_0027FE8E_gen(); }
void sub_0027FEB0(void) { if (!am_lan_generic(0x0027FEB0u, 8)) sub_0027FEB0_gen(); }
void sub_0027FFD3(void) { if (!am_lan_generic(0x0027FFD3u, 4)) sub_0027FFD3_gen(); }
void sub_0027FFDE(void) { if (!am_lan_generic(0x0027FFDEu, 4)) sub_0027FFDE_gen(); }
void sub_0027FFE9(void) { if (!am_lan_generic(0x0027FFE9u, 5)) sub_0027FFE9_gen(); }
void sub_0027FFF8(void) { if (!am_lan_generic(0x0027FFF8u, 8)) sub_0027FFF8_gen(); }
void sub_00280007(void) { if (!am_lan_generic(0x00280007u, 9)) sub_00280007_gen(); }
void sub_00280016(void) { if (!am_lan_generic(0x00280016u, 6)) sub_00280016_gen(); }

/* Matchmaking on the LAN (am_lan.c); XOnlineMatchSearchResultsLen and
 * XOnlineMatchSearchParse stay the library's own. */
extern int am_lan_session_create(void);
extern void sub_0027FBF1_gen(void);
extern int am_lan_session_get_info(void);
extern void sub_0027FC30_gen(void);
extern int am_lan_session_update(void);
extern void sub_0027FC00_gen(void);
extern int am_lan_session_delete(void);
extern void sub_0027FC3B_gen(void);
extern int am_lan_search(void);
extern void sub_0027FC77_gen(void);
extern int am_lan_find_from_id(void);
extern void sub_0027FC59_gen(void);
extern int am_lan_search_get_results(void);
extern void sub_0027FCA1_gen(void);
void sub_0027FBF1(void) { if (!am_lan_session_create()) sub_0027FBF1_gen(); }  /* XOnlineMatchSessionCreate */
void sub_0027FC30(void) { if (!am_lan_session_get_info()) sub_0027FC30_gen(); }  /* XOnlineMatchSessionGetInfo */
void sub_0027FC00(void) { if (!am_lan_session_update()) sub_0027FC00_gen(); }  /* XOnlineMatchSessionUpdate */
void sub_0027FC3B(void) { if (!am_lan_session_delete()) sub_0027FC3B_gen(); }  /* XOnlineMatchSessionDelete */
void sub_0027FC77(void) { if (!am_lan_search()) sub_0027FC77_gen(); }  /* XOnlineMatchSearch */
void sub_0027FC59(void) { if (!am_lan_find_from_id()) sub_0027FC59_gen(); }  /* XOnlineMatchSessionFindFromID */
void sub_0027FCA1(void) { if (!am_lan_search_get_results()) sub_0027FCA1_gen(); }  /* XOnlineMatchSearchGetResults */

/* System link: what XNet answers (am_lan.c logs it). */
extern void am_lan_xnet_note(const char *what, uint32_t pkid, uint32_t a, uint32_t b, uint32_t ret);
extern void sub_0026B926_gen(void);
extern void sub_0026B980_gen(void);
extern void sub_0026B98F_gen(void);
extern void am_lan_qos_started(uint32_t cxna, uint32_t apkid, uint32_t pxnqos);
extern void am_lan_joined(uint32_t pkid);
void sub_0026B926(void)  /* XNetRegisterKey(pxnkid, pxnkey) */
{
    uint32_t pkid = MEM32(g_esp + 4);
    sub_0026B926_gen();
    if (!g_eax) am_lan_joined(pkid);
    am_lan_xnet_note("XNetRegisterKey", pkid, 0, 0, g_eax);
}
void sub_0026B980(void)  /* XNetQosListen(pxnkid, pb, cb, dwBitsPerSec, dwFlags) */
{
    uint32_t pkid = MEM32(g_esp + 4), cb = MEM32(g_esp + 12), fl = MEM32(g_esp + 20);
    sub_0026B980_gen();
    am_lan_xnet_note("XNetQosListen", pkid, cb, fl, g_eax);
}
void sub_0026B98F(void)  /* XNetQosLookup(cxna, apxna, apxnkid, apxnkey, cina, aina, adwServiceId, cProbes, bps, flags, hEvent, ppxnqos) */
{
    uint32_t cxna = MEM32(g_esp + 4), apkid = MEM32(g_esp + 12), probes = MEM32(g_esp + 32);
    uint32_t ppxnqos = MEM32(g_esp + 48);
    sub_0026B98F_gen();
    am_lan_xnet_note("XNetQosLookup", cxna ? MEM32(apkid) : 0, cxna, probes, g_eax);
    if (!g_eax && ppxnqos) am_lan_qos_started(cxna, apkid, MEM32(ppxnqos));
}

/* The main menu's network level: Xbox Live or System Link (am_netmenu.c). */
extern void am_netmenu_main(void);
extern void am_netmenu_second(void);
extern void am_netmenu_chosen(void);
extern void sub_000F19D0_gen(void);
extern void sub_000F1D40_gen(void);
extern void sub_000F0E40_gen(void);
void sub_000F19D0(void) { sub_000F19D0_gen(); am_netmenu_main(); }    /* the main menu */
void sub_000F1D40(void) { sub_000F1D40_gen(); am_netmenu_second(); }  /* its second level */
void sub_000F0E40(void) { am_netmenu_chosen(); sub_000F0E40_gen(); }  /* a second-level entry chosen */
extern void am_netmenu_live(void);
extern void sub_00097A30_gen(void);
void sub_00097A30(void) { am_netmenu_live(); sub_00097A30_gen(); }   /* the Xbox Live mode, each frame */
extern void am_lan_qos_started(uint32_t cxna, uint32_t apkid, uint32_t pxnqos);
extern void am_lan_qos_release(uint32_t pxnqos);
extern void sub_0026B9AB_gen(void);
void sub_0026B9AB(void)  /* XNetQosRelease(pxnqos) */
{
    am_lan_qos_release(MEM32(g_esp + 4));
    sub_0026B9AB_gen();
}

/* ── "Unlock everything" (AM_UNLOCK_ALL, F1 menu and Config.exe) ───────
 *
 * Guest 0x0002B270 is the game's one lock check, IsLocked(id): cdecl, id
 * at [esp+4], eax = 1 locked / 0 available. Ids 0..0x15 are the secret
 * course (Tamiya) and cars and makers (bits at 0x91807C), 0x16..0x20 the
 * tuning levels (0x918080), 0x21 one more reward (0x918084). Every course,
 * car and maker list asks it, directly or through small wrappers that
 * tail-jump here. The game itself answers 0 for every id in network mode
 * ([0x918DA0]+0x3A == 3); the switch does the same offline. No guest
 * memory is written, so the unlock bits in the save stay as earned. */
extern int  am_unlock_all(void);
extern void sub_0002B270_gen(void);
void sub_0002B270(void)
{
    if (am_unlock_all()) {
        g_eax = 0;
        g_esp += 4;                     /* ret (caller pops the argument) */
        return;
    }
    sub_0002B270_gen();
}

/* CRI's error handler, guest 0x001237D0: `jmp $`. The game registers it at
 * sound setup (sub_00014450 -> sub_001237E0 -> sub_001B79F0, slot
 * 0x795A98); CRI formats every error message at 0x956FC0 and calls it as
 * handler(arg, message) (sub_001B7340, sub_001B7390, sub_001B73C0). The
 * game's handler spins forever, so any CRI error hung the thread that
 * reported it: the picture stopped with the game loop still running (on
 * Proton, issue 11; "adxm_goto_mwidle_border" in docs/NOTES.md). Log the
 * message and return, which is what CRI does with no handler set: the
 * caller goes on. */
#ifdef _WIN32
__declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);
#define AM_THREAD_ID() GetCurrentThreadId()
#else
#include <sys/syscall.h>
#include <unistd.h>
#define AM_THREAD_ID() ((unsigned long)syscall(SYS_gettid))
#endif
void sub_001237D0(void)
{
    static volatile long told;
    uint32_t msg = MEM32(g_esp + 8);
    char text[160];
    int i;
    for (i = 0; i < (int)sizeof text - 1; i++) {
        char c = msg ? (char)MEM8(msg + (uint32_t)i) : 0;
        if (!c) break;
        text[i] = (c == '\n' || c == '\r') ? ' ' : c;
    }
    text[i] = 0;
    if (told++ < 50)
        fprintf(stderr, "[ADX] CRI error (thread %lu), the game goes on: %s\n", AM_THREAD_ID(), text);
    g_esp += 4;                         /* ret (the caller pops the arguments) */
}

/* ── The Japanese PS2 release's handling (src/am_ps2handling.c) ─────────
 *
 * AM_HANDLING: car setup, the frame's car_move and the steps inside it that
 * differ. Set to US, or in a replay or on Xbox Live, the
 * generated bodies run. */
#include "am_ps2handling.h"
extern void sub_000C2DC0_gen(void);
void sub_000C2DC0(void) { am_ps2h_car_init(sub_000C2DC0_gen); }
extern void sub_000D5380_gen(void);
void sub_000D5380(void) { am_ps2h_car_move(sub_000D5380_gen); }
extern void sub_000D3800_gen(void);
void sub_000D3800(void) { am_ps2h_accel_input(sub_000D3800_gen); }
extern void sub_000D13A0_gen(void);
void sub_000D13A0(void) { am_ps2h_brake_input(sub_000D13A0_gen); }
/* The triggers as analog pedals (src/am_triggers.c): buttons to actions, in a race. */
#include "am_triggers.h"
extern void sub_000E6910_gen(void);
volatile unsigned g_am_race_ticks;          /* goes up while a race is driven (d3d11_backend.c, in_race) */
void sub_000E6910(void) { g_am_race_ticks++; am_triggers_map(sub_000E6910_gen); }
extern void sub_000CF520_gen(void);
void sub_000CF520(void) { am_ps2h_force(); sub_000CF520_gen(); }
extern void sub_000D0BD0_gen(void);
void sub_000D0BD0(void) { if (!am_ps2h_steering()) sub_000D0BD0_gen(); }
extern void sub_000CB0A0_gen(void);
void sub_000CB0A0(void) { if (!am_ps2h_steer_max()) sub_000CB0A0_gen(); }
extern void sub_000D35F0_gen(void);
void sub_000D35F0(void) { if (!am_ps2h_weight()) sub_000D35F0_gen(); }
extern void sub_000CBBE0_gen(void);
void sub_000CBBE0(void) { if (!am_ps2h_side_brake()) sub_000CBBE0_gen(); }
extern void sub_000D5310_gen(void);
void sub_000D5310(void) { if (!am_ps2h_accel()) sub_000D5310_gen(); }
extern void sub_000D12A0_gen(void);
void sub_000D12A0(void) { if (!am_ps2h_rpm_for_speed()) sub_000D12A0_gen(); }
extern void sub_000D5580_gen(void);
void sub_000D5580(void) { if (!am_ps2h_gear_down()) sub_000D5580_gen(); }

/* ── The USB driver's cancel (XPP, guest 0x002B827E) ────────────────────
 *
 * The game gives a request to the controller 50 ms, then cancels it and
 * waits for the cancel to finish. The original raises the IRQL and goes on
 * without looking whether the request completed in the meantime: it pauses
 * the endpoint, and if the finished request is reused for another endpoint
 * before the clean-up, the wrong one is resumed. The game then hung before its
 * first picture (some Linux starts: opening the pads held USB up for 50 ms).
 *
 * So raise first, which also runs a completion that is already queued, and
 * leave a completed request alone: its completion routine has run. The flags
 * at +0x22 are 2 from the submit on, and gain 8 only when it completes.
 *
 * stdcall (controller, request); the result is the original's "pending". */
#define eax g_eax                       /* the call macro names it */
extern void sub_002B827E_gen(void);
void sub_002B827E(void)
{
    uint32_t request = MEM32(g_esp + 8);
    uint32_t saved = g_esp, old;

    PUSH32(g_esp, 0x002B829Bu);
    RECOMP_ICALL_SAFE_AT(MEM32(0x002BC16Cu), saved, 0x002B8295u);   /* KeRaiseIrqlToDpcLevel */
    old = LO8(g_eax);
    if (MEM8(request + 0x22) & 8) {
        g_eax = 0x40020000u;
        g_esp += 12;                    /* ret 8 */
    } else {
        sub_002B827E_gen();
    }
    request = g_eax;
    saved = g_esp;
    g_ecx = old;
    PUSH32(g_esp, 0x002B832Du);
    RECOMP_ICALL_SAFE_AT(MEM32(0x002BC168u), saved, 0x002B8327u);   /* KfLowerIrql */
    g_eax = request;
}
#undef eax
