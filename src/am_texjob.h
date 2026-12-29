/*
 * am_texjob.h -- the TEXTURES page (Config's and the game's F1 menu): runs the
 * texture pack installer and keeps what it reports. On Windows the installer is
 * am_texture_download.exe beside the program; on Linux it is the AppImage's
 * Setup (AppRun --get-textures, AM_APPRUN); on Android the app's own
 * TextureJob.java. Each gives the same lines (the programs on stdout):
 *
 *   state none|older|current <bytes to download> <revision>
 *   progress <0..1000 or -1> <what it is doing>
 *   error <why>
 *   done
 */
#ifndef AM_TEXJOB_H
#define AM_TEXJOB_H

#include "am_menu.h"

/* Looks at the textures folder (in the background). */
void am_texjob_init(void);
void am_texjob_info(AmTexInfo *t);
/* The page's button: start the download / update, or stop it. */
void am_texjob_go(void);
/* Something is running (Config repaints while it is). */
int  am_texjob_busy(void);
/* Config is closing or starting the game: stop a download (what came is kept). */
void am_texjob_shutdown(void);
/* Called on the job's thread when a pack has just been installed (the game: am_texpack_reload); NULL: nobody. */
extern void (*am_texjob_installed)(void);
/* Android: TextureJob.java's lines, and its end (am_android.c). */
void am_texjob_line(char *line);
void am_texjob_end(int ok);

#endif
