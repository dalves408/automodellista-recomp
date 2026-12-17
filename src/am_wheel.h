/**
 * Racing wheels (Logitech G25/G27/G29/G920/G923 and other SDL wheels):
 * steering, pedals, paddles, an H shifter and force feedback, on the first
 * controller. Settings (automodellista.ini [settings]): AM_WHEEL,
 * AM_WHEEL_LOCK, AM_WHEEL_RANGE, AM_WHEEL_DEADZONE, AM_WHEEL_PEDAL_DEADZONE,
 * AM_WHEEL_FFB, AM_WHEEL_CLUTCH, AM_WHEEL_TYPE, AM_WHEEL_PULSE,
 * AM_WHEEL_PULSE_MS, AM_WHEEL_AXES, AM_WHEEL_GEARS, AM_WHEEL_BUTTONS,
 * AM_WHEEL_NAME, AM_WHEEL_LOG; AM_WHEEL_SIM for testing.
 * See docs/wheels.md.
 */
#ifndef AM_WHEEL_H
#define AM_WHEEL_H

#include <stddef.h>

/* At start, after the settings are applied: hooks the wheel into the input. */
void am_wheel_install(void);

/* Once a presented frame, from the renderer: force feedback. */
void am_wheel_frame(void);

/* The F1 menu changed a wheel setting (environment set already): apply it. */
void am_wheel_settings_changed(void);

/* For the F1 menu: the wheel in use (name) and the steering the game gets,
 * -1..1. Returns 0 when no wheel is in use. */
int am_wheel_now(char *name, size_t n, double *steer);

#endif
