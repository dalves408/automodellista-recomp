/**
 * A controller's triggers as analog accelerator and brake (AM_TRIGGERS=drive;
 * shift, the default, leaves the game's own controls). See am_triggers.c.
 */
#ifndef AM_TRIGGERS_H
#define AM_TRIGGERS_H

#include <stdint.h>

void am_triggers_set(int on);

/* 000E6910's body (am_overrides.c): buttons to what they do in a race. */
void am_triggers_map(void (*gen)(void));

/* The pedal a car's controller record (its +6D4) has from a trigger, 0..1;
 * 0 when the trigger is let go, the option is off or the controls are locked. */
double am_triggers_pedal(uint32_t pad, int brake);

#endif
