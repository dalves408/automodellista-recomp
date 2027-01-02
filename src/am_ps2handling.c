/*
 * am_ps2handling.c -- the original Japanese PlayStation 2 release's handling
 * for every car in a race (AM_HANDLING=jp, or us for this game's own).
 *
 * The two releases share an engine: the car struct, the order of the steps in
 * a frame and most formulas are the same, but the steering limits, tyres,
 * brakes, gearing and the way forces become speed differ. The functions here
 * are written from the Japanese program's behaviour and take the place of
 * their counterparts while a car moves (car_move, 000D5380). The computer's
 * cars go through the same sums, as on the PS2; this game's own code still
 * decides where they steer and how hard they try. Replays keep this
 * game's handling. A system link race takes the handling of the PC that hosts
 * it (am_lan.c); Xbox Live races are always US.
 *
 * The tables and each car's own numbers are in am_ps2handling_data.h
 * (tools/ps2_handling_tables.py). A car the Japanese release does not have
 * keeps this game's numbers and gets the Japanese way of driving.
 *
 * Units: the PS2 code keeps speed per frame (m/frame, rad/frame), this game
 * per second. The struct stays in this game's units, so the camera, walls,
 * sounds and HUD work as they are; only the sums here are per frame.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "recomp/gen/recomp_types.h"
#include "am_ps2handling.h"
#include "am_wheel.h"
#include "am_triggers.h"
#include "am_ps2handling_data.h"

#define FPS     60.0f
#define DEG2RAD 0.01745329f
#define RAD2DEG 57.29578f

static volatile LONG s_want;     /* the menu's switch */
static int s_race;               /* what this race started with */
static uint32_t s_car;           /* the car being moved by the PS2 code, else 0 */
static uint32_t s_us_car;        /* a player's car being moved by this game's own, else 0 */

void am_ps2h_set(int on) { InterlockedExchange(&s_want, on != 0); }
int  am_ps2h_wanted(void) { return s_want != 0; }
extern int am_lan_handling(void);          /* am_lan.c: a system link race's, 0 US 1 Japanese; -1 not one */

/* ---- the guest ------------------------------------------------------------ */

#define SYS      MEM32(0x918DA0u)
#define F(o)     MEMF(c + (o))
#define B(o)     MEM8(c + (o))
#define CARINFO  (0x904AC0u + (uint32_t)(SMEM8(c + 0x6F0) * 0x74))

/* Call a guest function: registers as set, args pushed by the caller. */
#define GCALL(fn) do { g_esp -= 4; MEM32(g_esp) = 0; g_seh_ebp = g_ebp; fn(); } while (0)
static void gpush(uint32_t v) { g_esp -= 4; MEM32(g_esp) = v; }
static void gpushf(float v) { g_esp -= 4; MEMF(g_esp) = v; }
static float gpopst(void) { float r = (float)g_fp_stack[g_fp_top]; g_fp_top = (g_fp_top + 1) & 7; return r; }
static void gret(void) { g_esp += 4; }

typedef struct { uint32_t b, s, d, bp, sb; } Regs;
static Regs regs_save(void) { Regs r = { g_ebx, g_esi, g_edi, g_ebp, g_seh_ebp }; return r; }
static void regs_back(Regs r) { g_ebx = r.b; g_esi = r.s; g_edi = r.d; g_ebp = r.bp; g_seh_ebp = r.sb; }

extern void sub_000D1050(void); extern void sub_000CBD70(void); extern void sub_000D39B0(void);
extern void sub_000CC590(void); extern void sub_000D31F0(void); extern void sub_00045180(void);
extern void sub_000CB650(void); extern void sub_000CB310(void); extern void sub_000CAFA0(void);
extern void sub_000CF8E0(void); extern void sub_000CBE70(void);

static float clampf(float v, float lim) { return v > lim ? lim : v < -lim ? -lim : v; }
/* v brought towards 0 by d, not past it. */
static float towards0(float v, float d) { d = fabsf(d); return fabsf(v) <= d ? 0 : v > 0 ? v - d : v + d; }

static int local_player(uint32_t c) { return SMEM8(c + 0x6F1) == 0 && B(0x71A) == 0; }
/* A car the computer drives. It has three factors of its own: grip, power and air drag. */
static int cpu_car(uint32_t c) { return B(0x6F1) || B(0x71A); }
/* The race has the Japanese handling and this car is driven, not replayed (3). */
static int jp_car(uint32_t c) { return s_race && B(0x34) != 3; }
static int net_race(void) { return SMEM8(SYS + 0x3A) == 3; }
/* The car the first controller (and so a wheel) drives. In a network race that
 * is whichever car is this PC's own; the others are not moved by car_move. */
static int wheel_car(uint32_t c) { return !cpu_car(c) && (net_race() || SMEM8(c + 0x6F0) == 0); }
static int one_make(void) { return MEM8(SYS + 0x117) != 0; }   /* every car on one data record */

/* ---- the car's data -------------------------------------------------------- */

/* The driving part of the car's record (weight, gears, rev limits, torque
 * curve) takes the Japanese numbers while a car is worked on. */
typedef struct { uint32_t rec; int first, n, found; float v[32], final, sixth, shift; } Swap;

/* Three cars the Japanese release doesn't have share a tall set of six gears that
 * only fits this game's own handling: with the Japanese one fifth would have to do
 * 280 to 310 km/h before sixth, more than they reach (the Viper: 231), and sixth
 * could not hold the speed. Their final gear times this, and a sixth as close to
 * fifth as the Japanese release's six-speed cars have it (0.5 before), put the
 * changes where those cars have them: the Viper's at 64, 96, 130, 170 and 229 km/h,
 * a Skyline's at 61, 99, 138, 177 and 233.
 *
 * shift: where automatic gears change up, if not where the record says. The Viper's
 * 5200 rpm is far below its limiter (7500) and its best power (6000); with 5800, and a
 * final gear shorter by as much, it changes at the same speeds and pulls harder. */
static const struct { int id; float final, sixth, shift; } k_fit[] = {
    { 390, 1.45f, 0.62f, 0 }, { 391, 1.45f, 0.62f, 0 }, { 450, 1.506f, 0.62f, 5800.0f }
};

static void rec_swap(uint32_t c, Swap *s)
{
    int id = SMEM16(CARINFO + 0x1A), i;
    memset(s, 0, sizeof *s);
    if (one_make()) return;
    for (i = 0; i < (int)(sizeof k_car / sizeof k_car[0]); i++)
        if (k_car[i].id == id) {
            s->rec = MEM32(0x33BDA8u + id * 4);
            s->first = k_car[i].first;
            s->n = k_car[i].n;
            s->found = 1;
        }
    for (i = 0; i < (int)(sizeof k_fit / sizeof k_fit[0]); i++)
        if (k_fit[i].id == id) {
            s->rec = MEM32(0x33BDA8u + id * 4);
            s->final = MEMF(s->rec + 0x1AC);
            s->sixth = MEMF(s->rec + 0x1A8);
            MEMF(s->rec + 0x1AC) = s->final * k_fit[i].final;
            MEMF(s->rec + 0x1A8) = k_fit[i].sixth;
            s->shift = MEMF(s->rec + 0x174);
            if (k_fit[i].shift > 0) MEMF(s->rec + 0x174) = k_fit[i].shift;
        }
    for (i = 0; i < s->n; i++) {
        uint32_t at = s->rec + k_car_diff[s->first + i].at;
        s->v[i] = MEMF(at);
        MEMF(at) = k_car_diff[s->first + i].v;
    }
}

static void rec_back(const Swap *s)
{
    int i;
    for (i = 0; i < s->n; i++) MEMF(s->rec + k_car_diff[s->first + i].at) = s->v[i];
    if (s->final != 0) { MEMF(s->rec + 0x1AC) = s->final; MEMF(s->rec + 0x1A8) = s->sixth; MEMF(s->rec + 0x174) = s->shift; }
}

void am_ps2h_car_init(void (*gen)(void))
{
    uint32_t c = MEM32(g_esp + 4);
    Swap sw;
    {
        /* A network race: system link's host decides, Xbox Live is this game's own (US). */
        int on = net_race() ? am_lan_handling() == 1 : s_want != 0;
        if (on != s_race) fprintf(stderr, "[HANDLING] %s from this start\n", on ? "Japanese" : "US");
        s_race = on;
    }
    if (!s_race) { gen(); return; }
    rec_swap(c, &sw);
    gen();
    rec_back(&sw);
    F(0x154) = 2.0f;            /* revs gained a frame on the accelerator, over the wheels' own */
    fprintf(stderr, "[HANDLING] %s car %d: %s data, weight %.0f\n", cpu_car(c) ? net_race() ? "another player's" : "computer's" : "player's",
            SMEM16(CARINFO + 0x1A), sw.found ? "Japanese" : sw.final != 0 ? "US (gears fitted)" : "US", F(0x15C));
}

static void trace(uint32_t c)
{
    static int s_on = -1, s_n;
    if (s_on < 0) { const char *e = getenv("AM_HANDLING_LOG"); s_on = e && *e == '1'; }
    if (s_on && ++s_n % 30 == 0)
        fprintf(stderr, "[HANDLING] %s t=%d km/h %.1f gear %d rpm %.0f steer %.2f of %.2f slip %.3f yaw %.3f vx %.2f vz %.2f ax %.2f az %.2f "
                "G %.0f/%.0f D %.0f/%.0f S %.0f/%.0f drag %.0f pos %.1f,%.1f,%.1f\n", s_car ? "ps2" : "xbox", s_n, F(0x17C), B(0x120),
                F(0x150), F(0x60C), F(0x1F0), F(0x254), F(0x23C), F(0x280), F(0x288), F(0x244), F(0x294), F(0x1AC), F(0x1B0),
                F(0x1B4), F(0x1B8), F(0x1BC), F(0x1C0), F(0x194), F(0x60), F(0x64), F(0x68));
}

void am_ps2h_car_move(void (*gen)(void))
{
    uint32_t c = MEM32(g_esp + 4);
    Swap sw;
    if (wheel_car(c) && B(0x34) != 3) am_wheel_game_car(c);
    if (!jp_car(c)) {
        s_us_car = !cpu_car(c) && B(0x34) != 3 ? c : 0;
        gen();
        s_us_car = 0;
        if (local_player(c)) trace(c);
        return;
    }
    rec_swap(c, &sw);
    s_car = c;
    gen();
    if (local_player(c)) trace(c);
    s_car = 0;
    rec_back(&sw);
}

/* ---- steering --------------------------------------------------------------- */

/* The steering limit by speed: a line per 10 km/h, slope then start. */
static float steer_max(uint32_t c, int wheel)
{
    int dt = B(0x128), i;
    const float *t = (wheel ? k_steer_wheel : k_steer_pad) + 64 * (dt == 0 ? 0 : dt == 2 ? 2 : 1);
    float kmh = F(0x17C);
    B(0x4B8) = 0;
    F(0x228) = 0;
    if (fabsf(F(0x288)) / FPS < 0.009259259f) {      /* standing: only the wheels you see turn */
        B(0x4B8) = 1;
        F(0x228) = t[1];
        return 0;
    }
    if (kmh >= 300.0f) return t[63];
    i = (int)floorf(kmh / 10.0f);
    if (i < 0) i = 0;
    return t[i * 2 + 1] + t[i * 2] * (kmh - 10.0f * i);
}

/* The same for the computer's steering, which asks outside car_move. */
int am_ps2h_steer_max(void)
{
    uint32_t c = MEM32(g_esp + 4);
    if (!cpu_car(c) || !jp_car(c)) return 0;
    g_fp_top = (g_fp_top + 7) & 7;
    g_fp_stack[g_fp_top] = steer_max(c, 0);
    gret();
    return 1;
}

int am_ps2h_steering(void)
{
    uint32_t c = g_eax, pad, btn;
    float max, st = 0, seen, x;
    double ws = 0;
    int wheel;
    Regs r;

    if (!s_car || c != s_car || cpu_car(c)) return 0;
    r = regs_save();
    wheel = wheel_car(c) && am_wheel_drive(&ws, NULL, NULL);
    max = steer_max(c, wheel);
    F(0x1F0) = max;
    pad = MEM32(c + 0x6D4);
    btn = MEM32(pad + 8);
    st = F(0x60C);
    seen = F(0x4BC);

    if (!(btn & 0xC)) {
        /* The stick as this game reads it (its own dead zone), so the F1 menu's wheel and pad settings hold. */
        float dz = MEM16(pad + 2) == 4 ? 0.0f : 32.0f;
        float cs = cosf(MEMF(pad + 0x38)), m = fabsf(cs) * (float)SMEM16(pad + 0x34);
        if (wheel && (fabs(ws) > 0.01 || m <= dz)) {
            /* The GT Force: a sine curve, then a small dead zone in the middle. Straight from the
             * wheel, whose position the game's stick only has in 127 steps. */
            if (am_wheel_ps2_curve()) {
                x = 127.0f * sinf(0.5f * 3.141593f * clampf((float)ws, 1));
                x = -towards0(x, 6.0f) / 127.0f;
            } else
                x = -clampf((float)ws, 1);      /* the player's own curve, bent already */
            st = x * max;
            if (B(0x4B8)) seen = x * F(0x228);
        } else if (m > dz) {
            x = (m - dz) / (127.0f - dz);
            if (cs > 0) x = -x;
            st = x * max;
            if (B(0x4B8)) seen = x * F(0x228);
        } else {
            st = towards0(st, 2.0f);
            if (B(0x4B8)) seen = towards0(seen, 2.0f);
        }
    } else {
        st += (btn & 8) ? -1.0f : 1.0f;
        if (B(0x4B8)) seen = clampf(seen + ((btn & 8) ? -1.0f : 1.0f), F(0x228));
    }
    F(0x60C) = st;
    g_esi = c;
    GCALL(sub_000CAFA0);                    /* the road surface shakes the steering */
    F(0x60C) = clampf(F(0x60C), max);
    F(0x624) = F(0x60C);
    F(0x4BC) = B(0x4B8) ? seen : F(0x60C);
    regs_back(r);
    gret();
    return 1;
}

/* ---- weight ------------------------------------------------------------------ */

static float spring(uint32_t c, float f, int rear)
{
    uint32_t pos = rear ? 0x1E8 : 0x1E4;
    float k = k_spring[MEM8(CARINFO + 0x13) & 3];
    float d = k_damper[MEM8(CARINFO + (rear ? 0x15 : 0x14)) % 34];
    F(pos) = clampf(F(pos) - (f + F(pos) * k) / d, 20.0f);
    return F(pos);
}

int am_ps2h_weight(void)
{
    uint32_t c = MEM32(g_esp + 4);
    float dv, m, lf, lr, l, lim, w, s, sf, sr, v, yaw, roll;
    Regs r;
    if (!s_car || c != s_car) return 0;
    dv = MEMF(g_esp + 8);
    r = regs_save();
    m = F(0x15C); lf = F(0x1D0); lr = F(0x1D4); l = lf + lr;
    lim = 0.1f * m;
    w = clampf(m * 60.0f * dv * (2.0f * F(0x158) * k_centre_grav[MEM8(CARINFO + 0x13) & 3] / l), lim);
    F(0x20C) = -w;
    g_esi = c;
    GCALL(sub_000CB650);                    /* a slope's share */
    w += gpopst();
    sf = spring(c, -w, 0);
    sr = spring(c, w, 1);
    s = (fabsf(lim * sf / 20.0f) + fabsf(lim * sr / 20.0f)) / 2.0f;
    if (sf < 0) s = -s;
    F(0x16C) = fminf(fmaxf(m * lr / l - s, 0), m);
    F(0x170) = fminf(fmaxf(m * lf / l + s, 0), m);

    g_esi = c;
    gpushf(F(0x20C));
    GCALL(sub_000CB310);                    /* pitch: the same in both */
    g_esp += 4;
    MEM32(c + 0x6C) = g_eax;

    yaw = F(0x23C) / FPS;
    v = F(0x17C) / 3600.0f * 1000.0f;
    roll = yaw == 0 ? 0 : -RAD2DEG * (v * m * yaw * 2.0f * F(0x158) / 200.0f / 60.0f);
    roll = clampf(roll, 1.0f);
    F(0x204) = roll;
    F(0x4C8) = 0;
    MEM32(c + 0x70) = (uint32_t)(int32_t)(0.5f + 182.0444f * roll) & 0xFFFF;
    regs_back(r);
    gret();
    return 1;
}

/* ---- pedals, handbrake, engine ------------------------------------------------- */

int am_ps2h_side_brake(void)                /* takes hold over a second, not a sixth of one */
{
    uint32_t c = g_esi;
    if (!s_car || c != s_car) return 0;
    if ((MEM8(MEM32(c + 0x6D4) + 8) & 0x20) && fabsf(F(0x288)) / FPS > 0.000462963f) {
        if (B(0x138) < 60) B(0x138) = B(0x138) + 1;
    } else B(0x138) = 0;
    gret();
    return 1;
}

/* A wheel's pedals, analogue as on the PS2 with a GT Force, and a pad's
 * triggers when they are the pedals (am_triggers.c; either handling). This game's code can
 * still do it, for a pad of type 4 (a wheel): for one call the car's entry in the
 * pad table is one (wheel_check, 000ACCE0, reads it there), with the pedal
 * (0-127) where that code looks. The PS2
 * takes 240 of 255 as the floor; its accelerator does nothing for the first
 * half of the way, its brake for the first quarter; triggers count from their
 * first touch, as a wheel's do with AM_WHEEL_PEDALS=full. */
static void with_pedal(uint32_t c, int brake, void (*gen)(void))
{
    uint32_t pad = MEM32(c + 0x6D4), at = pad + (brake ? 0x28 : 0x24), kind = 0x8D2962u + (uint32_t)(SMEM8(c + 0x6F0) * 140);
    double ws, gas, brk, p = am_triggers_pedal(pad, brake);
    uint16_t type;
    uint8_t was;
    int ps2 = 0;
    if (p <= 0) {
        if (!s_car || !wheel_car(c) || !am_wheel_drive(&ws, &gas, &brk)) { gen(); return; }
        p = brake ? brk : gas;
        if (p <= 0 && (MEM32(pad + 8) & (brake ? 0x100 : 0x10))) { gen(); return; }   /* a button or the keyboard */
        ps2 = am_wheel_ps2_pedals();
    }
    if (ps2) p = p * 255.0 / 240.0;
    else if (brake && p > 0) p = (30 + 97 * p) / 127;   /* from its first touch: under 30 is no brake */
    type = MEM16(kind);
    was = MEM8(at);
    MEM16(kind) = 4;
    MEM8(at) = (uint8_t)((p > 1 ? 1 : p) * 127 + 0.5);
    if (!brake && !ps2 && p > 0 && p < 0.5) {
        /* The game's code takes no accelerator below half; its engine does. */
        MEM8(at) = 64;
        gen();
        if (B(0x12A)) B(0x12A) = (uint8_t)(p * 126 + 1);      /* 0: it cut the engine */
    } else
        gen();
    MEM16(kind) = type;
    MEM8(at) = was;
}

void am_ps2h_brake_input(void (*gen)(void))
{
    uint32_t c = g_eax;
    if (!c || (c != s_car && c != s_us_car)) { gen(); return; }
    if (wheel_car(c)) am_wheel_racing();
    with_pedal(c, 1, gen);
}

/* The car's shakes for this frame, before this game's code counts them down:
 * gt_force_control's part (am_wheel.c has the rest). */
void am_ps2h_force(void)
{
    uint32_t c = g_esi;
    float top;
    if (!s_car || c != s_car || !wheel_car(c)) return;
    /* The engine's (000CF7C0): a knock of one frame, every 16th frame from half the
     * revs on to every 4th near the limit. */
    top = F(0x1E0) - 800.0f;
    am_wheel_force(F(0x17C), MEM32(c + 0x218) ? (int)(MEM32(c + 0x214) & 7) : -1,
                   MEM32(c + 0x218) == 1 && (MEM32(c + 0x214) & 0x7F) == 1,
                   top > 0 ? ((F(0x150) - 800.0f) / top - 0.5f) * 2.0f : 0, F(0x150));
}

void am_ps2h_accel_input(void (*gen)(void))
{
    uint32_t c = g_eax;
    int n;
    if (c && c == s_us_car) { with_pedal(c, 0, gen); return; }
    if (!s_car || c != s_car) { gen(); return; }
    n = B(0x138);                           /* the engine lets go when the handbrake is full on: 10 there, 60 here */
    B(0x138) = n == 60 ? 10 : 0;
    with_pedal(c, 0, gen);
    B(0x138) = (uint8_t)n;
}

int am_ps2h_rpm_for_speed(void)
{
    uint32_t c = MEM32(g_esp + 4), x;
    float t, now;
    Regs r;
    if (!s_car || c != s_car) return 0;
    r = regs_save();
    x = one_make() ? MEM32(0x33BE20u) : MEM32(0x33BDA8u + SMEM16(CARINFO + 0x1A) * 4);
    t = MEMF(x + 0x18C + B(0x120) * 4) * MEMF(x + 0x1AC) * k_final_gear[MEM8(CARINFO + 0x1C) % 34];
    t = F(0x17C) / (188.4956f * F(0x158)) * 1000.0f * t / 1.57f;
    now = F(0x150);
    now = t > now ? t : now + 0.1f * (t - now);
    if (now >= F(0x1E0)) { now = F(0x1E0); B(0x122) = 0; }
    if (now <= 800.0f) now = 800.0f;
    F(0x150) = now;
    g_ecx = c;
    GCALL(sub_000CF8E0);                    /* rev limiter */
    regs_back(r);
    gret();
    return 1;
}

int am_ps2h_gear_down(void)                 /* automatic: change down? */
{
    uint32_t c = MEM32(g_esp + 4), x, g;
    float lim;
    if (!s_car || c != s_car) return 0;
    x = one_make() ? MEM32(0x33BE20u) : MEM32(0x33BDA8u + SMEM16(CARINFO + 0x1A) * 4);
    g = x + 0x18C + B(0x120) * 4;
    lim = 0.8f * MEMF(x + 0x174) * (0.6f + (float)(MEM32(g_esp + 8) & 0xFF) * 0.0015625f);
    g_eax = F(0x150) * (MEMF(g - 4) / MEMF(g)) < lim;
    gret();
    return 1;
}

/* The tuning parts' numbers that differ, in place for one call of this game's code. */
static void engine_parts(uint32_t c)
{
    static const struct { uint32_t x; const float *j; int n; } t[] = {
        { 0x32B138, k_turbo, 4 }, { 0x32B148, k_turbo_rpm, 8 }, { 0x32B188, k_muff_rpm, 8 },
        { 0x32B1B8, k_muff_na, 4 }, { 0x32B1D8, k_engine, 6 }
    };
    float keep[30];
    int i, k, n = 0;
    if (cpu_car(c)) {           /* no tuning parts, but a power factor */
        F(0x188) = F(0x188) * F(0x8A0);
        g_esi = c;
        if (!one_make()) { GCALL(sub_000CBE70); gpopst(); }   /* the turbo's state, for its gauge and sound */
        return;
    }
    for (i = 0; i < 5; i++)
        for (k = 0; k < t[i].n; k++) { keep[n++] = MEMF(t[i].x + 4 * k); MEMF(t[i].x + 4 * k) = t[i].j[k]; }
    g_eax = c;
    g_esi = c;
    GCALL(sub_000D39B0);
    for (n = i = 0; i < 5; i++)
        for (k = 0; k < t[i].n; k++) MEMF(t[i].x + 4 * k) = keep[n++];
}

static void driving_force(uint32_t c)
{
    uint32_t x = one_make() ? MEM32(0x33BE20u) : MEM32(0x33BDA8u + SMEM16(CARINFO + 0x1A) * 4);
    float f;
    g_esi = c;
    gpush(c);
    GCALL(sub_000CBD70);                    /* torque at these revs */
    g_esp += 4;
    F(0x188) = F(0x1B4) = F(0x1B8) = 0;
    if (!B(0x122)) return;
    F(0x188) = 0.65f * 2.0f * MEMF(x + 0x1AC) * MEMF(x + 0x18C + B(0x120) * 4) *
               k_final_gear[MEM8(CARINFO + 0x1C) % 34] * F(0x1EC) / F(0x158);
    engine_parts(c);
    f = F(0x188) * (B(0x123) ? (float)B(0x12A) / 127.0f : -0.4f);
    if (!B(0x120)) f = -f;                  /* reverse */
    F(0x188) = f;
    switch (B(0x128)) {
    case 0: F(0x1B4) = f; break;
    case 2: F(0x1B4) = F(0x1B8) = f / 2.0f; break;
    default: F(0x1B8) = f; break;
    }
}

/* ---- tyres ------------------------------------------------------------------- */

/* A surface's grip and rolling drag. The course data numbers the surfaces the
 * same way where the Japanese release has the course; elsewhere this game's
 * numbers, less the 1.3 the PS2 code puts on every tyre itself. */
static void surface(uint32_t c, uint32_t field, float *grip, float *roll)
{
    int st = SMEM8(SYS + 0xC2), k = (int)MEM32(c + field), i;
    uint32_t x = MEM32(0x32C6A0u + st * 16) + k * 40;
    if (st >= 0 && st < 20 && k >= 0 && k < k_course[st][1]) {
        i = k_course[st][0] + k;
        if (k_surface[i].kind == (int)MEM32(x)) { *grip = k_surface[i].grip; *roll = k_surface[i].roll; return; }
    }
    *grip = MEMF(x + 24) > 1.0f ? MEMF(x + 24) / 1.3f : MEMF(x + 24);
    *roll = MEMF(x + 28);
}

typedef struct { uint32_t load, grip, drive, brake, side, slip, sforce, lat, drag, roll, g0, g1; } Axle;
static const Axle k_ax[2] = {
    { 0x16C, 0x1AC, 0x1B4, 0x394, 0x248, 0x230, 0x1BC, 0x1A4, 0x1C8, 0x19C, 0x614, 0x62C },
    { 0x170, 0x1B0, 0x1B8, 0x398, 0x24C, 0x234, 0x1C0, 0x1A8, 0x1CC, 0x1A0, 0x644, 0x65C }
};

int am_ps2h_accel(void)
{
    uint32_t c = g_eax;
    int i, tyre, st, dt;
    float m, steer, vx, vz, w, wr, sp, brk, drag, cb, fx, fz, f, cf, cr, inertia;
    Regs r;

    if (!s_car || c != s_car) return 0;
    r = regs_save();
    tyre = B(0x5F1) & 3;
    st = SMEM8(SYS + 0xC2);
    dt = B(0x128) > 4 ? 1 : B(0x128);
    m = F(0x15C);
    vx = F(0x280) / FPS; vz = F(0x288) / FPS; w = F(0x23C) / FPS;

    /* Slopes, rolling and air. */
    g_eax = c;
    GCALL(sub_000D1050);
    F(0x18C) = F(0x18C) * 0.25f * 1.2f;
    F(0x190) = F(0x190) * 0.25f * 1.2f;

    driving_force(c);

    /* Brakes: brake_func here leaves twice the PS2's figure. */
    F(0x160) = k_brake_pad[MEM8(CARINFO + 0x11) % 34];
    F(0x4A4) = k_brake_pad[MEM8(CARINFO + 0x12) % 34];
    brk = F(0x1C4) / 2.0f / 2.0f;
    f = B(0x138) ? F(0x170) / 4.0f * (float)(B(0x138) / 60) / 2.0f : 0;
    F(0x394) = brk * F(0x160) + f;
    F(0x398) = brk * F(0x4A4) + f;
    g_ecx = c;
    GCALL(sub_000CC590);                    /* this game's wheel slip figures, for its sounds and smoke */

    for (i = 0; i < 2; i++) {
        const Axle *a = &k_ax[i];
        float ga, gb, ra, rb, g, d, k, lim, t;
        surface(c, a->g0, &ga, &ra);
        surface(c, a->g1, &gb, &rb);
        t = F(a->load) / 2.0f * ((ra + rb) / 2.0f);
        if (F(0x17C) == 0 || !(B(0x124 + i * 2) | B(0x125 + i * 2))) t = 0;   /* both wheels in the air */
        F(a->roll) = vz > 0 ? t : -t;

        /* How much the axle can hold... */
        g = F(a->load) * k_tyre_grip[tyre] * ((ga + gb) / 2.0f);
        if (st >= 0 && st < 20) g *= k_stage_grip[tyre * 20 + st];
        if (cpu_car(c)) g *= F(0x89C);
        if (B(0x144)) g *= 1.3f;
        g *= 1.3f;
        if (i && F(0x17C) > 0.1f && B(0x138))
            g *= 0.3f + 0.7f * (float)(60 - B(0x138)) / 60.0f;
        F(a->grip) = g;

        /* ...and what is left for turning once the engine and brakes have theirs. */
        k = g * k_drive_friction[tyre * 10 + dt * 2 + i];
        lim = k_drive_limit[tyre * 10 + dt * 2 + i];
        d = F(a->drive);
        if (k * k < d * d) {
            t = sqrtf(d * d - k * k) / 10.0f + fabsf(k);
            d = d > 0 ? t : -t;
        }
        t = (d + F(a->brake)) * (d + F(a->brake)) * lim;
        if (g * g < t) { d = d > 0 ? g : -g; F(a->side) = 0; }
        else F(a->side) = sqrtf(g * g - t);
        F(a->drive) = d;
    }

    /* Slip angles. */
    if (sqrtf(vx * vx + vz * vz + F(0x284) * F(0x284) / (FPS * FPS)) < 0.0002314815f) w = 0;
    steer = DEG2RAD * F(0x60C);
    if (vz == 0) F(0x254) = F(0x230) = F(0x234) = 0;
    else {
        float av = fabsf(vz), beta = atan2f(vx, av);
        F(0x254) = beta;
        F(0x234) = beta - atan2f(w * F(0x1D4), av);
        F(0x230) = beta + atan2f(w * F(0x1D0), av) - (vz < 0 ? -steer : steer);
    }

    /* Side force, split into turning and drag. */
    for (i = 0; i < 2; i++) {
        const Axle *a = &k_ax[i];
        float s = fabsf(F(a->slip)), sf = F(a->side), rr = F(a->roll), lat, dr;
        sf -= sf * expf(-k_side_force[tyre * 2 + i] * s);
        F(a->sforce) = sf;
        lat = 0.9f * fabsf(sf * cosf(s) - rr * sinf(s));
        dr = fabsf(sf * sinf(s) + rr * cosf(s));
        if (F(a->slip) > 0) lat = -lat;
        if (fabsf(vz) < 0.08333334f) { lat *= fabsf(vz) / 0.08333334f; dr *= fabsf(vz) / 0.08333334f; }
        F(a->lat) = lat;
        F(a->drag) = dr;
    }

    /* Acceleration, a frame's worth. */
    cf = fabsf(cosf(F(0x230) + steer));
    cr = fabsf(cosf(F(0x234)));
    fz = F(0x1A4) * sinf(steer + F(0x230)) + F(0x1A8) * sinf(F(0x230)) + F(0x1B4) * cosf(steer) + F(0x1B8) + F(0x190);
    fz = fz / (m * 2.5f) / 60.0f + w * vx;
    fx = (F(0x1A4) * cf + F(0x1A8) * cr + F(0x1B4) * sinf(steer)) / m / 60.0f - w * vz;
    inertia = 1.5f * (F(0x16C) * F(0x1D0) * F(0x1D0) + F(0x170) * F(0x1D4) * F(0x1D4));
    F(0x250) = inertia;
    wr = inertia == 0 ? 0 : (F(0x1D0) * F(0x1A4) * cf - F(0x1D4) * F(0x1A8) * cr) / 60.0f / inertia;
    F(0x28C) = F(0x290) = 0;
    F(0x294) = fz * FPS * FPS;
    F(0x244) = fx * FPS * FPS;
    F(0x240) = wr * FPS * FPS;
    w += wr;
    vx += fx;
    vz += fz;

    /* Brakes take from the speed, whichever way the car goes. */
    {
        float vy = F(0x284) / FPS;
        sp = sqrtf(vx * vx + vy * vy + vz * vz);
        if (sp > 0) {
            float k = towards0(sp, (F(0x394) + F(0x398)) / m / 60.0f) / sp;
            vx *= k; vy *= k; vz *= k;
            F(0x284) = vy * FPS;
        }
    }
    /* Then the tyres' drag and the air. */
    drag = fabsf(B(0x138) ? F(0x1C8) + F(0x1C8) : F(0x1C8) + F(0x1CC)) / 60.0f / m;
    cb = fabsf(cosf(F(0x254)));
    vz = towards0(vz, drag * cb * 0.3f);
    vx = towards0(vx, drag * (1.0f - cb));
    vz = towards0(vz, F(0x194) / m / 60.0f);

    F(0x23C) = w * FPS;
    F(0x280) = vx * FPS;
    F(0x288) = vz * FPS;
    g_eax = c;
    GCALL(sub_000D31F0);                    /* move it, walls */

    if (MEM32(MEM32(0x32C6A0u + st * 16) + MEM32(c + 0x614) * 40) != 2) {
        gpush(0); gpush(16); gpush(c);
        GCALL(sub_00045180);                /* tyre marks */
        g_esp += 12;
    }
    regs_back(r);
    gret();
    return 1;
}
