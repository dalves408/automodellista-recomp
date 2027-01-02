/* am_autosave.h -- what is not saved yet, and saving it by itself (am_autosave.c). */
#ifndef AM_AUTOSAVE_H
#define AM_AUTOSAVE_H

/* AM_AUTOSAVE. */
void am_autosave_set(int on);

/* The player has made progress since the game was last saved or loaded. */
int am_autosave_unsaved(void);

/* Often, from the game's own thread while it draws a screen. */
void am_autosave_tick(void);

/* The game's calls that write a save and take a loaded one over (am_overrides.c). */
void am_autosave_write(void (*gen)(void));
void am_autosave_read(void (*gen)(void));
void am_autosave_loaded(void (*gen)(void));

#endif
