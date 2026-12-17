/*
 * Linux: what the Windows-only source files would provide, until each is
 * ported. Every entry says what it stands in for.
 */
#include <stdint.h>
#include <stddef.h>


#ifndef AM_HAVE_RENDERER
/* am_overlay.c (Esc and F1 menus), when the build has no GPU renderer:
 * AM_UNLOCK_ALL from the environment. */
#include <stdlib.h>
int am_unlock_all(void) { const char *e = getenv("AM_UNLOCK_ALL"); return e && e[0] == '1'; }
#endif

#ifndef AM_HAVE_RENDERER
/* d3d11_backend.c, when the build has no GPU renderer (AM_VULKAN=OFF). */
float am_hor_pad(void) { return 0.0f; }
float am_hor_crop(void) { return 0.0f; }
float am_d3d11_wide_aspect(void) { return 0.0f; }
void am_d3d11_proj_note(float sx, int wide) { (void)sx; (void)wide; }
void am_d3d11_depth_note(float q, float n, int wide) { (void)q; (void)n; (void)wide; }
void am_d3d11_register(void) {}
#endif
