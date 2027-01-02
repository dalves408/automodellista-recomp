/**
 * Racing wheels: see am_wheel.h.
 *
 * A wheel is an SDL joystick (SDL reports it as a wheel, or it is a known
 * Logitech one, or its name matches AM_WHEEL_NAME). It is kept away from the
 * SDL3 pad layer (g_sdl3pad_skip) and merged into the first controller
 * through the toolkit's g_xbox_input_extra hook, the way the keyboard is:
 *
 *   steering   left stick X, with AM_WHEEL_RANGE degrees of wheel for full lock
 *   gas pedal  A (the game's controller type A, its default), or the right
 *              trigger with AM_WHEEL_TYPE=c (type C)
 *   brake      X, or the left trigger with type C
 *              The game reads both as on or off, on either button type; with
 *              AM_WHEEL_PULSE=1 a pedal part-way down pulses them instead
 *   paddles    up shift and down shift: the triggers, or B and A with type C
 *   H shifter  the game is sequential: a gear picked on the shifter becomes
 *              up/down shift presses until the game's gear (read from its
 *              memory) is the one picked; neutral leaves the gear alone
 *   hat        d-pad
 *   buttons    A B Y black white start back, per AM_WHEEL_BUTTONS
 *
 * What drives what is a list of bindings (Bind): the wheel's built-in layout,
 * then AM_WHEEL_AXES / GEARS / BUTTONS, then what the F1 menu's WHEEL BUTTONS
 * page assigned (automodellista.ini, a [wheel VID:PID] section a wheel). A
 * binding can be on another USB device: pedals or a shifter of their own.
 *
 * Some wheels (a Fanatec CSL DD) are two devices with one name and VID:PID,
 * and only one of them takes force feedback: that one is the wheel. The other
 * can claim it too and then fail to start it, so what counts is the one that
 * opens. Devices that share an id are told apart by their place in SDL's list
 * ("twin").
 *
 * Force feedback (SDL haptic): a centring spring that stiffens with the
 * car's speed, a little damping, and the game's own rumble as a shake.
 *
 * With the Japanese handling (am_ps2handling.c) a race has what the PS2 game
 * does with a GT Force instead: its steering curve, analogue pedals, and its
 * forces (gt_force_control there; ps2_forces here).
 *
 * The game's state comes from fixed addresses found by comparing memory
 * dumps (AM_RAMDUMP) against the HUD, those of the first car; in a race
 * am_ps2handling.c tells which car is driven here (am_wheel_game_car):
 *   0x008B65C8  float  player car speed, m/s
 *   0x008B6460  u8     player car gear: 0 reverse, 1 neutral, 2 first ... 7 sixth
 */
#include <windows.h>
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp/gen/recomp_types.h"
#include "am_wheel.h"
#include "am_config.h"
#ifdef AM_WHEEL_DEBUG
void am_wheel_diag_probe(void);          /* am_wheel_diag.c */
#endif

/* ---- debug: memory dumps ------------------------------------------------- */

/* AM_RAMDUMP=<file>. When that file appears, the game's memory
 * (0x00010000-0x04000000) is written to <file>.<n>.bin and the file is
 * deleted. Used to find the car's speed and gear. Off unless set.
 * Windows only (VirtualQuery). */
#ifndef _WIN32
static void ramdump_poll(void) {}
#else
static void ramdump_poll(void)
{
    static int on = -1;
    static char req[MAX_PATH];
    static unsigned n;
    char out[MAX_PATH + 32];
    FILE *f;
    uint32_t va;

    if (on < 0) {
        const char *e = getenv("AM_RAMDUMP");
        on = e && *e;
        if (on) snprintf(req, sizeof req, "%s", e);
    }
    if (!on || GetFileAttributesA(req) == INVALID_FILE_ATTRIBUTES)
        return;
    snprintf(out, sizeof out, "%s.%u.bin", req, ++n);
    if ((f = fopen(out, "wb")) != NULL) {
        static uint8_t zero[4096];
        for (va = 0x00010000u; va < 0x04000000u; va += 4096) {
            MEMORY_BASIC_INFORMATION mi;
            const void *p = (const void *)XBOX_PTR(va);
            if (VirtualQuery(p, &mi, sizeof mi) && mi.State == MEM_COMMIT &&
                !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                fwrite(p, 1, 4096, f);
            else
                fwrite(zero, 1, 4096, f);
        }
        fclose(f);
    }
    DeleteFileA(req);
    fprintf(stderr, "[RAMDUMP] %s\n", out);
    fflush(stderr);
}
#endif

#if !defined(AM_INPUT_SDL3)

void am_wheel_install(void) {}
void am_wheel_frame(void) { ramdump_poll(); }
void am_wheel_settings_changed(void) {}
int  am_wheel_now(char *name, size_t n, double *steer) { (void)name; (void)n; (void)steer; return 0; }
int  am_wheel_drive(double *steer, double *gas, double *brake) { (void)steer; (void)gas; (void)brake; return 0; }
void am_wheel_game_car(unsigned int car) { (void)car; }
void am_wheel_force(float kmh, int shake, int knock, float revs, float rpm) { (void)kmh; (void)shake; (void)knock; (void)revs; (void)rpm; }
void am_wheel_racing(void) {}
int  am_wheel_ps2_curve(void) { return 1; }
int  am_wheel_ps2_pedals(void) { return 1; }
unsigned am_wheel_menu_bits(void) { return 0; }
const AmWheelUi *am_wheel_ui(void) { return NULL; }

#else

#include <SDL3/SDL.h>
#include "../external/xboxrecomp/src/input/xinput_xbox.h"

extern int  (*g_xbox_input_extra)(DWORD dwPort, XBOX_INPUT_STATE *pState);
extern void (*g_xbox_rumble_extra)(DWORD dwPort, WORD wLeft, WORD wRight);
extern int  (*g_sdl3pad_skip)(unsigned int joystick_id);

#define GAME_CAR_VA   0x008B6340u
static volatile LONG s_car_va = GAME_CAR_VA;
#define GAME_SPEED_VA ((uint32_t)s_car_va + 0x288u)
#define GAME_GEAR_VA  ((uint32_t)s_car_va + 0x120u)
#define GAME_STICK_LX_VA 0x0042ED7Cu   /* first controller's left stick X after the game's dead zone, float -1..1 */
#define GEAR_R 0
#define GEAR_N 1

/* What a wheel button can press. */
enum { M_NONE, M_A, M_B, M_X, M_Y, M_BLACK, M_WHITE, M_START, M_BACK,
       M_UP, M_DOWN, M_LEFT, M_RIGHT, M_UPSHIFT, M_DOWNSHIFT, M_LT, M_RT };
static const char *const k_map_names[] = {
    "none", "a", "b", "x", "y", "black", "white", "start", "back",
    "up", "down", "left", "right", "upshift", "downshift", "lt", "rt" };

#define MAXBTN 128

typedef struct {
    int steer, gas, brake, clutch;      /* axis numbers, -1 none */
    int gear_btn[7];                    /* buttons for gears 1-6, then reverse; -1 none */
    unsigned char btn[MAXBTN];          /* button -> M_* */
} Layout;

/* ---- settings -------------------------------------------------------- */

static struct {
    int    enabled;          /* AM_WHEEL: 0 off, else on when a wheel is found */
    char   name[64];         /* AM_WHEEL_NAME: part of the device name (case ignored) */
    double lock;             /* AM_WHEEL_LOCK: the wheel's rotation, lock to lock, degrees */
    double range;            /* AM_WHEEL_RANGE: degrees of rotation for the game's full lock */
    double deadzone;         /* AM_WHEEL_DEADZONE: centre dead zone, % */
    double curve;            /* AM_WHEEL_CURVE: steering ^ (curve / 100), 100 = linear */
    int    ps2_curve;        /* AM_WHEEL_CURVE=original, or not set: the PS2 game's with the Japanese handling, else linear */
    int    ps2_pedals;       /* AM_WHEEL_PEDALS: original (the PS2 game's dead first part) or full */
    int    ps2_forces;       /* AM_WHEEL_FORCES: original (the PS2 game's) or spring */
    double shake;            /* AM_WHEEL_SHAKE: %, of either */
    double engine;           /* AM_WHEEL_ENGINE: %, the engine's vibration */
    unsigned dev_vid, dev_pid;   /* AM_WHEEL_DEVICE=VID:PID: the wheel to use; 0: found by itself */
    double game_dz;          /* the game's own stick dead zone, cancelled (AM_WHEEL_GAME_DEADZONE, %) */
    double pedal_dz;         /* AM_WHEEL_PEDAL_DEADZONE: %, at both ends */
    int    ffb;              /* AM_WHEEL_FFB: strength %, 0 off */
    int    clutch_shift;     /* AM_WHEEL_CLUTCH: 1 = H shifter changes gear only with the clutch in */
    int    log;              /* AM_WHEEL_LOG: 1 = inputs and the game's gear/speed to the log */
    int    type_c;           /* AM_WHEEL_TYPE=c: the game's controller type C (Options >
                              * controller): accelerator R, brake L, up shift B, down
                              * shift A. Type A (the default): accelerator A, brake X,
                              * up shift R, down shift L. */
    int    pulse;            /* AM_WHEEL_PULSE: 1 = part-way pedals pulse the game's on/off
                              * accelerator and brake, on for that share of the time */
    int    pulse_ms;         /* AM_WHEEL_PULSE_MS: length of one on/off step (100) */
    char   sim[MAX_PATH];    /* AM_WHEEL_SIM: a simulated wheel driven from this file (testing) */
} s_cfg;

static int env_int(const char *k, int def)
{
    const char *e = getenv(k);
    return e && *e ? atoi(e) : def;
}

static double env_num(const char *k, double def)
{
    const char *e = getenv(k);
    return e && *e ? atof(e) : def;
}

static int s_smooth = 1;                /* the PS2 forces without their jump (AM_WHEEL_SMOOTH=0: as the PS2 had them) */

static void read_settings(void)
{
    const char *e;
    s_cfg.enabled = env_int("AM_WHEEL", 1);
    e = getenv("AM_WHEEL_NAME");
    snprintf(s_cfg.name, sizeof s_cfg.name, "%s", e ? e : "");
    s_cfg.lock = env_num("AM_WHEEL_LOCK", 900);
    s_cfg.range = env_num("AM_WHEEL_RANGE", 270);
    s_cfg.deadzone = env_num("AM_WHEEL_DEADZONE", 0);
    e = getenv("AM_WHEEL_CURVE");
    s_cfg.ps2_curve = !e || !*e || !_stricmp(e, "original");
    s_cfg.curve = s_cfg.ps2_curve ? 100 : atof(e);
    e = getenv("AM_WHEEL_PEDALS");
    s_cfg.ps2_pedals = !(e && !_stricmp(e, "full"));
    e = getenv("AM_WHEEL_FORCES");
    s_cfg.ps2_forces = !(e && !_stricmp(e, "spring"));
    s_cfg.shake = env_num("AM_WHEEL_SHAKE", 100) / 100.0;
    if (!(s_cfg.shake >= 0 && s_cfg.shake <= 3)) s_cfg.shake = 1;
    s_cfg.engine = env_num("AM_WHEEL_ENGINE", 100) / 100.0;
    if (!(s_cfg.engine >= 0 && s_cfg.engine <= 3)) s_cfg.engine = 1;
    e = getenv("AM_WHEEL_DEVICE");
    if (!e || sscanf(e, "%x:%x", &s_cfg.dev_vid, &s_cfg.dev_pid) != 2) s_cfg.dev_vid = s_cfg.dev_pid = 0;
    if (!(s_cfg.curve >= 100 && s_cfg.curve <= 300)) s_cfg.curve = 100;
    s_cfg.game_dz = env_num("AM_WHEEL_GAME_DEADZONE", 24) / 100.0;
    if (s_cfg.game_dz < 0 || s_cfg.game_dz > 0.9) s_cfg.game_dz = 0;
    s_cfg.pedal_dz = env_num("AM_WHEEL_PEDAL_DEADZONE", 3);
    s_cfg.ffb = env_int("AM_WHEEL_FFB", 70);
    s_cfg.clutch_shift = env_int("AM_WHEEL_CLUTCH", 0);
#ifdef AM_WHEEL_DEBUG
    s_cfg.log = env_int("AM_WHEEL_LOG", 1);
#else
    s_cfg.log = env_int("AM_WHEEL_LOG", 0);
#endif
    s_cfg.pulse = env_int("AM_WHEEL_PULSE", 0);
    s_cfg.pulse_ms = env_int("AM_WHEEL_PULSE_MS", 100);
    if (s_cfg.pulse_ms < 1) s_cfg.pulse_ms = 1;
    e = getenv("AM_WHEEL_TYPE");
    s_cfg.type_c = e && (e[0] == 'c' || e[0] == 'C');
    e = getenv("AM_WHEEL_SIM");
    snprintf(s_cfg.sim, sizeof s_cfg.sim, "%s", e ? e : "");
    if (s_cfg.lock < 90) s_cfg.lock = 90;
    if (s_cfg.range < 30) s_cfg.range = 30;
    if (s_cfg.range > s_cfg.lock) s_cfg.range = s_cfg.lock;
    if (s_cfg.ffb < 0) s_cfg.ffb = 0;
    if (s_cfg.ffb > 100) s_cfg.ffb = 100;
}

/* ---- layouts --------------------------------------------------------- */

/* Known Logitech product ids, and which family's layout they take. The
 * button numbers are SDL's (from 0). Taken from the wheels' published
 * DirectInput layouts; AM_WHEEL_LOG prints what the wheel really sends, and
 * the AM_WHEEL_* settings below override every part. */
enum { FAM_GENERIC, FAM_G27, FAM_G29, FAM_G920 };
static const struct { Uint16 pid; int fam; const char *model; } k_logitech[] = {
    { 0xC294, FAM_G27,  "Driving Force" },
    { 0xC295, FAM_G27,  "MOMO Force" },
    { 0xCA03, FAM_G27,  "MOMO Racing" },
    { 0xC298, FAM_G27,  "Driving Force Pro" },
    { 0xC29A, FAM_G27,  "Driving Force GT" },
    { 0xC299, FAM_G27,  "G25" },
    { 0xC29B, FAM_G27,  "G27" },
    { 0xC24F, FAM_G29,  "G29" },
    { 0xC260, FAM_G29,  "G29" },
    { 0xC266, FAM_G29,  "G923" },
    { 0xC267, FAM_G29,  "G923" },
    { 0xC262, FAM_G920, "G920" },
    { 0xC26D, FAM_G920, "G923 (Xbox)" },
    { 0xC26E, FAM_G920, "G923 (Xbox)" },
};

static void layout_default(Layout *L, int fam)
{
    int i;
    memset(L, 0, sizeof *L);
    L->steer = 0; L->gas = 1; L->brake = 2; L->clutch = 3;
    for (i = 0; i < 7; i++) L->gear_btn[i] = -1;
    switch (fam) {
    case FAM_G27:   /* G25/G27: shifter buttons 0-3, paddles 4/5, wheel 6/7, gears 8-13, reverse 14 */
        L->btn[0] = M_START; L->btn[1] = M_BACK; L->btn[2] = M_Y; L->btn[3] = M_BLACK;
        L->btn[4] = M_UPSHIFT; L->btn[5] = M_DOWNSHIFT;
        L->btn[6] = M_A; L->btn[7] = M_B;
        for (i = 0; i < 7; i++) L->gear_btn[i] = 8 + i;
        L->btn[15] = M_WHITE;
        break;
    case FAM_G29:   /* cross square circle triangle, paddles, R2 L2, share options; gears 12-17, reverse 18 */
        L->btn[0] = M_A; L->btn[1] = M_BLACK; L->btn[2] = M_B; L->btn[3] = M_WHITE;
        L->btn[4] = M_UPSHIFT; L->btn[5] = M_DOWNSHIFT;
        L->btn[6] = M_Y; L->btn[8] = M_BACK; L->btn[9] = M_START;
        L->btn[23] = M_START;   /* the Enter button by the red dial */
        for (i = 0; i < 7; i++) L->gear_btn[i] = 12 + i;
        break;
    case FAM_G920:  /* A B X Y, paddles, menu view; gears 12-17, reverse 18 */
        L->btn[0] = M_A; L->btn[1] = M_B; L->btn[2] = M_BLACK; L->btn[3] = M_WHITE;
        L->btn[4] = M_UPSHIFT; L->btn[5] = M_DOWNSHIFT;
        L->btn[6] = M_START; L->btn[7] = M_BACK;
        for (i = 0; i < 7; i++) L->gear_btn[i] = 12 + i;
        break;
    default:
        L->clutch = -1;
        L->btn[0] = M_A; L->btn[1] = M_B; L->btn[2] = M_BLACK; L->btn[3] = M_WHITE;
        L->btn[4] = M_UPSHIFT; L->btn[5] = M_DOWNSHIFT;
        L->btn[6] = M_BACK; L->btn[7] = M_START;
        break;
    }
}

/* The AM_WHEEL_* layout settings, on top of the defaults:
 *   AM_WHEEL_AXES=steer,gas,brake,clutch     axis numbers, -1 for none
 *   AM_WHEEL_GEARS=b1,b2,b3,b4,b5,b6,bR      H shifter buttons, -1 for none
 *   AM_WHEEL_BUTTONS=7:start,6:back,...      button:action (a b x y black white
 *                                            start back up down left right
 *                                            upshift downshift lt rt none) */
static void layout_settings(Layout *L)
{
    const char *e;
    if ((e = getenv("AM_WHEEL_AXES")) != NULL && *e) {
        int v[4] = { L->steer, L->gas, L->brake, L->clutch };
        int n = 0;
        while (*e && n < 4) {
            v[n++] = atoi(e);
            e = strchr(e, ',');
            if (!e) break;
            e++;
        }
        L->steer = v[0]; L->gas = v[1]; L->brake = v[2]; L->clutch = v[3];
    }
    if ((e = getenv("AM_WHEEL_GEARS")) != NULL && *e) {
        int n = 0;
        while (*e && n < 7) {
            L->gear_btn[n++] = atoi(e);
            e = strchr(e, ',');
            if (!e) break;
            e++;
        }
        while (n < 7) L->gear_btn[n++] = -1;
    }
    if ((e = getenv("AM_WHEEL_BUTTONS")) != NULL && *e) {
        while (*e) {
            char word[16];
            int b = atoi(e), m, k = 0;
            const char *c = strchr(e, ':');
            if (!c) break;
            c++;
            while (*c && *c != ',' && k < (int)sizeof word - 1)
                word[k++] = (char)tolower((unsigned char)*c++);
            word[k] = 0;
            for (m = 0; m < (int)(sizeof k_map_names / sizeof k_map_names[0]); m++)
                if (!strcmp(word, k_map_names[m]) && b >= 0 && b < MAXBTN)
                    L->btn[b] = (unsigned char)m;
            e = *c == ',' ? c + 1 : c;
        }
    }
}

/* ---- bindings -------------------------------------------------------- */

enum { K_NONE = AM_WK_NONE, K_AXIS = AM_WK_AXIS, K_BUTTON = AM_WK_BUTTON, K_HAT = AM_WK_HAT };

typedef struct {
    unsigned char kind, hat;            /* K_*; hat: the direction (SDL_HAT_*) */
    short n;                            /* axis, button or hat number, from 0 */
    Uint16 vid, pid;                    /* another USB device; 0, 0: the wheel itself */
    short rest, full;                   /* axis: % of its range at rest and pressed; equal: not measured */
    unsigned char twin;                 /* which of several with that VID:PID, from 1; 0: not said */
} Bind;

#define SLOTS 3
static Bind s_bind[AM_WB_COUNT][SLOTS];

/* The [wheel VID:PID] names, and what each presses on the Xbox pad. */
static const struct { const char *ini; int m; } k_wb[AM_WB_COUNT] = {
    { "steering", M_NONE }, { "accelerator", M_NONE }, { "brake", M_NONE }, { "clutch", M_NONE },
    { "up_shift", M_UPSHIFT }, { "down_shift", M_DOWNSHIFT }, { "emergency_brake", M_B },
    { "gear_1", M_NONE }, { "gear_2", M_NONE }, { "gear_3", M_NONE }, { "gear_4", M_NONE }, { "gear_5", M_NONE },
    { "gear_6", M_NONE }, { "reverse", M_NONE },
    { "rear_view", M_BLACK }, { "change_view", M_WHITE }, { "hazard_lights", M_Y }, { "horn", M_BACK },
    { "start", M_START }, { "ok", M_A }, { "menu_back", M_B }, { "menu_up", M_UP }, { "menu_down", M_DOWN }, { "menu_left", M_LEFT },
    { "menu_right", M_RIGHT }, { "button_x", M_X }, { "left_trigger", M_LT }, { "right_trigger", M_RT } };

static const char *hat_name(int h)
{
    return h == SDL_HAT_UP ? "up" : h == SDL_HAT_RIGHT ? "right" : h == SDL_HAT_DOWN ? "down" : "left";
}

static void bind_add(int w, Bind b)
{
    int i;
    if (b.kind == K_NONE) return;
    for (i = 0; i < SLOTS; i++)
        if (s_bind[w][i].kind == K_NONE) { s_bind[w][i] = b; return; }
}

static Bind bind_make(int kind, int n)
{
    Bind b;
    memset(&b, 0, sizeof b);
    b.kind = (unsigned char)(n < 0 ? K_NONE : kind);
    b.n = (short)n;
    return b;
}

/* One binding as the ini has it: "axis 1 100>-98", "button 4", "hat 0 up", with " @VID:PID" for another device
 * (" @VID:PID/2": the second of those that share the id). */
static void bind_str(const Bind *b, char *out, size_t n)
{
    char dev[24] = "";
    if ((b->vid || b->pid) && b->twin) snprintf(dev, sizeof dev, " @%04X:%04X/%d", b->vid, b->pid, b->twin);
    else if (b->vid || b->pid) snprintf(dev, sizeof dev, " @%04X:%04X", b->vid, b->pid);
    if (b->kind == K_AXIS && b->rest != b->full) snprintf(out, n, "axis %d %d>%d%s", b->n, b->rest, b->full, dev);
    else if (b->kind == K_AXIS) snprintf(out, n, "axis %d%s", b->n, dev);
    else if (b->kind == K_BUTTON) snprintf(out, n, "button %d%s", b->n, dev);
    else if (b->kind == K_HAT) snprintf(out, n, "hat %d %s%s", b->n, hat_name(b->hat), dev);
    else snprintf(out, n, "none");
}

static Bind bind_parse(const char *t)
{
    Bind b;
    char word[16] = "", dir[16] = "";
    const char *at = strchr(t, '@');
    int n = -1, rest = 0, full = 0;
    unsigned v = 0, p = 0, tw = 0;
    memset(&b, 0, sizeof b);
    if (sscanf(t, " %15s %d", word, &n) != 2 || n < 0 || n > 255) return b;
    if (!_stricmp(word, "button")) b.kind = K_BUTTON;
    else if (!_stricmp(word, "axis")) {
        b.kind = K_AXIS;
        if (sscanf(t, " %*s %*d %d>%d", &rest, &full) == 2 && abs(rest) <= 100 && abs(full) <= 100) {
            b.rest = (short)rest;
            b.full = (short)full;
        }
    } else if (!_stricmp(word, "hat") && sscanf(t, " %*s %*d %15s", dir) == 1) {
        b.kind = K_HAT;
        b.hat = !_stricmp(dir, "up") ? SDL_HAT_UP : !_stricmp(dir, "right") ? SDL_HAT_RIGHT
              : !_stricmp(dir, "down") ? SDL_HAT_DOWN : SDL_HAT_LEFT;
    }
    b.n = (short)n;
    if (at && sscanf(at + 1, "%x:%x/%u", &v, &p, &tw) >= 2) {
        b.vid = (Uint16)v;
        b.pid = (Uint16)p;
        b.twin = (unsigned char)(tw <= 255 ? tw : 0);
    }
    return b;
}

static Uint16 s_vid, s_pid;             /* the wheel in use */

static void bind_section(char *out, size_t n) { snprintf(out, n, "wheel %04X:%04X", s_vid, s_pid); }

/* The bindings of the wheel in use: its layout (which the AM_WHEEL_* settings changed already), then the ini. */
static void binds_load(const Layout *L)
{
    static const unsigned char hats[4] = { SDL_HAT_UP, SDL_HAT_DOWN, SDL_HAT_LEFT, SDL_HAT_RIGHT };
    char sec[32], v[160], *tok, *p;
    int i, w, own = 0;
    memset(s_bind, 0, sizeof s_bind);
    bind_add(AM_WB_STEER, bind_make(K_AXIS, L->steer));
    bind_add(AM_WB_GAS, bind_make(K_AXIS, L->gas));
    bind_add(AM_WB_BRAKE, bind_make(K_AXIS, L->brake));
    bind_add(AM_WB_CLUTCH, bind_make(K_AXIS, L->clutch));
    for (i = 0; i < 7; i++) bind_add(AM_WB_GEAR1 + i, bind_make(K_BUTTON, L->gear_btn[i]));
    for (i = 0; i < 4; i++) {
        Bind b = bind_make(K_HAT, 0);
        b.hat = hats[i];
        bind_add(AM_WB_UP + i, b);
    }
    for (i = 0; i < MAXBTN; i++)
        for (w = 0; L->btn[i] && w < AM_WB_COUNT; w++)
            if (k_wb[w].m == L->btn[i]) bind_add(w, bind_make(K_BUTTON, i));
    bind_section(sec, sizeof sec);
    for (w = 0; w < AM_WB_COUNT; w++) {
        GetPrivateProfileStringA(sec, k_wb[w].ini, "\x01", v, sizeof v, am_ini_path());
        if (v[0] == 1) continue;                    /* no line: the default */
        memset(s_bind[w], 0, sizeof s_bind[w]);
        for (p = v; (tok = strtok(p, ",")) != NULL; p = NULL) bind_add(w, bind_parse(tok));
        if (w == AM_WB_EBRAKE) own = 1;
    }
    /* The player's own emergency brake, and no word on "back" (from before it had a
     * line): the layout's button for it may do something else by now. */
    GetPrivateProfileStringA(sec, k_wb[AM_WB_BACK].ini, "\x01", v, sizeof v, am_ini_path());
    if (own && v[0] == 1) memset(s_bind[AM_WB_BACK], 0, sizeof s_bind[AM_WB_BACK]);
}

/* Write one action's line. */
static void bind_save(int w)
{
    char sec[32], v[160] = "", one[48];
    int i;
    for (i = 0; i < SLOTS; i++)
        if (s_bind[w][i].kind) {
            bind_str(&s_bind[w][i], one, sizeof one);
            if (v[0]) strcat(v, ", ");
            strcat(v, one);
        }
    bind_section(sec, sizeof sec);
    if (!WritePrivateProfileStringA(sec, k_wb[w].ini, v[0] ? v : "none", am_ini_path()))
        fprintf(stderr, "  [WHEEL] could not save %s\n", k_wb[w].ini);
}

/* ---- the device ------------------------------------------------------ */

static SRWLOCK       s_lock = SRWLOCK_INIT;
static int           s_started;
static SDL_Joystick *s_joy;
static SDL_JoystickID s_joy_id;
static int           s_joy_ffb;         /* it takes force feedback */
static SDL_JoystickID s_dead[8];        /* claim force feedback, but it did not open */
static int           s_ndead;
static int           s_twin;            /* its place among the devices with its VID:PID, from 1 */
static Layout        s_L;
static Sint16        s_rest[16];        /* each axis's first reading: the pedals' rest */
static int           s_rest_known;
static Uint64        s_last_update, s_last_scan;

/* Every other joystick that isn't a pad: USB pedals, shifters, handbrakes. Read only where a binding names one. */
#define MAXDEV 8
typedef struct { SDL_Joystick *j; SDL_JoystickID id; Uint16 vid, pid; int known, ffb, twin, twins; } Extra;
static Extra         s_ex[MAXDEV];

/* Has it reported yet? Till then every axis reads exactly 0, which for a pedal is half way down. */
static int reported(SDL_Joystick *j)
{
    int a, na = SDL_GetNumJoystickAxes(j);
    for (a = 0; a < na; a++)
        if (SDL_GetJoystickAxis(j, a) != 0) return 1;
    return 0;
}
static DWORD         s_packet;

/* The simulated wheel (AM_WHEEL_SIM): an SDL virtual joystick shaped like a
 * G27, its axes and buttons set from lines appended to a file. */
static SDL_JoystickID s_sim_id;
static SDL_Joystick  *s_sim;
static SDL_JoystickID s_sim2_id;        /* AM_WHEEL_SIM_PEDALS=1: pedals of their own */
static SDL_Joystick  *s_sim2;
static SDL_Joystick  *s_sim0;           /* AM_WHEEL_SIM_TWIN=1: another with the wheel's id, listed first */

/* Force feedback */
static SDL_Haptic   *s_hap;
static Uint32        s_hap_feat;
static int           s_fx_spring = -1, s_fx_damper = -1, s_fx_shake = -1, s_fx_engine = -1, s_fx_const = -1;
static int           s_engine_bad;      /* the wheel has no room for a second shake */
static double        s_spring_k = -1, s_shake = -1, s_engine = -1, s_const = 0, s_damp_k;
static volatile LONG s_rumble;          /* the game's last rumble, 0..65535 */

/* H shifter */
static int           s_gear_want = -2;  /* the shifter's gear: -2 unknown, 0 R, 1 N, 2.. */
static int           s_shift_goal = -1; /* the game gear being shifted to, -1 none */
static int           s_shift_pulses, s_shift_from;
static Uint64        s_shift_until, s_shift_next;
static int           s_shift_dir;       /* +1 up shift held, -1 down shift held, 0 released */

static int is_logitech_wheel(Uint16 vid, Uint16 pid, int *fam, const char **model)
{
    size_t i;
    if (vid != 0x046D) return 0;
    for (i = 0; i < sizeof k_logitech / sizeof k_logitech[0]; i++)
        if (k_logitech[i].pid == pid) {
            if (fam) *fam = k_logitech[i].fam;
            if (model) *model = k_logitech[i].model;
            return 1;
        }
    return 0;
}

static int name_has(const char *name, const char *part)
{
    size_t n = strlen(part), i;
    if (!name || !n) return 0;
    for (; *name; name++) {
        for (i = 0; i < n; i++)
            if (!name[i] || tolower((unsigned char)name[i]) != tolower((unsigned char)part[i]))
                break;
        if (i == n) return 1;
    }
    return 0;
}

/* How sure we are that a joystick is the wheel: 0 not one, 1 by its name, 2 known, 3 the one picked. */
static int is_wheel(SDL_JoystickID id)
{
    const char *name = SDL_GetJoystickNameForID(id);
    Uint16 vid = SDL_GetJoystickVendorForID(id), pid = SDL_GetJoystickProductForID(id);
    if (!s_cfg.enabled) return 0;
    if ((s_cfg.dev_vid || s_cfg.dev_pid) && vid == s_cfg.dev_vid && pid == s_cfg.dev_pid) return 3;
    if (s_cfg.name[0]) return name_has(name, s_cfg.name) ? 2 : 0;
    if (is_logitech_wheel(vid, pid, NULL, NULL)) return 2;
    if (name_has(name, "pedal") || name_has(name, "shifter") || name_has(name, "handbrake")) return 0;
    if (SDL_GetJoystickTypeForID(id) == SDL_JOYSTICK_TYPE_WHEEL) return 2;
    return name_has(name, "wheel") || name_has(name, "racing");
}

/* Called by the SDL3 pad layer for each joystick it sees. */
static int skip_hook(unsigned int id)
{
    return is_wheel((SDL_JoystickID)id) != 0;
}

/* Does it take force feedback? The simulated wheel stands for one that does, its
 * twin with AM_WHEEL_SIM_TWIN=2 for one that only says so. */
static int has_ffb(SDL_Joystick *j)
{
    SDL_JoystickID id = j ? SDL_GetJoystickID(j) : 0;
    int i;
    for (i = 0; i < s_ndead; i++)
        if (s_dead[i] == id) return 0;
    return j && (j == s_sim || (j == s_sim0 && env_num("AM_WHEEL_SIM_TWIN", 0) == 2) || SDL_IsJoystickHaptic(j));
}

#ifdef AM_WHEEL_DEBUG
static Uint32 s_feat_all;               /* what the device has; s_hap_feat: what is used (F8) */
#endif

static void ffb_close_locked(void)
{
    if (s_hap) SDL_CloseHaptic(s_hap);
    s_hap = NULL;
    s_hap_feat = 0;
    s_fx_spring = s_fx_damper = s_fx_shake = s_fx_engine = s_fx_const = -1;
    s_spring_k = s_shake = s_engine = -1;
    s_engine_bad = 0;
}

static void ffb_open_locked(void)
{
    static const struct { Uint32 bit; const char *name; } feats[] = {
        { SDL_HAPTIC_CONSTANT, "constant" }, { SDL_HAPTIC_SINE, "sine" },
        { SDL_HAPTIC_SPRING, "spring" }, { SDL_HAPTIC_DAMPER, "damper" },
        { SDL_HAPTIC_GAIN, "gain" }, { SDL_HAPTIC_AUTOCENTER, "autocenter" } };
    char list[128] = "";
    size_t i;

    if (!s_cfg.ffb || !has_ffb(s_joy)) {
        fprintf(stderr, "  [WHEEL] force feedback: %s\n",
                !s_cfg.ffb ? "off (AM_WHEEL_FFB=0)" : "none on this device");
        return;
    }
    if (!(s_hap = SDL_OpenHapticFromJoystick(s_joy))) {
        /* scan_locked then looks for another device with the same id */
        fprintf(stderr, "  [WHEEL] force feedback: this device says it has it, but it could not be opened (%s)\n", SDL_GetError());
        s_joy_ffb = 0;
        if (s_ndead < (int)(sizeof s_dead / sizeof s_dead[0])) s_dead[s_ndead++] = s_joy_id;
        return;
    }
    s_hap_feat = SDL_GetHapticFeatures(s_hap);
#ifdef AM_WHEEL_DEBUG
    s_feat_all = s_hap_feat;
    fprintf(stderr, "  [WHEELDIAG] force feedback OPEN: features 0x%08X, %d axes, room for %d effects\n", (unsigned)s_hap_feat,
            SDL_GetNumHapticAxes(s_hap), SDL_GetMaxHapticEffects(s_hap));
#endif
    for (i = 0; i < sizeof feats / sizeof feats[0]; i++)
        if (s_hap_feat & feats[i].bit) {
            strcat(list, " ");
            strcat(list, feats[i].name);
        }
    if ((s_hap_feat & SDL_HAPTIC_GAIN) && !SDL_SetHapticGain(s_hap, s_cfg.ffb))
        fprintf(stderr, "  [WHEEL] force feedback strength not set: %s\n", SDL_GetError());
    if (s_hap_feat & SDL_HAPTIC_AUTOCENTER) SDL_SetHapticAutocenter(s_hap, 0);   /* the spring below instead */
    fprintf(stderr, "  [WHEEL] force feedback:%s (strength %d%%)\n", list, s_cfg.ffb);
}

static void close_locked(void)
{
    ffb_close_locked();
    if (s_joy && s_joy != s_sim) SDL_CloseJoystick(s_joy);
    s_joy = NULL;
    s_joy_id = 0;
    s_rest_known = 0;
    s_gear_want = -2;
    s_shift_goal = -1;
    s_shift_dir = 0;
}

static void open_locked(SDL_JoystickID id)
{
    int fam = FAM_GENERIC, i;
    const char *model = NULL, *name;
    Uint16 vid = SDL_GetJoystickVendorForID(id), pid = SDL_GetJoystickProductForID(id);

    s_joy = id == s_sim_id && s_sim ? s_sim : SDL_OpenJoystick(id);
    if (!s_joy) return;
    s_joy_id = id;
    s_joy_ffb = has_ffb(s_joy);
    s_twin = 1;                                             /* scan_locked numbers them */
    name = SDL_GetJoystickName(s_joy);
    is_logitech_wheel(vid, pid, &fam, &model);
    s_vid = vid;
    s_pid = pid;
    layout_default(&s_L, fam);
    layout_settings(&s_L);
    binds_load(&s_L);
    fprintf(stderr, "  [WHEEL] wheel: %s (%04X:%04X%s%s) axes %d buttons %d hats %d -> first controller\n",
            name ? name : "?", vid, pid, model ? ", " : "", model ? model : "",
            SDL_GetNumJoystickAxes(s_joy), SDL_GetNumJoystickButtons(s_joy), SDL_GetNumJoystickHats(s_joy));
    fprintf(stderr, "  [WHEEL] wheel %.0f deg, full lock at %.0f deg;", s_cfg.lock, s_cfg.range);
    for (i = 0; i < AM_WB_COUNT * SLOTS; i++) {
        const Bind *b = &s_bind[i / SLOTS][i % SLOTS];
        char t[48];
        if (!b->kind) continue;
        bind_str(b, t, sizeof t);
        fprintf(stderr, " %s=%s;", k_wb[i / SLOTS].ini, t);
    }
    fprintf(stderr, "\n");
    if (s_joy == s_sim)
        fprintf(stderr, "  [WHEEL] force feedback: simulated wheel, computed only (AM_WHEEL_LOG)\n");
    else
        ffb_open_locked();
    fflush(stderr);
}

/* ids[i]'s place among the devices with its VID:PID, from 1; *of: how many there are. */
static int twin_of(const SDL_JoystickID *ids, int n, int i, int *of)
{
    Uint16 vid = SDL_GetJoystickVendorForID(ids[i]), pid = SDL_GetJoystickProductForID(ids[i]);
    int k, at = 0;
    *of = 0;
    for (k = 0; k < n; k++)
        if (SDL_GetJoystickVendorForID(ids[k]) == vid && SDL_GetJoystickProductForID(ids[k]) == pid) {
            ++*of;
            if (k == i) at = *of;
        }
    return at;
}

static void ui_learn_stop(void);

static void scan_locked(void)
{
    SDL_JoystickID *ids;
    int n = 0, i, swapped = 0;
    if (s_joy && s_joy != s_sim && !SDL_JoystickConnected(s_joy)) {
        fprintf(stderr, "  [WHEEL] wheel disconnected\n");
        close_locked();
    }
    for (i = 0; i < MAXDEV; i++)
        if (s_ex[i].j && !SDL_JoystickConnected(s_ex[i].j)) {
            fprintf(stderr, "  [WHEEL] %04X:%04X disconnected\n", s_ex[i].vid, s_ex[i].pid);
            SDL_CloseJoystick(s_ex[i].j);
            memset(&s_ex[i], 0, sizeof s_ex[i]);
        }
    ids = SDL_GetJoysticks(&n);
    if (!s_joy) {
        int best = -1, sure = 0;
        for (i = 0; ids && i < n; i++) {
            int w = is_wheel(ids[i]);
            if (w > sure) { sure = w; best = i; }
        }
        if (best >= 0) open_locked(ids[best]);
    }
again:
    for (i = 0; ids && i < n; i++) {
        int k, slot = -1, have = s_joy && ids[i] == s_joy_id, of, at = twin_of(ids, n, i, &of);
        const char *nm;
        if (have) s_twin = at;
        for (k = 0; k < MAXDEV; k++) {
            if (s_ex[k].j && s_ex[k].id == ids[i]) {
                if (have) { SDL_CloseJoystick(s_ex[k].j); memset(&s_ex[k], 0, sizeof s_ex[k]); }   /* the wheel now */
                else { s_ex[k].twin = at; s_ex[k].twins = of; }
                have = 1;
            }
            if (!s_ex[k].j && slot < 0) slot = k;
        }
        if (have || slot < 0 || SDL_IsGamepad(ids[i])) continue;
        if (!(s_ex[slot].j = SDL_OpenJoystick(ids[i]))) continue;
        s_ex[slot].id = ids[i];
        s_ex[slot].vid = SDL_GetJoystickVendorForID(ids[i]);
        s_ex[slot].pid = SDL_GetJoystickProductForID(ids[i]);
        s_ex[slot].known = 0;
        s_ex[slot].ffb = has_ffb(s_ex[slot].j);
        s_ex[slot].twin = at;
        s_ex[slot].twins = of;
        nm = SDL_GetJoystickName(s_ex[slot].j);
        fprintf(stderr, "  [WHEEL] also connected: %s (%04X:%04X) axes %d buttons %d hats %d%s\n", nm ? nm : "?",
                s_ex[slot].vid, s_ex[slot].pid, SDL_GetNumJoystickAxes(s_ex[slot].j),
                SDL_GetNumJoystickButtons(s_ex[slot].j), SDL_GetNumJoystickHats(s_ex[slot].j),
                s_ex[slot].ffb ? ", takes force feedback" : "");
    }
    /* The wheel takes no force feedback, but another device with its id does: that one is the wheel. */
    for (i = 0; s_joy && !s_joy_ffb && !swapped && i < MAXDEV; i++)
        if (s_ex[i].j && s_ex[i].ffb && s_ex[i].vid == s_vid && s_ex[i].pid == s_pid) {
            SDL_JoystickID id = s_ex[i].id;
            fprintf(stderr, "  [WHEEL] %04X:%04X is there more than once: the one with force feedback is the wheel\n", s_vid, s_pid);
            ui_learn_stop();
            close_locked();
            open_locked(id);
            swapped = 1;                                    /* it leaves s_ex, and the other one goes there */
            goto again;
        }
    SDL_free(ids);
}

/* ---- the simulated wheel --------------------------------------------- */

/* AM_WHEEL_SIM=<file>: lines appended to the file move a virtual G27:
 *   steer <-1..1>   gas|brake|clutch <0..1>   btn <n> <0|1>   hat <0..15>
 *   axis <n> <-1..1>   paxis, pbtn: the same on AM_WHEEL_SIM_PEDALS' device;
 *                      taxis, tbtn: on AM_WHEEL_SIM_TWIN's
 *   gear <1-6|r|n>  (the H shifter: that gear's button down, the others up)
 * The pedals rest at +32767 and press towards -32768, as a G27's do. */
static void sim_start_locked(void)
{
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_WHEEL;
    d.vendor_id = 0x046D;
    d.product_id = 0xC29B;
    d.naxes = 4;
    d.nbuttons = 24;
    d.nhats = 1;
    d.name = "Simulated G27 (AM_WHEEL_SIM)";
    {   /* AM_WHEEL_SIM_ID=VID:PID: one with no built-in layout, that isn't even called a wheel */
        const char *e = getenv("AM_WHEEL_SIM_ID");
        unsigned v, p;
        if (e && sscanf(e, "%x:%x", &v, &p) == 2) {
            d.vendor_id = (Uint16)v;
            d.product_id = (Uint16)p;
            d.type = SDL_JOYSTICK_TYPE_UNKNOWN;
            d.name = "Simulated base (AM_WHEEL_SIM)";
        }
    }
    if (env_num("AM_WHEEL_SIM_TWIN", 0)) {      /* a Fanatec's two devices: the first takes no force feedback */
        SDL_VirtualJoystickDesc t = d;
        SDL_JoystickID id;
        t.naxes = 12;
        t.nbuttons = 63;
        t.nhats = 4;
        id = SDL_AttachVirtualJoystick(&t);
        s_sim0 = id ? SDL_OpenJoystick(id) : NULL;
    }
    s_sim_id = SDL_AttachVirtualJoystick(&d);
    if (!s_sim_id || !(s_sim = SDL_OpenJoystick(s_sim_id))) {
        fprintf(stderr, "  [WHEEL] simulated wheel failed: %s\n", SDL_GetError());
        s_sim_id = 0;
        return;
    }
    /* AM_WHEEL_SIM_SILENT=1 leaves every axis at 0 until the file moves one,
     * as a G29 reads before its first report. */
    SDL_SetJoystickVirtualAxis(s_sim, 0, 0);
    if (!env_num("AM_WHEEL_SIM_SILENT", 0)) {
        SDL_SetJoystickVirtualAxis(s_sim, 1, 32767);
        SDL_SetJoystickVirtualAxis(s_sim, 2, 32767);
        SDL_SetJoystickVirtualAxis(s_sim, 3, 32767);
    }
    if (env_num("AM_WHEEL_SIM_PEDALS", 0)) {
        int a;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_UNKNOWN;
        d.vendor_id = 0x1234;
        d.product_id = 0x0001;
        d.naxes = 3;
        d.nbuttons = 8;
        d.name = "Simulated USB pedals";
        s_sim2_id = SDL_AttachVirtualJoystick(&d);
        s_sim2 = s_sim2_id ? SDL_OpenJoystick(s_sim2_id) : NULL;
        for (a = 0; s_sim2 && a < 3; a++) SDL_SetJoystickVirtualAxis(s_sim2, a, -32768);
    }
    fprintf(stderr, "  [WHEEL] simulated wheel from %s\n", s_cfg.sim);
}

static Sint16 sim_pedal(double f)
{
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    return (Sint16)(32767 - f * 65535);
}

static void sim_line(const char *l)
{
    char w[16];
    double v = 0;
    int n = 0, b = 0;
    if (sscanf(l, "%15s", w) != 1) return;
    if (!strcmp(w, "steer") && sscanf(l, "%*s %lf", &v) == 1) {
        if (v < -1) v = -1;
        if (v > 1) v = 1;
        SDL_SetJoystickVirtualAxis(s_sim, 0, (Sint16)(v * 32767));
    } else if (!strcmp(w, "clutch") && sscanf(l, "%*s %lf", &v) == 1) {
        SDL_SetJoystickVirtualAxis(s_sim, 3, sim_pedal(v));
    } else if (!strcmp(w, "gas") && sscanf(l, "%*s %lf", &v) == 1) {
        SDL_SetJoystickVirtualAxis(s_sim, 1, sim_pedal(v));
    } else if (!strcmp(w, "brake") && sscanf(l, "%*s %lf", &v) == 1) {
        SDL_SetJoystickVirtualAxis(s_sim, 2, sim_pedal(v));
    } else if (!strcmp(w, "axis") && sscanf(l, "%*s %d %lf", &n, &v) == 2) {              /* raw, -1..1 */
        SDL_SetJoystickVirtualAxis(s_sim, n, (Sint16)(v * 32767));
    } else if (!strcmp(w, "paxis") && s_sim2 && sscanf(l, "%*s %d %lf", &n, &v) == 2) {   /* the USB pedals */
        SDL_SetJoystickVirtualAxis(s_sim2, n, (Sint16)(v * 32767));
    } else if (!strcmp(w, "pbtn") && s_sim2 && sscanf(l, "%*s %d %d", &n, &b) == 2) {
        SDL_SetJoystickVirtualButton(s_sim2, n, b != 0);
    } else if (!strcmp(w, "taxis") && s_sim0 && sscanf(l, "%*s %d %lf", &n, &v) == 2) {   /* the wheel's twin */
        SDL_SetJoystickVirtualAxis(s_sim0, n, (Sint16)(v * 32767));
    } else if (!strcmp(w, "tbtn") && s_sim0 && sscanf(l, "%*s %d %d", &n, &b) == 2) {
        SDL_SetJoystickVirtualButton(s_sim0, n, b != 0);
    } else if (!strcmp(w, "btn") && sscanf(l, "%*s %d %d", &n, &b) == 2) {
        SDL_SetJoystickVirtualButton(s_sim, n, b != 0);
    } else if (!strcmp(w, "hat") && sscanf(l, "%*s %d", &n) == 1) {
        SDL_SetJoystickVirtualHat(s_sim, 0, (Uint8)n);
    } else if (!strcmp(w, "gear")) {
        char g = 0;
        int i, pick = -1;
        sscanf(l, "%*s %c", &g);
        if (g >= '1' && g <= '6') pick = g - '1';
        else if (g == 'r' || g == 'R') pick = 6;
        for (i = 0; i < 7; i++)
            if (s_L.gear_btn[i] >= 0)
                SDL_SetJoystickVirtualButton(s_sim, s_L.gear_btn[i], i == pick);
    }
    fprintf(stderr, "  [WHEEL] sim: %s\n", l);
}

static void sim_poll_locked(void)
{
    static long consumed;
    static char line[128];
    static size_t nl;
    static Uint64 last;
    Uint64 now = SDL_GetTicks();
    FILE *f;
    int c;
    if (!s_sim || now - last < 30) return;
    last = now;
    if (!(f = fopen(s_cfg.sim, "rb"))) return;
    if (fseek(f, consumed, SEEK_SET) == 0)
        while ((c = fgetc(f)) != EOF) {
            consumed++;
            if (c == '\n' || c == '\r') {
                if (nl) { line[nl] = 0; sim_line(line); nl = 0; }
            } else if (nl < sizeof line - 1)
                line[nl++] = (char)c;
        }
    fclose(f);
}

/* ---- reading the wheel ----------------------------------------------- */

static int game_gear(void)
{
    int g = MEM8(GAME_GEAR_VA);
    return g <= 8 ? g : -1;
}

static double game_speed_kmh(void)
{
    float v = MEMF(GAME_SPEED_VA);
    return isfinite(v) && v > -60.0f && v < 150.0f ? (double)fabsf(v) * 3.6 : -1.0;   /* negative in reverse */
}

/* The device a binding is on; NULL when it isn't connected. */
static SDL_Joystick *bind_dev(const Bind *b, int *known)
{
    int i, own = b->vid == s_vid && b->pid == s_pid, twin = b->twin, pass;
    if (!b->vid && !b->pid) { *known = s_rest_known; return s_joy; }
    /* No number, from 1.1.3 or older: there the first in the list was the wheel, so with its id this is the second. */
    if (!twin) twin = own ? 2 : 1;
    for (pass = 0; pass < 2; pass++) {                      /* that one, else any with the id */
        if (s_joy && own && (pass || s_twin == twin)) { *known = s_rest_known; return s_joy; }
        for (i = 0; i < MAXDEV; i++)
            if (s_ex[i].j && s_ex[i].vid == b->vid && s_ex[i].pid == b->pid && (pass || s_ex[i].twin == twin)) {
                if (!s_ex[i].known) s_ex[i].known = reported(s_ex[i].j);
                *known = s_ex[i].known;
                return s_ex[i].j;
            }
    }
    return NULL;
}

/* A binding now, 0 up to 1 pressed. An axis assigned in the menu knows its
 * rest and its full travel. One of the built-in layouts runs either way: the
 * first reading after the wheel's first report is taken as the pedal at rest,
 * and up till then it reads 0. */
static double bind_value(const Bind *b)
{
    int known = 0;
    SDL_Joystick *j = b->kind ? bind_dev(b, &known) : NULL;
    double v, p;
    if (!j) return 0;
    if (b->kind == K_BUTTON) return b->n < SDL_GetNumJoystickButtons(j) && SDL_GetJoystickButton(j, b->n);
    if (b->kind == K_HAT) return b->n < SDL_GetNumJoystickHats(j) && (SDL_GetJoystickHat(j, b->n) & b->hat);
    if (!known || b->n >= SDL_GetNumJoystickAxes(j)) return 0;
    v = SDL_GetJoystickAxis(j, b->n);
    if (b->rest != b->full) p = (v / 327.67 - b->rest) / (b->full - b->rest);
    else if (j != s_joy || b->n >= 16) p = (v + 32768.0) / 65535.0;
    else if (s_rest[b->n] > 16000)  p = (s_rest[b->n] - v) / (s_rest[b->n] + 32768.0);
    else if (s_rest[b->n] < -16000) p = (v - s_rest[b->n]) / (32767.0 - s_rest[b->n]);
    else                            p = v / 32767.0;
    return p < 0 ? 0 : p > 1 ? 1 : p;
}

/* The most pressed of an action's bindings. */
static double act_value(int w)
{
    double m = 0;
    int i;
    for (i = 0; i < SLOTS; i++) {
        double v = bind_value(&s_bind[w][i]);
        if (v > m) m = v;
    }
    return m;
}

static int act_down(int w) { return act_value(w) > 0.5; }

static int steer_reversed(void) { return s_bind[AM_WB_STEER][0].rest > s_bind[AM_WB_STEER][0].full; }

/* The steering axis, -1..1, right +. */
static double steer_axis(void)
{
    const Bind *b = &s_bind[AM_WB_STEER][0];
    int known = 0;
    SDL_Joystick *j = b->kind == K_AXIS ? bind_dev(b, &known) : NULL;
    double v = j && b->n < SDL_GetNumJoystickAxes(j) ? SDL_GetJoystickAxis(j, b->n) / 32767.0 : 0;
    return steer_reversed() ? -v : v;
}

static double pedal(int w)
{
    double dz = s_cfg.pedal_dz / 100.0, p = (act_value(w) - dz) / (1.0 - 2.0 * dz);
    return p < 0 ? 0 : p > 1 ? 1 : p;
}

/* The steering, -1..1: full lock at AM_WHEEL_RANGE/2 either way, less the
 * centre dead zone (AM_WHEEL_DEADZONE), bent by AM_WHEEL_CURVE: above 100 the
 * middle of the wheel steers less and full lock stays full lock. */
static double steer_now(void)
{
    double half = s_cfg.range / s_cfg.lock, dz = s_cfg.deadzone / 100.0;
    double steer = steer_axis() / half, m = fabs(steer);
    m = m <= dz ? 0 : (m - dz) / (1 - dz);
    if (m > 1) m = 1;
    if (s_cfg.curve > 100) m = pow(m, s_cfg.curve / 100.0);
    return steer < 0 ? -m : m;
}

/* The H shifter's gear, as the game counts: 0 R, 1 N, 2 first ... -1 none set up. */
static int shifter_gear(void)
{
    int i, any = 0;
    for (i = 0; i < 7; i++) {
        if (!s_bind[AM_WB_GEAR1 + i][0].kind) continue;
        any = 1;
        if (act_down(AM_WB_GEAR1 + i)) return i == 6 ? GEAR_R : i + 2;
    }
    return any ? GEAR_N : -1;
}

/* Turn a new shifter position into up/down shift presses: one press (70 ms
 * held, 90 ms released) at a time, checked against the game's gear; it gives
 * up after a press that changed nothing (an automatic, a menu, a gear the
 * game refuses) or after 8 presses. Neutral is left alone. */
static void shifter_locked(Uint64 now, double clutch)
{
    int want = shifter_gear(), cur;
    if (want < 0) return;
    if (want != s_gear_want) {
        s_gear_want = want;
        if (want != GEAR_N && (!s_cfg.clutch_shift || clutch > 0.5)) {
            s_shift_goal = want;
            s_shift_pulses = 0;
            s_shift_from = -1;
            s_shift_next = now;
            if (s_cfg.log) fprintf(stderr, "  [WHEEL] shifter to %d (game gear %d)\n", want, game_gear());
        }
    }
    if (s_shift_dir && now >= s_shift_until) {        /* release */
        s_shift_dir = 0;
        s_shift_next = now + 90;
    }
    if (s_shift_goal < 0 || s_shift_dir || now < s_shift_next) return;
    cur = game_gear();
    /* The game takes a few hundred ms to change gear after the press: wait
     * for it (up to 800 ms) before the next press or giving up. */
    if (s_shift_pulses > 0 && cur == s_shift_from && cur != s_shift_goal && now < s_shift_until + 800)
        return;
    if (cur < 0 || cur == s_shift_goal || s_shift_pulses >= 8 ||
        (s_shift_pulses > 0 && cur == s_shift_from)) {
        if (s_cfg.log)
            fprintf(stderr, "  [WHEEL] shift %s: game gear %d, wanted %d, %d presses\n",
                    cur == s_shift_goal ? "done" : "given up", cur, s_shift_goal, s_shift_pulses);
        s_shift_goal = -1;
        return;
    }
    s_shift_from = cur;
    s_shift_dir = cur < s_shift_goal ? 1 : -1;
    s_shift_until = now + 70;
    s_shift_pulses++;
}

static void press(XBOX_INPUT_STATE *st, int m, BYTE amount)
{
    XBOX_GAMEPAD *g = &st->Gamepad;
    if (m == M_UPSHIFT || m == M_DOWNSHIFT) {     /* the game's shift buttons for its controller type */
        int up = m == M_UPSHIFT;
        m = s_cfg.type_c ? (up ? M_B : M_A) : (up ? M_RT : M_LT);
        amount = 255;
    }
    switch (m) {
    case M_A:      if (g->bAnalogButtons[XBOX_BUTTON_A] < amount) g->bAnalogButtons[XBOX_BUTTON_A] = amount; break;
    case M_B:      g->bAnalogButtons[XBOX_BUTTON_B] = 255; break;
    case M_X:      if (g->bAnalogButtons[XBOX_BUTTON_X] < amount) g->bAnalogButtons[XBOX_BUTTON_X] = amount; break;
    case M_Y:      g->bAnalogButtons[XBOX_BUTTON_Y] = 255; break;
    case M_BLACK:  g->bAnalogButtons[XBOX_BUTTON_BLACK] = 255; break;
    case M_WHITE:  g->bAnalogButtons[XBOX_BUTTON_WHITE] = 255; break;
    case M_LT:     if (g->bAnalogButtons[XBOX_BUTTON_LTRIGGER] < amount) g->bAnalogButtons[XBOX_BUTTON_LTRIGGER] = amount; break;
    case M_RT:     if (g->bAnalogButtons[XBOX_BUTTON_RTRIGGER] < amount) g->bAnalogButtons[XBOX_BUTTON_RTRIGGER] = amount; break;
    case M_START:  g->wButtons |= XBOX_GAMEPAD_START; break;
    case M_BACK:   g->wButtons |= XBOX_GAMEPAD_BACK; break;
    case M_UP:     g->wButtons |= XBOX_GAMEPAD_DPAD_UP; break;
    case M_DOWN:   g->wButtons |= XBOX_GAMEPAD_DPAD_DOWN; break;
    case M_LEFT:   g->wButtons |= XBOX_GAMEPAD_DPAD_LEFT; break;
    case M_RIGHT:  g->wButtons |= XBOX_GAMEPAD_DPAD_RIGHT; break;
    }
}

static double s_last_steer, s_last_gas, s_last_brake, s_last_clutch;
static Uint8  s_btn_seen[MAXBTN];   /* AM_WHEEL_LOG: buttons down when last logged */
static Uint8  s_hat_seen;

/* The game reads its accelerator and brake as on or off: a third of the
 * way down drives like the floor. With AM_WHEEL_PULSE=1 a pedal part-way
 * down is on for that share of AM_WHEEL_PULSE_MS steps (sigma-delta, so the
 * on steps are spread out). The game smooths its throttle: pulsing every
 * frame (17 ms) drove like full throttle, 50 ms was a little softer, and
 * 100 ms at half pedal gave about two thirds of full acceleration (Suzuka,
 * Viper, 1st gear). Each step is decided once, however often it's polled. */
static BYTE pulse_amount(int i, double v, Uint64 now_ns)
{
    static Uint64 slot[2];
    static double acc[2];
    static int on[2];
    Uint64 s;
    if (!s_cfg.pulse) return (BYTE)(v * 255 + 0.5);
    if (v <= 0.0) { acc[i] = 0; return 0; }
    if (v >= 0.97) return 255;
    s = now_ns / ((Uint64)s_cfg.pulse_ms * 1000000u);
    if (s != slot[i]) {
        slot[i] = s;
        acc[i] += v;
        on[i] = acc[i] >= 1.0;
        if (on[i]) acc[i] -= 1.0;
    }
    return on[i] ? 255 : 0;
}

/* Fresh readings, and wheels plugged in or out. The game's pad reads do this,
 * and the F1 menu, under which the game stands still. */
static void refresh_locked(void)
{
    Uint64 now = SDL_GetTicks();
    if (s_started <= 0) return;
    sim_poll_locked();
    if (now != s_last_update) {
        SDL_UpdateJoysticks();
        s_last_update = now;
    }
    if (now - s_last_scan >= 500 || !s_last_scan) {
        scan_locked();
        s_last_scan = now;
    }
    /* Until the wheel's first report every axis reads exactly 0 (a G29
     * takes a moment after opening): taking that as the pedals' rest
     * turns them upside down, so wait for a reading that isn't all 0. */
    if (s_joy && !s_rest_known && reported(s_joy)) {
        int a, na = SDL_GetNumJoystickAxes(s_joy);
        s_rest_known = 1;
        fprintf(stderr, "  [WHEEL] pedals at rest:");
        for (a = 0; a < na && a < 16; a++) {
            s_rest[a] = SDL_GetJoystickAxis(s_joy, a);
            fprintf(stderr, " %d:%+.2f", a, s_rest[a] / 32767.0);
        }
        fprintf(stderr, "\n");
    }
}

static volatile LONG s_race_at;         /* when the player last drove */

void am_wheel_racing(void) { InterlockedExchange(&s_race_at, (LONG)(SDL_GetTicks() | 1)); }

/* Both the emergency brake and "back" are B on the pad. One is for the road, the
 * other for menus; without a button for "back" the emergency brake is that too. */
static int b_wanted(int w, Uint64 now)
{
    LONG at = InterlockedCompareExchange(&s_race_at, 0, 0);
    int race = at && (Sint32)((Uint32)now - (Uint32)at) < 250;
    if (w == AM_WB_BACK) return !race;
    return w != AM_WB_EBRAKE || race || !s_bind[AM_WB_BACK][0].kind;
}

static int input_hook(DWORD port, XBOX_INPUT_STATE *st)
{
    Uint64 now;
    int b, n, r = 0;
    if (port != 0) return 0;
    AcquireSRWLockExclusive(&s_lock);
    now = SDL_GetTicks();
    refresh_locked();
    if (s_joy) {
        XBOX_GAMEPAD *g = &st->Gamepad;
        double steer, gas, brake, clutch;
        Uint8 hat;
        steer = steer_now();
        s_last_steer = steer;                     /* what the game steers, for the log */
        {
            double m = fabs(steer);
            /* The game drops the inner 24% of the stick and scales the rest
             * back to full: x = (LX + 0.5) / 32767.5, steering
             * (|x| - 0.24) / 0.76 (sub_000F98D0). Sending 0.24 + 0.76 m
             * gives the game exactly m, so the wheel has no dead zone of
             * its own beyond AM_WHEEL_DEADZONE. */
            if (m > 0 && s_cfg.game_dz > 0) m = s_cfg.game_dz + (1 - s_cfg.game_dz) * m;
            steer = steer < 0 ? -m : m;
        }
        gas = pedal(AM_WB_GAS);
        brake = pedal(AM_WB_BRAKE);
        clutch = pedal(AM_WB_CLUTCH);
        s_last_gas = gas; s_last_brake = brake; s_last_clutch = clutch;
        if (fabs(steer) * 32767 > abs(g->sThumbLX))
            g->sThumbLX = (SHORT)(steer * 32767);
        press(st, s_cfg.type_c ? M_RT : M_A, pulse_amount(0, gas, SDL_GetTicksNS()));
        press(st, s_cfg.type_c ? M_LT : M_X, pulse_amount(1, brake, SDL_GetTicksNS()));
        n = SDL_GetNumJoystickButtons(s_joy);
        for (b = 0; s_cfg.log && b < n && b < MAXBTN; b++) {
            int i, down = SDL_GetJoystickButton(s_joy, b);
            if (down == s_btn_seen[b]) continue;
            /* For mapping a wheel: every button's number as it changes. */
            fprintf(stderr, "  [WHEEL] button %d %s", b, down ? "down" : "up");
            for (i = 0; i < AM_WB_COUNT * SLOTS; i++) {
                const Bind *q = &s_bind[i / SLOTS][i % SLOTS];
                if (q->kind == K_BUTTON && q->n == b && !q->vid && !q->pid) fprintf(stderr, " (%s)", k_wb[i / SLOTS].ini);
            }
            fprintf(stderr, "\n");
            s_btn_seen[b] = (Uint8)down;
        }
        hat = SDL_GetNumJoystickHats(s_joy) > 0 ? SDL_GetJoystickHat(s_joy, 0) : 0;
        if (s_cfg.log && hat != s_hat_seen) {
            fprintf(stderr, "  [WHEEL] hat %d\n", hat);
            s_hat_seen = hat;
        }
        for (b = 0; b < AM_WB_COUNT; b++)
            if (k_wb[b].m && act_down(b) && b_wanted(b, now)) press(st, k_wb[b].m, 255);
        shifter_locked(now, clutch);
        if (s_shift_dir) press(st, s_shift_dir > 0 ? M_UPSHIFT : M_DOWNSHIFT, 255);
        st->dwPacketNumber = ++s_packet;    /* the USB report is rebuilt each poll anyway */
        r = 1;
    }
    ReleaseSRWLockExclusive(&s_lock);
    return r;
}

static void rumble_hook(DWORD port, WORD l, WORD r)
{
    if (port == 0)
        InterlockedExchange(&s_rumble, l > r ? l : r);
}

/* ---- force feedback, once a frame -------------------------------------- */

static int fx_new(SDL_HapticEffect *e)
{
    int id = SDL_CreateHapticEffect(s_hap, e);
    if (id >= 0 && !SDL_RunHapticEffect(s_hap, id, 1)) {
        SDL_DestroyHapticEffect(s_hap, id);
        id = -1;
    }
    if (id < 0) fprintf(stderr, "  [WHEEL] force feedback effect %u failed: %s\n", e->type, SDL_GetError());
    return id;
}

static unsigned long s_up_ok, s_up_bad;
static char s_up_err[160];

static void fx_update(int id, SDL_HapticEffect *e)
{
    if (SDL_UpdateHapticEffect(s_hap, id, e)) { s_up_ok++; return; }
    snprintf(s_up_err, sizeof s_up_err, "%s", SDL_GetError());
    if (s_up_bad++ < 3) fprintf(stderr, "  [WHEEL] force feedback effect %u not updated: %s\n", e->type, s_up_err);
}

static void condition(SDL_HapticEffect *e, Uint16 type, double k)
{
    Sint16 c = (Sint16)(k * 32767);
    memset(e, 0, sizeof *e);
    e->condition.type = type;
    e->condition.direction.type = SDL_HAPTIC_STEERING_AXIS;
    e->condition.length = SDL_HAPTIC_INFINITY;
    e->condition.right_sat[0] = e->condition.left_sat[0] = 0xFFFF;
    e->condition.right_coeff[0] = e->condition.left_coeff[0] = c;
}

/* The PS2 game's forces for a GT Force. Its spring's centre is not the wheel's:
 * past a quarter turn of the lock it moves over to the other side, further the
 * more the wheel is turned, so the push back is at its full strength at once.
 * That strength is half the motor's up to 60 km/h, and grows with speed (to
 * 200 km/h) and with the angle. Shakes are a 70 ms wave in 8 sizes.
 *
 * That jump, and a centre that moves once a frame, went unnoticed on a GT Force;
 * a direct drive wheel gives every step to the hands. So (s_smooth) the centre
 * moves over gradually, to where the PS2 has it from SMOOTH_TO on, and a thread
 * of its own sends it 250 times a second while a race runs. */
#define SMOOTH_FROM 0.05
#define SMOOTH_TO   0.60
static volatile LONG s_ps2_kmh, s_ps2_shake = -1, s_ps2_knock, s_ps2_revs, s_ps2_rpm, s_ps2_at;

void am_wheel_game_car(unsigned int car) { InterlockedExchange(&s_car_va, (LONG)car); }

void am_wheel_force(float kmh, int shake, int knock, float revs, float rpm)
{
    InterlockedExchange(&s_ps2_kmh, (LONG)(kmh * 10));
    InterlockedExchange(&s_ps2_shake, shake);
    InterlockedExchange(&s_ps2_knock, knock);
    InterlockedExchange(&s_ps2_revs, (LONG)((revs < 0 ? 0 : revs > 1 ? 1 : revs) * 1000));
    InterlockedExchange(&s_ps2_rpm, (LONG)rpm);
    InterlockedExchange(&s_ps2_at, (LONG)(SDL_GetTicks() | 1));
}

/* Is the race running with them? Not in a menu or a pause: the plain spring then. */
static int ps2_forces_on(Uint64 now)
{
    LONG at = InterlockedCompareExchange(&s_ps2_at, 0, 0);
    return at && (Sint32)((Uint32)now - (Uint32)at) < 250;      /* signed: at can be a moment after now */
}

/* pos: the wheel, -1..1 of the steering lock (right +). centre: the spring's, in
 * the same unit; push: its greatest force, 0..1. */
static void ps2_spring(double pos, double kmh, double *centre, double *push)
{
    double a = fabs(pos), v = kmh - 60, f = 0, s;
    if (v < 0) v = 0;
    if (v > 140) v = 140;
    if (s_smooth && a < SMOOTH_TO) {
        if (a > SMOOTH_FROM)
            f = (63 + 64 * (SMOOTH_TO * 127 - 30) / 97) / 127 * (a - SMOOTH_FROM) / (SMOOTH_TO - SMOOTH_FROM);
    } else if (a * 127 >= 30) f = (63 + 64 * (a * 127 - 30) / 97) / 127;
    s = 127 + 80 * f + v / 1.4;
    *push = (s > 255 ? 255 : s) / 255;
    *centre = (pos < 0 ? 200 : -200) * f / 255;
}

#ifdef AM_WHEEL_DEBUG
static int s_t_sign;                    /* F9's finding: a positive constant force turns the wheel 1 right, -1 left, 0 not known */

/* F8's constant forces: the way the F9 test saw this wheel push, and at most half of full. */
static double dbg_const(double f)
{
    if (!(s_feat_all & SDL_HAPTIC_SPRING)) return f;        /* a wheel with no spring: as in the release */
    if (s_t_sign * (steer_reversed() ? -1 : 1) < 0) f = -f;
    return f > 0.5 ? 0.5 : f < -0.5 ? -0.5 : f;
}
#endif

#ifdef AM_WHEEL_DEBUG
static double        s_d_step, s_d_shake, s_d_slow;     /* since the last report: the biggest steps, the slowest round in ms */
static unsigned long s_d_rounds;
static double dbg_force(double pos, double centre, double push, double firm)
{
    double x = (pos - centre) * firm;
    return x > push ? push : x < -push ? -push : x;
}
#endif

/* firm: how much the spring gives for how far the wheel is off its centre, 1 in a race. */
static void ps2_forces_locked(double pos, double centre, double push, double firm)
{
    static double was_c, was_p, was_f;
    double least = s_smooth ? 0.002 : 0.01;
    double half = s_cfg.range / s_cfg.lock;
    SDL_HapticEffect e;
    if (s_hap_feat & SDL_HAPTIC_SPRING) {
        if (s_spring_k == -2 && fabs(centre - was_c) < least && fabs(push - was_p) < least && fabs(firm - was_f) < least) return;
        condition(&e, SDL_HAPTIC_SPRING, firm);
        e.condition.center[0] = (Sint16)((steer_reversed() ? -centre : centre) * half * 32767);
        e.condition.deadband[0] = (Uint16)(5.0 / 255 * half * 65535);
        e.condition.right_sat[0] = e.condition.left_sat[0] = (Uint16)(push * 65535);
        if (s_fx_spring < 0) s_fx_spring = fx_new(&e);
        else fx_update(s_fx_spring, &e);
#ifdef AM_WHEEL_DEBUG
        if (s_spring_k == -2) {         /* how far this one update moved the force, the wheel where it is */
            double d = fabs(dbg_force(pos, centre, push, firm) - dbg_force(pos, was_c, was_p, was_f));
            if (d > s_d_step) s_d_step = d;
        }
#endif
        s_spring_k = -2;                /* the plain spring starts afresh after this one */
        was_c = centre;
        was_p = push;
        was_f = firm;
    } else if (s_hap_feat & SDL_HAPTIC_CONSTANT) {
        double x = (pos - centre) * firm, f = fabs(x) <= 5.0 / 255 ? 0 : fabs(x) > push ? push : fabs(x);
        if ((x > 0) != steer_reversed()) f = -f;
#ifdef AM_WHEEL_DEBUG
        f = dbg_const(f);
#endif
        if (fabs(f - s_const) <= (s_smooth ? 0.004 : 0.02) && s_fx_const >= 0) return;
        memset(&e, 0, sizeof e);
        e.constant.type = SDL_HAPTIC_CONSTANT;
        e.constant.direction.type = SDL_HAPTIC_STEERING_AXIS;
        e.constant.length = SDL_HAPTIC_INFINITY;
        e.constant.level = (Sint16)(f * 32767);
        if (s_fx_const < 0) s_fx_const = fx_new(&e);
        else fx_update(s_fx_const, &e);
        s_const = f;
    }
}

static double s_ps2_turn, s_ps2_c, s_ps2_p;     /* what it last worked out, for the log */

static double s_plain_k = 0.25;                 /* the plain spring's firmness now */
static double s_blend;                          /* 0 the plain spring .. 1 the race's */

/* The shake's strength, towards `to`: a wave that is there at once, or gone at
 * once, is a knock of its own on a strong wheel, so (s_smooth) it takes a moment. */
static void shake_locked(double to, int period)
{
    static Uint64 last;
    static double at;
    Uint64 now = SDL_GetTicksNS();
    SDL_HapticEffect e;
    if (!(s_hap_feat & SDL_HAPTIC_SINE)) return;
    if (!s_smooth) at = to;
    else {
        double dt = (now - last) / 1e6;
        at += (to - at) * (1 - exp(-(dt > 20 ? 20 : dt) / (to > at ? 15 : 30)));
        if (fabs(to - at) < 0.005) at = to;
    }
    last = now;
    if (!(fabs(at - s_shake) > (s_smooth ? 0.01 : 0.02) || (at == to && s_smooth && at != s_shake))) return;
    memset(&e, 0, sizeof e);
    e.periodic.type = SDL_HAPTIC_SINE;
    e.periodic.direction.type = SDL_HAPTIC_STEERING_AXIS;
    e.periodic.length = SDL_HAPTIC_INFINITY;
    e.periodic.period = (Uint16)period;
    e.periodic.magnitude = (Sint16)(at * 32767);
    if (s_fx_shake < 0) s_fx_shake = fx_new(&e);
    else fx_update(s_fx_shake, &e);
#ifdef AM_WHEEL_DEBUG
    if (s_shake >= 0 && fabs(at - s_shake) > s_d_shake) s_d_shake = fabs(at - s_shake);
#endif
    s_shake = at;
}

/* The race's shake, 0..1. */
static double ps2_shake(void)
{
    LONG lv = InterlockedCompareExchange(&s_ps2_shake, 0, 0);
    double v = lv < 0 ? 0 : (lv * 16 + 15) / 255.0 * s_cfg.shake;
    if (s_smooth && InterlockedCompareExchange(&s_ps2_knock, 0, 0)) v = 0;     /* engine_locked has that one */
    return v > 1 ? 1 : v;
}

/* The engine. The PS2 game knocks at the wheel for a frame, 4 to 15 times a second
 * from half the revs on: a buzz on a GT Force, a row of jerks on a strong wheel. So
 * (s_smooth) a shake of its own instead, one wave a turn of the engine (5000 rpm: 83 a
 * second), which grows with the revs. Some wheels start the wave over when it is
 * changed, and a change every few ms is a slow pulse then: so it is changed in steps,
 * a whole ms of the wave or a quarter of its strength, and not more than 5 times a
 * second. Its end never waits. */
#define ENGINE_MOST 0.16
static int s_engine_ms;                 /* the wave playing */
#ifdef AM_WHEEL_DEBUG
static unsigned s_engine_n;
#endif
static void engine_locked(double revs)
{
    static Uint64 last, sent;
    static double at;
    int ms = InterlockedCompareExchange(&s_ps2_rpm, 0, 0);
    Uint64 now = SDL_GetTicksNS();
    double to = revs * ENGINE_MOST * s_cfg.engine, dt = (now - last) / 1e6;
    SDL_HapticEffect e;
    if (!(s_hap_feat & SDL_HAPTIC_SINE) || s_engine_bad) return;
    at += (to - at) * (1 - exp(-(dt > 20 ? 20 : dt) / 80));
    if (fabs(to - at) < 0.001) at = to;
    last = now;
    if (s_fx_engine < 0 && at <= 0) return;
    ms = (int)(60000.0 / (ms < 1500 ? 1500 : ms) + 0.5);
    ms = ms < 6 ? 6 : ms;
    if (to <= 0) {                      /* fades out as it is, in two steps */
        if (s_engine <= 0 || (at > 0.02 * s_cfg.engine && at > s_engine / 2)) return;
        if (at <= 0.02 * s_cfg.engine) at = 0;
        ms = s_engine_ms ? s_engine_ms : ms;
    } else if (s_engine > 0) {
        if (ms == s_engine_ms && fabs(at - s_engine) <= fmax(s_engine * 0.25, 0.016 * s_cfg.engine)) return;
        if (now - sent < 200 * SDL_NS_PER_MS) return;
    } else if (at < 0.004) return;
    memset(&e, 0, sizeof e);
    e.periodic.type = SDL_HAPTIC_SINE;
    e.periodic.direction.type = SDL_HAPTIC_STEERING_AXIS;
    e.periodic.length = SDL_HAPTIC_INFINITY;
    e.periodic.period = (Uint16)ms;
    e.periodic.magnitude = (Sint16)(at * 32767);
    if (s_fx_engine >= 0) fx_update(s_fx_engine, &e);
    else if ((s_fx_engine = fx_new(&e)) < 0) s_engine_bad = 1;
    s_engine = at;
    s_engine_ms = ms;
    sent = now;
#ifdef AM_WHEEL_DEBUG
    s_engine_n++;
#endif
}

/* Is the race's spring at work: in a race, or still giving way to the plain one? */
static int ps2_spring_on(int on)
{
    return on || (s_smooth && s_cfg.ps2_forces && s_blend > 0);
}

/* One round of the race's forces: where the wheel is now, and the force for it.
 * on: 0 once the race stops (a pause, the end); it then gives way over 0.3 s, as
 * it comes in, for the wheel is rarely straight when that happens. */
static void ps2_round_locked(int on)
{
    static Uint64 last;
    Uint64 now = SDL_GetTicksNS();
    double c, p, turn = steer_axis() * s_cfg.lock / s_cfg.range, dt = (now - last) / 1e6;
    turn = turn > 1 ? 1 : turn < -1 ? -1 : turn;
    ps2_spring(turn, InterlockedCompareExchange(&s_ps2_kmh, 0, 0) / 10.0, &c, &p);
    if (s_smooth) {
        if (dt < 100) {     /* evens out a noisy reading; 10 ms, short of what would make the wheel swing */
            double k = 1 - exp(-dt / 10);
            c = s_ps2_c + (c - s_ps2_c) * k;
            p = s_ps2_p + (p - s_ps2_p) * k;
        } else s_blend = 0;
        s_blend += (on ? 1 : -1) * (dt > 20 ? 20 : dt) / 300;
        s_blend = s_blend > 1 ? 1 : s_blend < 0 ? 0 : s_blend;
    } else s_blend = 1;
    last = now;
    s_ps2_turn = turn;
    s_ps2_c = c;
    s_ps2_p = p;
    if (!s_hap) return;
    ps2_forces_locked(turn, c * s_blend, p, s_plain_k + (1 - s_plain_k) * s_blend);
    shake_locked(on ? ps2_shake() : 0, 70);
    engine_locked(on && s_smooth ? InterlockedCompareExchange(&s_ps2_revs, 0, 0) / 1000.0 : 0);
}

static int s_thread;                    /* 0 not started, 1 running, -1 could not: once a frame then */

static int s_test_runs(void);

static int SDLCALL ps2_thread(void *u)
{
    (void)u;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    for (;;) {
        Uint64 t = SDL_GetTicksNS(), took;
        int on, race;
        AcquireSRWLockExclusive(&s_lock);
        race = s_cfg.ps2_forces && ps2_forces_on(SDL_GetTicks());
        on = s_hap && s_smooth && ps2_spring_on(race) && SDL_WasInit(SDL_INIT_JOYSTICK);
        if (on && !s_test_runs()) {
            SDL_UpdateJoysticks();
            ps2_round_locked(race);
        }
        ReleaseSRWLockExclusive(&s_lock);
        took = SDL_GetTicksNS() - t;
#ifdef AM_WHEEL_DEBUG
        if (on) {
            s_d_rounds++;
            if (took / 1e6 > s_d_slow) s_d_slow = took / 1e6;
        }
#endif
        /* A wheel that takes its time over an update gets fewer: the game needs the lock too. */
        if (!on) SDL_Delay(30);
        else SDL_DelayNS(took < 2000000 ? 4000000 - took : took * 2);
    }
    return 0;
}

/* ---- wheel debug build (-DAM_WHEEL_DEBUG=ON) ---------------------------- */
#ifdef AM_WHEEL_DEBUG
/* F9 (the wheel held loosely): short, weak forces one after the other; the log
 * tells how far the wheel turned in each. F8: constant forces in place of the
 * spring effect, for a wheel that ignores springs; only after F9 has shown
 * which way this wheel pushes. */
static int    s_t_step = -1, s_t_fx = -1;
static Uint64 s_t_from;
static double s_t_start, s_t_min, s_t_max, s_t_moved[2];

static int dbg_key(int vk, int *was)
{
    DWORD pid = 0;
    int down = (GetAsyncKeyState(vk) & 0x8000) != 0, hit;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    hit = down && !*was && pid == GetCurrentProcessId();
    *was = down;
    return hit;
}

static void dbg_fx_stop(void)
{
    int *fx[] = { &s_fx_spring, &s_fx_damper, &s_fx_shake, &s_fx_engine, &s_fx_const };
    size_t i;
    for (i = 0; i < 5; i++) {
        if (*fx[i] >= 0) SDL_DestroyHapticEffect(s_hap, *fx[i]);
        *fx[i] = -1;
    }
    s_spring_k = s_shake = s_engine = -1;
    s_const = 0;
}

static const struct { const char *name; Uint32 need; int ms, wave; } k_test[] = {
    { "pause", 0, 500 },
    { "constant force, positive", SDL_HAPTIC_CONSTANT, 600 }, { "pause", 0, 700 },
    { "constant force, negative", SDL_HAPTIC_CONSTANT, 600 }, { "pause", 0, 700 },
    { "shake", SDL_HAPTIC_SINE, 800, 70 }, { "pause", 0, 500 },
    { "spring (turn the wheel by hand now)", SDL_HAPTIC_SPRING, 4000 }, { "pause", 0, 700 },
    { "engine, 33 a second", SDL_HAPTIC_SINE, 2000, 30 }, { "pause", 0, 700 },
    { "engine, 83 a second (5000 rpm)", SDL_HAPTIC_SINE, 2000, 12 }, { "pause", 0, 700 },
    { "engine, 125 a second (7500 rpm)", SDL_HAPTIC_SINE, 2000, 8 }, { "pause", 0, 300 } };
#define TESTS ((int)(sizeof k_test / sizeof k_test[0]))

static void dbg_test_begin(int i, Uint64 now)
{
    SDL_HapticEffect e;
    s_t_step = i;
    s_t_from = now;
    s_t_start = s_t_min = s_t_max = steer_axis();
    if (!k_test[i].need) return;
    fprintf(stderr, "  [WHEELTEST] %s: %s\n", k_test[i].name, s_feat_all & k_test[i].need ? "start" : "this device has no such effect");
    if (!(s_feat_all & k_test[i].need)) return;
    if (k_test[i].need == SDL_HAPTIC_SPRING) condition(&e, SDL_HAPTIC_SPRING, 0.6);
    else {
        memset(&e, 0, sizeof e);
        if (k_test[i].need == SDL_HAPTIC_CONSTANT) {
            e.constant.type = SDL_HAPTIC_CONSTANT;
            e.constant.direction.type = SDL_HAPTIC_STEERING_AXIS;
            e.constant.length = SDL_HAPTIC_INFINITY;
            e.constant.level = (Sint16)((i == 1 ? 0.2 : -0.2) * 32767);
        } else {
            e.periodic.type = SDL_HAPTIC_SINE;
            e.periodic.direction.type = SDL_HAPTIC_STEERING_AXIS;
            e.periodic.length = SDL_HAPTIC_INFINITY;
            e.periodic.period = (Uint16)k_test[i].wave;
            e.periodic.magnitude = (Sint16)((k_test[i].wave == 70 ? 0.25 : ENGINE_MOST) * 32767);
        }
    }
    s_t_fx = fx_new(&e);
    fprintf(stderr, "  [WHEELTEST]   effect %s\n", s_t_fx < 0 ? "FAILED" : "made and started without an error");
}

static void dbg_test_end(void)
{
    double x = steer_axis();
    int i = s_t_step;
    if (k_test[i].need && (s_feat_all & k_test[i].need)) {
        fprintf(stderr, "  [WHEELTEST]   wheel went %+.3f -> %+.3f (between %+.3f and %+.3f; 1 = the whole lock), after %d ms\n",
                s_t_start, x, s_t_min, s_t_max, (int)(SDL_GetTicks() - s_t_from));
        if (i == 1) s_t_moved[0] = x - s_t_start;
        if (i == 3) s_t_moved[1] = x - s_t_start;
    }
    if (s_t_fx >= 0) SDL_DestroyHapticEffect(s_hap, s_t_fx);
    s_t_fx = -1;
    fflush(stderr);
}

/* 1 while a test runs: the game's own forces wait. */
static int dbg_frame_locked(Uint64 now)
{
    static int f7, f8, f9;
    static Uint64 last;
    if (dbg_key(VK_F9, &f9) && s_t_step < 0) {
        MessageBeep(MB_OK);
        fprintf(stderr, "  [WHEELTEST] F9: %s\n", s_hap ? "test, starting" : "no force feedback open: trying every device again");
        if (s_hap) {
            dbg_fx_stop();
            s_t_moved[0] = s_t_moved[1] = 0;
            dbg_test_begin(0, now);
        } else if (s_joy) {
            s_ndead = 0;
            close_locked();
            s_last_scan = 0;            /* the next reading looks for the wheel again */
        } else fprintf(stderr, "  [WHEELTEST] no wheel found at all\n");
        fflush(stderr);
    }
    if (dbg_key(VK_F7, &f7)) {
        s_smooth = !s_smooth;
        MessageBeep(MB_OK);
        fprintf(stderr, "  [WHEELTEST] F7: race forces now %s\n", s_smooth ? "SMOOTH (new)" : "as in 1.1.4 (old)");
        fflush(stderr);
    }
    if (dbg_key(VK_F8, &f8) && s_hap && s_t_step < 0) {
        int spring = (s_hap_feat & SDL_HAPTIC_SPRING) != 0;
        MessageBeep(MB_OK);
        if (spring && !(s_feat_all & SDL_HAPTIC_CONSTANT)) fprintf(stderr, "  [WHEELTEST] F8: this device has no constant force\n");
        else if (spring && !s_t_sign) fprintf(stderr, "  [WHEELTEST] F8: run the F9 test first (it has to see which way the wheel pushes)\n");
        else {
            dbg_fx_stop();
            s_hap_feat = spring ? s_feat_all & ~SDL_HAPTIC_SPRING : s_feat_all;
            fprintf(stderr, "  [WHEELTEST] F8: forces now by %s\n", spring ? "CONSTANT force" : "the normal effects");
        }
        fflush(stderr);
    }
    if (s_t_step >= 0 && !s_hap) { s_t_step = s_t_fx = -1; fprintf(stderr, "  [WHEELTEST] stopped: the wheel went away\n"); }
    if (s_t_step >= 0) {
        double x = steer_axis();
        int constant = k_test[s_t_step].need == SDL_HAPTIC_CONSTANT;
        if (x < s_t_min) s_t_min = x;
        if (x > s_t_max) s_t_max = x;
        /* a wheel let go of: it has shown enough, don't spin it up */
        if (now - s_t_from >= (Uint64)k_test[s_t_step].ms || (constant && fabs(x - s_t_start) > 0.12)) {
            dbg_test_end();
            if (s_t_step + 1 < TESTS) dbg_test_begin(s_t_step + 1, now);
            else {
                s_t_step = -1;
                s_t_sign = s_t_moved[0] > 0.01 && s_t_moved[1] < -0.01 ? 1 : s_t_moved[0] < -0.01 && s_t_moved[1] > 0.01 ? -1 : 0;
                fprintf(stderr, "  [WHEELTEST] done: constant force %s\n", s_t_sign > 0 ? "works, positive turns right"
                        : s_t_sign < 0 ? "works, positive turns LEFT" : "did not clearly turn the wheel both ways");
                MessageBeep(MB_OK);
                fflush(stderr);
            }
        }
        return 1;
    }
    if (now - last >= 5000) {
        last = now;
        fprintf(stderr, "  [WHEELDIAG] forces: device %s | effects spring %d damper %d shake %d constant %d | updates %lu ok, %lu failed%s%s\n",
                s_hap ? "open" : "NOT OPEN", s_fx_spring, s_fx_damper, s_fx_shake, s_fx_const, s_up_ok, s_up_bad,
                s_up_bad ? ", last error: " : "", s_up_bad ? s_up_err : "");
        fprintf(stderr, "  [WHEELDIAG] race forces %s: %lu rounds in 5 s, slowest %.1f ms, biggest step %.3f of full, of the shake %.3f | strength %d%%\n",
                s_smooth ? "smooth" : "old", s_d_rounds, s_d_slow, s_d_step, s_d_shake, s_cfg.ffb);
        fprintf(stderr, "  [WHEELDIAG] engine shake: effect %d, wave %d ms, size %.3f, set %u times in 5 s\n", s_fx_engine, s_engine_ms, s_engine, s_engine_n);
        s_engine_n = 0;
        s_d_rounds = 0;
        s_d_slow = s_d_step = s_d_shake = 0;
        fflush(stderr);
    }
    return 0;
}

/* Every joystick as SDL lists it, and which of them open for force feedback. */
static void dbg_list(void)
{
    SDL_JoystickID *ids;
    SDL_HapticID *h;
    int n = 0, i, v = SDL_GetVersion();
    fprintf(stderr, "  [WHEELDIAG] SDL %d.%d.%d\n", v / 1000000, v / 1000 % 1000, v % 1000);
    ids = SDL_GetJoysticks(&n);
    for (i = 0; ids && i < n; i++) {
        const char *nm = SDL_GetJoystickNameForID(ids[i]), *p = SDL_GetJoystickPathForID(ids[i]);
        fprintf(stderr, "  [WHEELDIAG] joystick %u: %s (%04X:%04X) type %d%s, wheel score %d, path %s\n", (unsigned)ids[i], nm ? nm : "?",
                SDL_GetJoystickVendorForID(ids[i]), SDL_GetJoystickProductForID(ids[i]), (int)SDL_GetJoystickTypeForID(ids[i]),
                SDL_IsGamepad(ids[i]) ? ", gamepad" : "", is_wheel(ids[i]), p ? p : "?");
    }
    SDL_free(ids);
    h = SDL_GetHaptics(&n);
    for (i = 0; h && i < n; i++) {
        const char *nm = SDL_GetHapticNameForID(h[i]);
        fprintf(stderr, "  [WHEELDIAG] force feedback device %u: %s\n", (unsigned)h[i], nm ? nm : "?");
    }
    fprintf(stderr, "  [WHEELDIAG] %d force feedback devices\n", h ? n : 0);
    SDL_free(h);
    fflush(stderr);
}
#endif

static int s_test_runs(void)
{
#ifdef AM_WHEEL_DEBUG
    return s_t_step >= 0;
#else
    return 0;
#endif
}

static void ffb_frame_locked(void)
{
    static Uint64 last_log;
    double kmh = game_speed_kmh(), k, shake, damp, steer_pos;
    int ps2, race;
    SDL_HapticEffect e;
    Uint64 now = SDL_GetTicks();

#ifdef AM_WHEEL_DEBUG
    if (s_sim && env_num("AM_WHEEL_SIM_KMH", 0)) {   /* as if a race ran, 8 s of every 10, a shake in every other second */
        if (now % 10000 < 8000) am_wheel_force((float)env_num("AM_WHEEL_SIM_KMH", 0), now / 1000 % 2 ? 4 : now / 17 % 4 ? -1 : 1,
                                               !(now / 1000 % 2) && !(now / 17 % 4), (float)(now % 4000) / 4000, 4000 + (float)(now % 4000));
    }
#endif
    /* Centring: gentle at a standstill or in menus, firmer with speed. */
    k = kmh < 0 ? 0.25 : 0.15 + (kmh > 120 ? 120 : kmh) / 120.0 * 0.45;
    shake = InterlockedCompareExchange(&s_rumble, 0, 0) / 65535.0 * 0.6;
    steer_pos = s_joy ? steer_axis() : 0;
    ps2 = s_cfg.ps2_forces && ps2_forces_on(now);
    s_plain_k = k;
    shake *= s_cfg.shake;
    if (shake > 1) shake = 1;
    if (ps2) {
        if (s_smooth && !s_thread && s_hap) {
            SDL_Thread *t = SDL_CreateThread(ps2_thread, "wheel forces", NULL);
            s_thread = t ? 1 : -1;
            if (t) SDL_DetachThread(t);
        }
        shake = ps2_shake();
    }

    if (s_cfg.log && now - last_log >= 500) {
        last_log = now;
        float gx = MEMF(GAME_STICK_LX_VA);
        fprintf(stderr, "  [WHEEL] steer %+.2f gas %.2f brake %.2f clutch %.2f | game steer %+.2f gear %d speed %.0f km/h | "
                "spring %.2f shake %.2f%s\n", s_last_steer, s_last_gas, s_last_brake, s_last_clutch,
                isfinite(gx) ? (double)gx : 0.0, game_gear(), kmh, k, shake, s_hap ? "" : " (no device)");
        if (ps2) fprintf(stderr, "  [WHEEL] PS2 forces: wheel %+.2f, spring centre %+.2f push %.2f, shake %.2f\n", s_ps2_turn, s_ps2_c, s_ps2_p, shake);
        if (s_joy) {
            /* The raw axes, for mapping a wheel whose layout is wrong. */
            int a, na = SDL_GetNumJoystickAxes(s_joy);
            fprintf(stderr, "  [WHEEL] axes");
            for (a = 0; a < na && a < 8; a++)
                fprintf(stderr, " %d:%+.2f", a, SDL_GetJoystickAxis(s_joy, a) / 32767.0);
            fprintf(stderr, "\n");
        }
        fflush(stderr);
    }
#ifdef AM_WHEEL_DEBUG
    if (dbg_frame_locked(now)) return;
#endif
    if (!s_hap) return;
    race = ps2_spring_on(ps2);

    if (race) {
        if (!s_smooth || s_thread <= 0) ps2_round_locked(ps2);
    } else if (s_hap_feat & SDL_HAPTIC_SPRING) {
        if (fabs(k - s_spring_k) > 0.02) {
            condition(&e, SDL_HAPTIC_SPRING, k);
            if (s_fx_spring < 0) s_fx_spring = fx_new(&e);
            else fx_update(s_fx_spring, &e);
            s_spring_k = k;
        }
    } else if (s_hap_feat & SDL_HAPTIC_CONSTANT) {
        /* No spring effect: push back towards the centre ourselves. */
        double f = -steer_pos * k * 2.0;
        if (f > 1) f = 1;
        if (f < -1) f = -1;
        if (steer_reversed()) f = -f;
#ifdef AM_WHEEL_DEBUG
        f = dbg_const(f);
#endif
        if (fabs(f - s_const) > 0.02 || s_fx_const < 0) {
            memset(&e, 0, sizeof e);
            e.constant.type = SDL_HAPTIC_CONSTANT;
            e.constant.direction.type = SDL_HAPTIC_STEERING_AXIS;
            e.constant.length = SDL_HAPTIC_INFINITY;
            e.constant.level = (Sint16)(f * 32767);
            if (s_fx_const < 0) s_fx_const = fx_new(&e);
            else fx_update(s_fx_const, &e);
            s_const = f;
        }
    }
    damp = ps2 && s_smooth ? 0.20 : 0.12;
    if ((s_hap_feat & SDL_HAPTIC_DAMPER) && (s_fx_damper < 0 || damp != s_damp_k)) {
        condition(&e, SDL_HAPTIC_DAMPER, damp);
        if (s_fx_damper < 0) s_fx_damper = fx_new(&e);
        else fx_update(s_fx_damper, &e);
        s_damp_k = damp;
    }
    if (!race) { shake_locked(shake, 45); engine_locked(0); }
}

/* ---- start ------------------------------------------------------------- */

void am_wheel_install(void)
{
    read_settings();
    s_smooth = env_int("AM_WHEEL_SMOOTH", 1) != 0;
    if (!s_cfg.enabled) {
        fprintf(stderr, "  [WHEEL] racing wheels off (AM_WHEEL=0)\n");
        return;
    }
    g_sdl3pad_skip = skip_hook;
    g_xbox_input_extra = input_hook;
    g_xbox_rumble_extra = rumble_hook;
}

/* SDL is started by the pad layer on the first controller read; the wheel
 * side joins in (haptic, the virtual joystick) on the first frame after. */
static void start_locked(void)
{
    if (!SDL_WasInit(SDL_INIT_JOYSTICK)) return;          /* the pad layer not up yet */
    if (!SDL_InitSubSystem(SDL_INIT_HAPTIC))
        fprintf(stderr, "  [WHEEL] SDL haptic start failed: %s (no force feedback)\n", SDL_GetError());
#ifdef AM_WHEEL_DEBUG
    am_wheel_diag_probe();
#endif
    if (s_cfg.sim[0]) sim_start_locked();
    s_started = 1;
#ifdef AM_WHEEL_DEBUG
    dbg_list();
#endif
    fprintf(stderr, "  [WHEEL] racing wheels on: wheel %.0f deg, full lock at %.0f deg, force feedback %d%%, "
            "game controller type %s%s\n", s_cfg.lock, s_cfg.range, s_cfg.ffb, s_cfg.type_c ? "C" : "A",
            s_cfg.pulse ? ", pedals pulse" : "");
    fflush(stderr);
}

/* The F1 menu changed a wheel setting (its environment variable is set
 * already): read them again. AM_WHEEL itself takes effect at the next start. */
void am_wheel_settings_changed(void)
{
    int enabled = s_cfg.enabled, ffb = s_cfg.ffb;
    char sim[MAX_PATH];
    if (!enabled) return;
    AcquireSRWLockExclusive(&s_lock);
    memcpy(sim, s_cfg.sim, sizeof sim);
    read_settings();
    s_cfg.enabled = enabled;
    memcpy(s_cfg.sim, sim, sizeof sim);
    if (s_joy && s_cfg.ffb != ffb) {
        if (s_hap && s_cfg.ffb && (s_hap_feat & SDL_HAPTIC_GAIN))
        {
            if (!SDL_SetHapticGain(s_hap, s_cfg.ffb))
                fprintf(stderr, "  [WHEEL] force feedback strength not set: %s\n", SDL_GetError());
        } else {                                  /* on, off, or no gain control: start the forces again */
            ffb_close_locked();
            ffb_open_locked();
        }
    }
    fprintf(stderr, "  [WHEEL] settings: wheel %.0f deg, full lock at %.0f deg, force feedback %d%%, "
            "game dead zone %s, dead zone %.0f%%, curve %.0f%s, pedals %s, forces %s, shake %.0f%%, engine %.0f%%, type %s%s%s\n", s_cfg.lock, s_cfg.range, s_cfg.ffb,
            s_cfg.game_dz > 0 ? "removed" : "kept", s_cfg.deadzone, s_cfg.curve,
            s_cfg.ps2_curve ? " (original)" : "", s_cfg.ps2_pedals ? "original" : "full",
            s_cfg.ps2_forces ? "original" : "spring", s_cfg.shake * 100, s_cfg.engine * 100, s_cfg.type_c ? "C" : "A",
            s_cfg.pulse ? ", pedals pulse" : "", s_cfg.clutch_shift ? ", shifter needs the clutch" : "");
    ReleaseSRWLockExclusive(&s_lock);
}

/* For the F1 menu: the wheel in use and the steering the game gets. */
int am_wheel_now(char *name, size_t n, double *steer)
{
    int r = 0;
    AcquireSRWLockShared(&s_lock);
    if (s_joy && s_cfg.enabled) {
        const char *nm = SDL_GetJoystickName(s_joy);
        if (name) snprintf(name, n, "%s", nm ? nm : "racing wheel");
        if (steer) *steer = steer_now();   /* live: the game is paused while the menu is open */
        r = 1;
    }
    ReleaseSRWLockShared(&s_lock);
    return r;
}

int am_wheel_drive(double *steer, double *gas, double *brake)
{
    int r = 0;
    AcquireSRWLockShared(&s_lock);
    if (s_joy && s_cfg.enabled) {
        *steer = s_last_steer;
        if (gas) *gas = s_last_gas;
        if (brake) *brake = s_last_brake;
        r = 1;
    }
    ReleaseSRWLockShared(&s_lock);
    return r;
}

int am_wheel_ps2_curve(void) { return s_cfg.ps2_curve; }
int am_wheel_ps2_pedals(void) { return s_cfg.ps2_pedals; }

/* ---- the F1 menu's WHEEL BUTTONS page ------------------------------------ */

/* Learning a binding: what every device read when it started, then whatever
 * moves. An axis is followed to its furthest point and back, which measures
 * the pedal's travel as well. */
typedef struct { SDL_JoystickID id; int known; Sint16 ax[16]; Uint8 btn[MAXBTN]; Uint8 hat[4]; } Snap;
static struct {
    int what;                           /* AM_WB_*, -1 none */
    int moving;                         /* an axis is being followed */
    Bind b;
    SDL_JoystickID id;
    double rest, peak;                  /* -1..1 */
    Uint64 since;
    Snap snap[MAXDEV + 1];
} s_learn = { -1 };

static SDL_Joystick *dev_at(int i, Bind *b)
{
    memset(b, 0, sizeof *b);
    if (i == 0) return s_joy;
    if (!s_ex[i - 1].j) return NULL;
    b->vid = s_ex[i - 1].vid;
    b->pid = s_ex[i - 1].pid;
    b->twin = (unsigned char)(s_ex[i - 1].twins > 1 ? s_ex[i - 1].twin : 0);
    return s_ex[i - 1].j;
}

static void snap_take(Snap *s, SDL_Joystick *j)
{
    int i;
    memset(s, 0, sizeof *s);
    s->id = SDL_GetJoystickID(j);
    s->known = reported(j);
    for (i = 0; i < 16 && i < SDL_GetNumJoystickAxes(j); i++) s->ax[i] = SDL_GetJoystickAxis(j, i);
    for (i = 0; i < MAXBTN && i < SDL_GetNumJoystickButtons(j); i++) s->btn[i] = SDL_GetJoystickButton(j, i);
    for (i = 0; i < 4 && i < SDL_GetNumJoystickHats(j); i++) s->hat[i] = SDL_GetJoystickHat(j, i);
}

static int same_input(const Bind *a, const Bind *b)
{
    int k;
    SDL_Joystick *ja = bind_dev(a, &k), *jb = bind_dev(b, &k);
    if (a->kind != b->kind || a->n != b->n) return 0;
    if (ja || jb) return ja == jb;
    return a->vid == b->vid && a->pid == b->pid && a->twin == b->twin;
}

/* Does another action's binding use the same input? Two pedals can share an axis, one each way. */
static int clash(const Bind *o, int ow, const Bind *b, int w)
{
    if (!same_input(o, b)) return 0;
    if (b->kind == K_HAT) return o->hat == b->hat;
    if (b->kind != K_AXIS || ow == AM_WB_STEER || w == AM_WB_STEER || o->rest == o->full) return 1;
    return (o->full > o->rest) == (b->full > b->rest);
}

/* Put a binding in place of an action's; the input leaves any other action it had. Returns that one, or -1. */
static int assign(int w, Bind b)
{
    int o, k, from = -1;
    char t[48];
    for (o = 0; o < AM_WB_COUNT; o++) {
        int hit = 0, n = 0;
        if (o == w) continue;
        if ((o == AM_WB_EBRAKE && w == AM_WB_BACK) || (o == AM_WB_BACK && w == AM_WB_EBRAKE)) continue;   /* never both at once */
        for (k = 0; k < SLOTS; k++)
            if (s_bind[o][k].kind && clash(&s_bind[o][k], o, &b, w)) { s_bind[o][k].kind = K_NONE; hit = 1; }
        if (!hit) continue;
        for (k = 0; k < SLOTS; k++)                         /* close the gap */
            if (s_bind[o][k].kind) s_bind[o][n++] = s_bind[o][k];
        for (; n < SLOTS; n++) memset(&s_bind[o][n], 0, sizeof(Bind));
        bind_save(o);
        if (from < 0 && o < AM_WB_SHOWN) from = o;
    }
    memset(s_bind[w], 0, sizeof s_bind[w]);
    s_bind[w][0] = b;
    bind_save(w);
    bind_str(&b, t, sizeof t);
    fprintf(stderr, "  [WHEEL] assigned: %s=%s\n", k_wb[w].ini, t);
    s_gear_want = -2;
    s_learn.what = -1;
    return from;
}

static void ui_learn_stop(void) { s_learn.what = -1; }

static short pct(double v) { return (short)(v * 100 + (v < 0 ? -0.5 : 0.5)); }

static void ui_learn(int what)
{
    int i;
    AcquireSRWLockExclusive(&s_lock);
    memset(&s_learn, 0, sizeof s_learn);
    s_learn.what = s_joy ? what : -1;
    for (i = 0; s_learn.what >= 0 && i <= MAXDEV; i++) {
        Bind b;
        SDL_Joystick *j = dev_at(i, &b);
        if (j) snap_take(&s_learn.snap[i], j);
    }
    ReleaseSRWLockExclusive(&s_lock);
}

static int learn_locked(int *from)
{
    int w = s_learn.what, pedal_like = w == AM_WB_GAS || w == AM_WB_BRAKE || w == AM_WB_CLUTCH, i, k;
    double most = 0, need = w == AM_WB_STEER ? 0.12 : pedal_like ? 0.35 : 0.6;
    if (w < 0 || !s_joy) return AM_WL_IDLE;
    if (s_learn.moving) {
        SDL_Joystick *j = SDL_GetJoystickFromID(s_learn.id);
        double v = j ? SDL_GetJoystickAxis(j, s_learn.b.n) / 32767.0 : s_learn.rest;
        double d = fabs(v - s_learn.rest), top = fabs(s_learn.peak - s_learn.rest);
        if (!j) { s_learn.what = -1; return AM_WL_IDLE; }   /* unplugged */
        if (d > top) { s_learn.peak = v; top = d; }
        if (d > 0.4 * top && SDL_GetTicks() - s_learn.since < 4000) return AM_WL_LET_GO;
        s_learn.b.rest = pct(s_learn.rest);
        s_learn.b.full = pct(s_learn.peak);
        *from = assign(w, s_learn.b);
        return AM_WL_DONE;
    }
    for (i = 0; i <= MAXDEV; i++) {
        Snap *sn = &s_learn.snap[i];
        Bind b;
        SDL_Joystick *j = dev_at(i, &b);
        if (!j) continue;
        if (sn->id != SDL_GetJoystickID(j) || (!sn->known && reported(j))) { snap_take(sn, j); continue; }   /* new, or its first report */
        for (k = 0; k < 16 && k < SDL_GetNumJoystickAxes(j); k++) {
            double r = sn->ax[k] / 32767.0, v = SDL_GetJoystickAxis(j, k) / 32767.0, d = fabs(v - r);
            if (d < need || d <= most) continue;
            b.kind = K_AXIS;
            b.n = (short)k;
            if (w != AM_WB_STEER && same_input(&s_bind[AM_WB_STEER][0], &b)) continue;
            if (w != AM_WB_STEER && !pedal_like &&
                (same_input(&s_bind[AM_WB_GAS][0], &b) || same_input(&s_bind[AM_WB_BRAKE][0], &b) ||
                 same_input(&s_bind[AM_WB_CLUTCH][0], &b))) continue;
            most = d;
            s_learn.b = b;
            s_learn.id = SDL_GetJoystickID(j);
            s_learn.rest = r;
            s_learn.peak = v;
        }
        if (w == AM_WB_STEER || pedal_like) continue;
        for (k = 0; k < MAXBTN && k < SDL_GetNumJoystickButtons(j); k++) {
            int down = SDL_GetJoystickButton(j, k);
            if (!down) sn->btn[k] = 0;                      /* held when we started: it counts once let go */
            else if (!sn->btn[k]) {
                b.kind = K_BUTTON;
                b.n = (short)k;
                *from = assign(w, b);
                return AM_WL_DONE;
            }
        }
        for (k = 0; k < 4 && k < SDL_GetNumJoystickHats(j); k++) {
            int h = SDL_GetJoystickHat(j, k), nu = h & ~sn->hat[k];
            sn->hat[k] &= (Uint8)h;
            if (nu != SDL_HAT_UP && nu != SDL_HAT_DOWN && nu != SDL_HAT_LEFT && nu != SDL_HAT_RIGHT) continue;
            b.kind = K_HAT;
            b.n = (short)k;
            b.hat = (unsigned char)nu;
            *from = assign(w, b);
            return AM_WL_DONE;
        }
    }
    if (most <= 0) return AM_WL_WAIT;
    if (w == AM_WB_STEER) {                                 /* turned right: which way does the axis run? */
        int right = s_learn.peak > s_learn.rest;
        s_learn.b.rest = (short)(right ? -100 : 100);
        s_learn.b.full = (short)-s_learn.b.rest;
        *from = assign(w, s_learn.b);
        return AM_WL_DONE;
    }
    s_learn.moving = 1;
    s_learn.since = SDL_GetTicks();
    return AM_WL_LET_GO;
}

static int ui_poll(int *from)
{
    int r;
    *from = -1;
    AcquireSRWLockExclusive(&s_lock);
    refresh_locked();
    r = learn_locked(from);
    ReleaseSRWLockExclusive(&s_lock);
    return r;
}

static int ui_get(int what, AmWheelBind *out)
{
    int n = 0, k, i;
    memset(out, 0, sizeof *out);
    AcquireSRWLockExclusive(&s_lock);
    if (s_joy && what >= 0 && what < AM_WB_COUNT) {
        for (k = 0; k < SLOTS; k++) {
            const Bind *b = &s_bind[what][k];
            if (!b->kind) continue;
            if (n < 2) {
                out->kind[n] = b->kind;
                out->n[n] = b->n;
                out->dir[n] = b->hat == SDL_HAT_UP ? 0 : b->hat == SDL_HAT_RIGHT ? 1 : b->hat == SDL_HAT_DOWN ? 2 : 3;
                if (b->vid || b->pid) {
                    int known;
                    SDL_Joystick *j = bind_dev(b, &known);
                    out->other[n] = j && j == s_joy ? 0 : -1;   /* -1: not connected */
                    for (i = 0; j && i < MAXDEV; i++)
                        if (s_ex[i].j == j) out->other[n] = i + 2;
                }
            }
            n++;
        }
        out->value = what == AM_WB_STEER ? steer_now() : act_value(what);
    }
    ReleaseSRWLockExclusive(&s_lock);
    return n;
}

static void ui_clear(int what)
{
    AcquireSRWLockExclusive(&s_lock);
    if (s_joy && what >= 0 && what < AM_WB_COUNT) {
        memset(s_bind[what], 0, sizeof s_bind[what]);
        bind_save(what);
        s_gear_want = -2;
    }
    ReleaseSRWLockExclusive(&s_lock);
}

static void ui_defaults(void)
{
    char sec[32];
    int w;
    AcquireSRWLockExclusive(&s_lock);
    if (s_joy) {
        bind_section(sec, sizeof sec);
        for (w = 0; w < AM_WB_COUNT; w++) WritePrivateProfileStringA(sec, k_wb[w].ini, NULL, am_ini_path());
        binds_load(&s_L);
        s_gear_want = -2;
        fprintf(stderr, "  [WHEEL] assignments back to the defaults\n");
    }
    ReleaseSRWLockExclusive(&s_lock);
}

/* The wheel to use: found by itself, or one of the joysticks connected. dir steps through them; 0 only names it.
 * Returns 1 when one is picked, 0 when it is found by itself. */
static int ui_device(int dir, char *name, size_t n)
{
    struct { unsigned vid, pid; char name[96]; } d[MAXDEV + 2];
    SDL_JoystickID *ids;
    int cnt = 1, cur = 0, i, k, c = 0;
    char v[16] = "";
    memset(d, 0, sizeof d);
    AcquireSRWLockExclusive(&s_lock);
    ids = s_started > 0 ? SDL_GetJoysticks(&c) : NULL;
    for (i = 0; ids && i < c && cnt < MAXDEV + 2; i++) {
        const char *nm = SDL_GetJoystickNameForID(ids[i]);
        if (SDL_IsGamepad(ids[i]) && !is_wheel(ids[i])) continue;
        d[cnt].vid = SDL_GetJoystickVendorForID(ids[i]);
        d[cnt].pid = SDL_GetJoystickProductForID(ids[i]);
        for (k = 1; k < cnt && (d[k].vid != d[cnt].vid || d[k].pid != d[cnt].pid); k++) ;
        if (k < cnt) continue;
        snprintf(d[cnt].name, sizeof d[cnt].name, "%s", nm ? nm : "?");
        cnt++;
    }
    SDL_free(ids);
    if (s_cfg.dev_vid || s_cfg.dev_pid) {
        for (cur = 1; cur < cnt && (d[cur].vid != s_cfg.dev_vid || d[cur].pid != s_cfg.dev_pid); cur++) ;
        if (cur == cnt) {                                   /* picked before, not connected now */
            if (!dir) {
                snprintf(name, n, "%04X:%04X", s_cfg.dev_vid, s_cfg.dev_pid);
                ReleaseSRWLockExclusive(&s_lock);
                return 1;
            }
            cur = 0;
        }
    }
    if (dir) {
        cur = (cur + dir + cnt) % cnt;
        s_cfg.dev_vid = d[cur].vid;
        s_cfg.dev_pid = d[cur].pid;
        if (cur) snprintf(v, sizeof v, "%04X:%04X", d[cur].vid, d[cur].pid);
        _putenv_s("AM_WHEEL_DEVICE", v);
        WritePrivateProfileStringA("settings", "AM_WHEEL_DEVICE", cur ? v : NULL, am_ini_path());
        s_learn.what = -1;
        close_locked();
        if (s_started > 0) scan_locked();
    }
    snprintf(name, n, "%s", d[cur].name);
    ReleaseSRWLockExclusive(&s_lock);
    return cur != 0;
}

const AmWheelUi *am_wheel_ui(void)
{
    static const AmWheelUi ui = { am_wheel_now, ui_learn, ui_poll, ui_get, ui_clear, ui_defaults, ui_device };
    return s_cfg.enabled ? &ui : NULL;
}

/* The wheel's buttons for the F1 menu, as XINPUT bits: the d-pad, ok (A), back (B; the emergency
 * brake if there is none), the paddles (the shoulders: its pages), START and BACK. */
unsigned am_wheel_menu_bits(void)
{
    static const struct { int w; unsigned bit; } k[] = {
        { AM_WB_UP, 0x0001 }, { AM_WB_DOWN, 0x0002 }, { AM_WB_LEFT, 0x0004 }, { AM_WB_RIGHT, 0x0008 },
        { AM_WB_START, 0x0010 }, { AM_WB_HORN, 0x0020 }, { AM_WB_OK, 0x1000 },
        { AM_WB_DOWNSHIFT, 0x0100 }, { AM_WB_UPSHIFT, 0x0200 } };
    unsigned r = 0;
    size_t i;
    if (!s_cfg.enabled) return 0;
    AcquireSRWLockExclusive(&s_lock);
    for (i = 0; s_joy && i < sizeof k / sizeof k[0]; i++)
        if (act_down(k[i].w)) r |= k[i].bit;
    if (s_joy && act_down(s_bind[AM_WB_BACK][0].kind ? AM_WB_BACK : AM_WB_EBRAKE)) r |= 0x2000;
    ReleaseSRWLockExclusive(&s_lock);
    return r;
}

void am_wheel_frame(void)
{
    ramdump_poll();
    if (!s_cfg.enabled) return;
    AcquireSRWLockExclusive(&s_lock);
    if (!s_started) start_locked();
    if (s_started > 0) ffb_frame_locked();
    ReleaseSRWLockExclusive(&s_lock);
}

#endif
