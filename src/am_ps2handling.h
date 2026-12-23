/*
 * am_ps2handling.h -- the Japanese PlayStation 2 release's car handling, as a
 * switch (AM_HANDLING). See am_ps2handling.c.
 */
#ifndef AM_PS2HANDLING_H
#define AM_PS2HANDLING_H

/* The menu's switch (0 = US, this game's own handling). A race takes it at its start. */
void am_ps2h_set(int on);
int  am_ps2h_wanted(void);

/* The wrappers' bodies (am_overrides.c). gen: the generated function. */
void am_ps2h_car_init(void (*gen)(void));      /* 000C2DC0 */
void am_ps2h_car_move(void (*gen)(void));      /* 000D5380 */
void am_ps2h_accel_input(void (*gen)(void));   /* 000D3800 */
void am_ps2h_brake_input(void (*gen)(void));   /* 000D13A0 */
void am_ps2h_force(void);                      /* before 000CF520 */
/* These answer 1 when they did the work (guest ret included). */
int  am_ps2h_steering(void);                   /* 000D0BD0 */
int  am_ps2h_steer_max(void);                  /* 000CB0A0 */
int  am_ps2h_weight(void);                     /* 000D35F0 */
int  am_ps2h_side_brake(void);                 /* 000CBBE0 */
int  am_ps2h_accel(void);                      /* 000D5310 */
int  am_ps2h_rpm_for_speed(void);              /* 000D12A0 */
int  am_ps2h_gear_down(void);                  /* 000D5580 */

#endif
