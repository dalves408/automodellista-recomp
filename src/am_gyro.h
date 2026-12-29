/**
 * Steering by tilting the controller or the handheld (AM_GYRO, AM_GYRO_SENS,
 * AM_GYRO_DEADZONE; AM_GYRO_SIM for testing). See am_gyro.c.
 */
#ifndef AM_GYRO_H
#define AM_GYRO_H

/* mode: 0 off, 1 on, 2 the other way round. full: the tilt for full lock, dead: the part at the centre
 * that does nothing, both in degrees. */
void am_gyro_set(int mode, double full, double dead);
/* For the settings page's live test: the first controller's (or this device's) tilt now, degrees to the right, and
 * the steering it gives, -1..1. 0: nothing with motion sensors is read. */
int am_gyro_now(double *deg, double *steer);

#endif
