/*
 * Linux: the renderer's helpers that are still Windows-only. Each is a
 * no-op until it is ported; the renderer works without them.
 */
#include <windows.h>
#include <stdint.h>
#include <stddef.h>

/* am_hitch.c: AM_HITCH frame-time logging. */
void am_hitch_flip_thread(void) {}
void am_hitch_report(LONGLONG from, LONGLONG to, double ms) { (void)from; (void)to; (void)ms; }
