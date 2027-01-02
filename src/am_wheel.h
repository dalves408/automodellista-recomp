/**
 * Racing wheels (Logitech G25/G27/G29/G920/G923 and other SDL wheels):
 * steering, pedals, paddles, an H shifter and force feedback, on the first
 * controller. Settings (automodellista.ini [settings]): AM_WHEEL,
 * AM_WHEEL_LOCK, AM_WHEEL_RANGE, AM_WHEEL_DEADZONE, AM_WHEEL_PEDAL_DEADZONE,
 * AM_WHEEL_FFB, AM_WHEEL_CLUTCH, AM_WHEEL_TYPE, AM_WHEEL_PULSE,
 * AM_WHEEL_PULSE_MS, AM_WHEEL_AXES, AM_WHEEL_GEARS, AM_WHEEL_BUTTONS,
 * AM_WHEEL_NAME, AM_WHEEL_DEVICE, AM_WHEEL_PEDALS, AM_WHEEL_FORCES,
 * AM_WHEEL_SHAKE, AM_WHEEL_LOG; AM_WHEEL_SIM for testing.
 * See docs/wheels.md.
 */
#ifndef AM_WHEEL_H
#define AM_WHEEL_H

#include <stddef.h>
#include "am_wheelui.h"

/* At start, after the settings are applied: hooks the wheel into the input. */
void am_wheel_install(void);

/* Once a presented frame, from the renderer: force feedback. */
void am_wheel_frame(void);

/* The F1 menu changed a wheel setting (environment set already): apply it. */
void am_wheel_settings_changed(void);

/* For the F1 menu: the wheel in use (name) and the steering the game gets,
 * -1..1. Returns 0 when no wheel is in use. */
int am_wheel_now(char *name, size_t n, double *steer);

/* For the Japanese handling (am_ps2handling.c): the wheel as last read, steering
 * -1..1 (right +) and the pedals 0..1. Returns 0 when no wheel is in use. */
int am_wheel_drive(double *steer, double *gas, double *brake);

/* The car this PC's first controller drives, each frame it moves (its address
 * in the game's memory): in a network race it need not be the first car. */
void am_wheel_game_car(unsigned int car);

/* The PS2 game's force feedback, each frame of a race with the Japanese
 * handling: the car's speed, its shake (0-7, -1 none), whether that is only the
 * engine's knock, and how far the revs are into where it knocks (0-1). */
void am_wheel_force(float kmh, int shake, int knock, float revs, float rpm);

/* Each frame the player drives, with either handling: not in a menu, a pause or a replay. */
void am_wheel_racing(void);

/* With the Japanese handling: its own steering curve (AM_WHEEL_CURVE=original,
 * the default), its own pedal travel (AM_WHEEL_PEDALS=original, the default). */
int am_wheel_ps2_curve(void);
int am_wheel_ps2_pedals(void);

/* The wheel's d-pad, ok, emergency brake, start and horn as XINPUT button bits, for the F1 menu. */
unsigned am_wheel_menu_bits(void);

/* The wheel for the F1 menu's pages; NULL when racing wheels are off. */
const AmWheelUi *am_wheel_ui(void);

#endif
