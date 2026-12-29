/*
 * am_gyro.c -- steering by tilting the controller, or the phone, tablet or
 * handheld the game runs on, the way a wheel is turned.
 *
 * What counts is how far the controller's left-right axis is off level, so it
 * works held flat, upright or in between and needs no centring: level is
 * straight ahead. The accelerometer gives that angle but shakes with the
 * hands; the gyroscope is steady and quick but drifts. The "up" direction is
 * turned with the gyroscope and pulled slowly to the accelerometer's. With no
 * gyroscope (cheap tablets) the accelerometer is smoothed instead.
 *
 * The result goes in as the left stick of that controller, through the
 * toolkit's pad reader, and only while a race reads its controls: the menus
 * stay still. The stick and the d-pad still work; the larger one steers.
 */
#include "am_gyro.h"

#ifdef AM_INPUT_SDL3
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdl3_pad.h"

#define PADS     4
#define DEG      57.29577951
/* The middle of the stick the game ignores: its pad reader 24%, then the steering 32 of the 127 steps left. */
#define STICK_DZ (0.24 + 0.76 * 32 / 127 + 0.002)

extern void (*g_sdl3pad_motion)(DWORD port, void *gamepad, XINPUT_GAMEPAD *x);     /* toolkit, sdl3_pad.c */
extern volatile unsigned g_am_race_ticks;                                          /* am_overrides.c: a race reads its controls */

typedef struct {
    SDL_JoystickID id;                /* the controller this is about; 0 none */
    int acc, gyro;                    /* what it has */
    int known;
    float up[3];
    Uint64 at;
} Motion;

static volatile int s_mode;
static volatile double s_full = 35, s_dead = 1;
static volatile double s_now_deg;       /* for the settings page's live test */
static volatile DWORD s_now_at;
static Motion s_m[PADS + 1];          /* the last: this device's own sensors */

/* The up direction in the controller's axes (x right, y out of its face, z to the player), a step on. */
static void step(Motion *m, const float *acc, const float *gyro, Uint64 now)
{
    float *u = m->up, n = sqrtf(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
    double dt = (double)(now - m->at) / 1e9, k;
    int i;
    if (n < 0.5f) return;                                 /* nothing read yet, or falling */
    m->at = now;
    if (!m->known || dt > 0.25) { memcpy(u, acc, sizeof m->up); m->known = 1; return; }
    if (gyro) {
        double x = u[0], y = u[1], z = u[2];
        u[0] = (float)(x - (gyro[1] * z - gyro[2] * y) * dt);
        u[1] = (float)(y - (gyro[2] * x - gyro[0] * z) * dt);
        u[2] = (float)(z - (gyro[0] * y - gyro[1] * x) * dt);
        k = dt / 0.4;
        if (fabs(n / SDL_STANDARD_GRAVITY - 1) > 0.2) k *= 0.15;     /* being shaken or moved */
    } else
        k = dt / 0.07;
    if (k > 1) k = 1;
    for (i = 0; i < 3; i++) u[i] += (float)((acc[i] - u[i]) * k);
}

/* Degrees the right side is down. */
static double tilt(const Motion *m)
{
    return atan2(-m->up[0], sqrt((double)m->up[1] * m->up[1] + (double)m->up[2] * m->up[2])) * DEG;
}

static double steer_for(double deg)
{
    double t = fabs(deg), s;
    s = t <= s_dead ? 0 : (t - s_dead) / (s_full - s_dead);
    if (s > 1) s = 1;
    return (deg < 0) != (s_mode == 2) ? -s : s;
}

#ifdef __ANDROID__
static SDL_Sensor *s_acc, *s_gyro;

static void device_close(void)
{
    if (s_acc) SDL_CloseSensor(s_acc);
    if (s_gyro) SDL_CloseSensor(s_gyro);
    s_acc = s_gyro = NULL;
    s_m[PADS].known = 0;
}

static void device_open(void)
{
    static int tried;
    SDL_SensorID *ids;
    int i, n = 0;
    if (s_acc || tried) return;
    if (!SDL_InitSubSystem(SDL_INIT_SENSOR)) { tried = 1; fprintf(stderr, "  [GYRO] no sensors: %s\n", SDL_GetError()); return; }
    ids = SDL_GetSensors(&n);
    for (i = 0; ids && i < n; i++) {
        SDL_SensorType t = SDL_GetSensorTypeForID(ids[i]);
        if (t == SDL_SENSOR_ACCEL && !s_acc) s_acc = SDL_OpenSensor(ids[i]);
        if (t == SDL_SENSOR_GYRO && !s_gyro) s_gyro = SDL_OpenSensor(ids[i]);
    }
    SDL_free(ids);
    if (!s_acc) tried = 1;
    fprintf(stderr, "  [GYRO] this device: %s\n", !s_acc ? "no accelerometer, no tilt steering" : s_gyro ? "accelerometer and gyroscope" : "accelerometer only");
}

/* The device's axes to the screen's, as the picture is turned now. On Android SDL's "current orientation" is just
 * the rotation from however the device is naturally held (0 PORTRAIT, 90 LANDSCAPE, 180 and 270 the _FLIPPED ones),
 * on a handheld that is landscape by nature too. */
static void to_screen(float *v)
{
    float x = v[0], y = v[1];
    switch (SDL_GetCurrentDisplayOrientation(SDL_GetPrimaryDisplay())) {
    case SDL_ORIENTATION_LANDSCAPE:         v[0] = -y; v[1] = x; break;
    case SDL_ORIENTATION_PORTRAIT_FLIPPED:  v[0] = -x; v[1] = -y; break;
    case SDL_ORIENTATION_LANDSCAPE_FLIPPED: v[0] = y; v[1] = -x; break;
    default: break;
    }
}

static int device_tilt(double *deg, Uint64 now)
{
    float a[3] = { 0 }, g[3] = { 0 };
    int gyro;
    device_open();
    if (!s_acc) return 0;
    SDL_UpdateSensors();
    if (!SDL_GetSensorData(s_acc, a, 3)) return 0;
    gyro = s_gyro && SDL_GetSensorData(s_gyro, g, 3);
    to_screen(a); to_screen(g);
    step(&s_m[PADS], a, gyro ? g : NULL, now);
    *deg = tilt(&s_m[PADS]);
    return s_m[PADS].known;
}
#endif

/* The controller's own sensors: on while tilt steering is. */
static int pad_tilt(DWORD port, SDL_Gamepad *pad, double *deg, Uint64 now)
{
    Motion *m = &s_m[port];
    float a[3], g[3];
    if (m->id != SDL_GetGamepadID(pad)) {
        memset(m, 0, sizeof *m);
        m->id = SDL_GetGamepadID(pad);
        m->acc = SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL) && SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_ACCEL, true);
        m->gyro = m->acc && SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO) && SDL_SetGamepadSensorEnabled(pad, SDL_SENSOR_GYRO, true);
        fprintf(stderr, "  [GYRO] controller %d: %s\n", (int)port + 1,
                !m->acc ? "no motion sensors" : m->gyro ? "accelerometer and gyroscope" : "accelerometer only");
    }
    if (!m->acc || !SDL_GetGamepadSensorData(pad, SDL_SENSOR_ACCEL, a, 3)) return 0;
    step(m, a, m->gyro && SDL_GetGamepadSensorData(pad, SDL_SENSOR_GYRO, g, 3) ? g : NULL, now);
    *deg = tilt(m);
    return m->known;
}

/* AM_GYRO_SIM: a file with the tilt in degrees, for a test without a hand to tilt it. */
static int sim_tilt(double *deg, Uint64 now)
{
    static const char *path;
    static int looked;
    static Uint64 at;
    static double v;
    FILE *f;
    if (!looked) { looked = 1; path = getenv("AM_GYRO_SIM"); }
    if (!path || !*path) return 0;
    if (now - at > 50000000) {
        at = now;
        if ((f = fopen(path, "r")) != NULL) { if (fscanf(f, "%lf", &v) != 1) v = 0; fclose(f); }
    }
    *deg = v;
    return 1;
}

/* From the pad reader, its lock held. gamepad NULL: only on-screen controls. */
static void motion(DWORD port, void *gamepad, XINPUT_GAMEPAD *x)
{
    static unsigned ticks;
    static Uint64 raced;
    Uint64 now = SDL_GetTicksNS();
    double deg = 0, s;
    int have;
    if (port >= PADS) return;
    if (!s_mode) {
        if (gamepad && s_m[port].id) {
            if (s_m[port].acc) SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, false);
            if (s_m[port].gyro) SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, false);
        }
        s_m[port].id = 0;
#ifdef __ANDROID__
        if (port == 0) device_close();
#endif
        return;
    }
    have = port == 0 && sim_tilt(&deg, now);
    if (!have && gamepad) have = pad_tilt(port, gamepad, &deg, now);
#ifdef __ANDROID__
    if (port == 0) { if (have) device_close(); else have = device_tilt(&deg, now); }
#endif
    if (have && port == 0) { s_now_deg = deg; s_now_at = GetTickCount() | 1; }
    if (ticks != g_am_race_ticks) { ticks = g_am_race_ticks; raced = now; }
    if (!have || !raced || now - raced > 100000000) return;          /* only while a race reads its controls */
    s = steer_for(deg);
    if (s == 0) return;
    s = s < 0 ? -(STICK_DZ + (1 - STICK_DZ) * -s) : STICK_DZ + (1 - STICK_DZ) * s;
    if (fabs(s) * 32767 > abs(x->sThumbLX)) { x->sThumbLX = (SHORT)(s * 32767); x->sThumbLY = 0; }
}

int am_gyro_now(double *deg, double *steer)
{
    DWORD at = s_now_at;
    if (!s_mode || !at || (LONG)(GetTickCount() - at) > 300) return 0;      /* at may be 1 ahead */
    *deg = s_now_deg;
    *steer = steer_for(*deg);
    return 1;
}

void am_gyro_set(int mode, double full, double dead)
{
    s_full = full > dead + 1 ? full : dead + 1;
    s_dead = dead;
    if (mode != s_mode) fprintf(stderr, "  [GYRO] tilt steering %s, full lock at %.0f degrees\n", mode ? mode == 2 ? "reversed" : "on" : "off", s_full);
    s_mode = mode;
    if (mode && getenv("AM_GYRO_SIM")) {      /* the test: a controller to read, when none is plugged in */
        static SDL_JoystickID sim;
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        d.name = "AM_GYRO_SIM";
        if (!sim && SDL_InitSubSystem(SDL_INIT_GAMEPAD) && !SDL_HasGamepad()) sim = SDL_AttachVirtualJoystick(&d);
    }
    if (mode) g_sdl3pad_motion = motion;      /* stays: off, it lets the sensors go */
}
#else
int am_gyro_now(double *deg, double *steer) { (void)deg; (void)steer; return 0; }
void am_gyro_set(int mode, double full, double dead) { (void)mode; (void)full; (void)dead; }
#endif
