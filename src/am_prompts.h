/* am_prompts.h -- the button symbols the game shows, matching what the player holds (am_prompts.c). */
#pragma once
#include <stdint.h>
#include "am_config.h"

/* The setting (AM_PROMPTS), as its index; the keys now bound. */
void am_prompts_choice(int index);
void am_prompts_keys(const AmKeyMap *m);
typedef struct { char s[11][8]; } AmPromptWheel;   /* by AM_PB_*: the wheel's input for it, "" none (am_ui_prompt's key) */
void am_prompts_wheel(const AmPromptWheel *w);
void am_prompts_swap(int swap);       /* AM_SWAP_BUTTONS: bit 0 A with B, bit 1 X with Y, on controllers */

/* A handheld's own controller in its Nintendo layout (Retroid "Retro", Mangmi "Switch"), told apart from the SDL_GamepadTypes: laid out as a
 * Nintendo one, and the game's A is the button marked A, on the right. */
#define AM_PAD_RETRO 100

/* What was last used: a controller (an SDL_GamepadType, or the above), the keyboard or a racing wheel, the on-screen controls. */
void am_prompts_used_pad(int sdl_type);
void am_prompts_pad_style(int sdl_type);      /* the same controller, now of this kind; not a press */
void am_prompts_used_keys(void);
void am_prompts_used_wheel(void);
void am_prompts_used_touch(void);

int  am_prompts_now(void);            /* the symbols to show: AM_P_* (am_ui.h) */
int  am_prompts_pad(void);            /* the same for a controller, whatever is in use */

int  am_prompts_swapped(void);        /* the swap, as far as it holds for the symbols shown */

/* Draws the symbols for the game's pictures when they are due (the menu overlay's thread). */
void am_prompts_tick(void);

/* The game's 256x256 or 128x128 picture with this hash has button symbols in it: its number + 1, else 0. */
int  am_prompts_atlas(uint64_t hash);
/* Changes with the symbols; 0: the game's own are right. */
int  am_prompts_version(void);
/* Each symbol of a picture, AM_PROMPT_SCALE times the game's size, straight alpha: put() once a symbol. Returns the
 * version they are. */
#define AM_PROMPT_SCALE 4
int  am_prompts_each(int atlas, void (*put)(void *ctx, int x, int y, int w, int h, const uint32_t *px), void *ctx);
