/* am_typing.h -- a real keyboard for the game's on-screen one (am_typing.c). */
#ifndef AM_TYPING_H
#define AM_TYPING_H

/* The game's on-screen keyboard is up. */
int am_typing(void);

/* A key (VK_*) went down (again, when held) or up; ch: the character it types, 0 none. */
void am_typing_key(int vk, int ch, int down);

void am_typing_frame(void (*gen)(void));

#endif
