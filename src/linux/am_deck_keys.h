/* Steam Deck, Desktop Mode: Steam's desktop layout sends keys and clicks for controller presses (A Enter, B Escape,
 * the D-pad the arrow keys, the triggers mouse clicks) while the program reads the controller too. The copies are
 * dropped here; see am_deck_keys.c. Used by the game, Config and Setup Insignia. */
#ifndef AM_DECK_KEYS_H
#define AM_DECK_KEYS_H

#include <SDL3/SDL.h>

/* 1 on a Steam Deck (AM_DECK_KEYS=1 turns the filter off, =2 turns it on anywhere, for tests) */
int am_deck_active(void);
/* a controller press (a button, or a trigger past half) at this SDL_GetTicksNS time */
void am_deck_pad_pressed(Uint64 ns);
/* For a program with controller events on: notes their presses. Returns 1 when the event is taken here (a key or
 * click held back a moment, or dropped); 0 lets it through. */
int am_deck_filter(const SDL_Event *e);
/* Delivers the held events whose wait is over and that no controller press matched. */
void am_deck_flush(void (*deliver)(const SDL_Event *e, void *ctx), void *ctx);
/* How long an event wait may last (ms): sooner while events are held. */
int am_deck_wait_ms(int normal);

#endif
