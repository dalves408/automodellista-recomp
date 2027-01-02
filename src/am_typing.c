/*
 * am_typing.c -- typing into the game's on-screen keyboard (a save's or a
 * car's name) with a real one.
 *
 * The game can do it by itself: its keyboard takes a USB keyboard's key code
 * and shift keys from two bytes the console's keyboard driver filled. This
 * fills them, one key a frame, while that keyboard is up. Its tables are a
 * Japanese keyboard's, so what is passed on is the key that gives the letter
 * typed, whatever the real keyboard's layout. Enter is done, Esc cancels,
 * Backspace, Delete, Home, End and the arrows edit.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <string.h>

#include "recomp/gen/recomp_types.h"
#include "am_typing.h"

#define VA_KBD    0x412410u        /* the keyboard's state: +0x22 the page of letters, +0x23 two-byte letters or not */
#define VA_KEY    0x93A4C8u        /* USB usage of the key held, 0 none */
#define VA_MODS   0x93A4CBu        /* USB modifier bits */
#define SHIFT     0x02u

static volatile LONG s_at;             /* when the keyboard last ran */
static volatile LONG s_ring[32], s_put, s_got;
static volatile LONG s_held;           /* the last key passed on, while it is down: the game repeats it */

int am_typing(void)
{
    LONG at = s_at;
    return at && (DWORD)(GetTickCount() - (DWORD)at) < 250;
}

/* The key on the game's (Japanese) keyboard for a character; *shift with Shift. 0: it has none. */
static int usage_of(int ch, int *shift)
{
    static const char PLAIN[] = "1234567890", UPPER[] = "!\"#$%&'()";
    static const struct { char c; uint8_t u, s; } SIGN[] = {
        { ' ', 0x2C, 0 }, { '-', 0x2D, 0 }, { '^', 0x2E, 0 }, { '@', 0x2F, 0 }, { '[', 0x30, 0 }, { ']', 0x32, 0 },
        { ';', 0x33, 0 }, { ':', 0x34, 0 }, { ',', 0x36, 0 }, { '.', 0x37, 0 }, { '/', 0x38, 0 }, { '\\', 0x87, 0 },
        { '=', 0x2D, 1 }, { '~', 0x2E, 1 }, { '`', 0x2F, 1 }, { '{', 0x30, 1 }, { '}', 0x32, 1 }, { '+', 0x33, 1 },
        { '*', 0x34, 1 }, { '<', 0x36, 1 }, { '>', 0x37, 1 }, { '?', 0x38, 1 }, { '_', 0x87, 1 }, { '|', 0x89, 1 } };
    const char *p;
    int i;
    *shift = 0;
    if (ch >= 'a' && ch <= 'z') return 0x04 + ch - 'a';
    if (ch >= 'A' && ch <= 'Z') { *shift = 1; return 0x04 + ch - 'A'; }
    if (ch <= 0 || ch > 126) return 0;
    if ((p = strchr(PLAIN, ch)) != NULL) return 0x1E + (int)(p - PLAIN);
    if ((p = strchr(UPPER, ch)) != NULL) { *shift = 1; return 0x1E + (int)(p - UPPER); }
    for (i = 0; i < (int)(sizeof SIGN / sizeof SIGN[0]); i++)
        if (SIGN[i].c == ch) { *shift = SIGN[i].s; return SIGN[i].u; }
    return 0;
}

static int usage_of_vk(int vk)
{
    switch (vk) {
    case VK_RETURN: return 0x28;
    case VK_ESCAPE: return 0x29;
    case VK_BACK:   return 0x2A;
    case VK_HOME:   return 0x4A;
    case VK_DELETE: return 0x4C;
    case VK_END:    return 0x4D;
    case VK_RIGHT:  return 0x4F;
    case VK_LEFT:   return 0x50;
    case VK_DOWN:   return 0x51;
    case VK_UP:     return 0x52;
    default:        return 0;
    }
}

/* A letter's key is the same in either case: bit 8 Shift, bit 9 a letter, whose case the page decides. */
void am_typing_key(int vk, int ch, int down)
{
    int shift = 0, u = usage_of_vk(vk), letter = 0;
    LONG put = s_put;
    if (!u) {
        u = usage_of(ch, &shift);
        letter = u >= 0x04 && u <= 0x1D;
    }
    if (!down) { InterlockedExchange(&s_held, 0); return; }
    if (!u || put - s_got >= 32) return;
    s_ring[put & 31] = u | shift << 8 | letter << 9;
    InterlockedExchange(&s_held, u | shift << 8 | letter << 9);
    InterlockedIncrement(&s_put);
}

/* The keyboard's frame, either of the two (am_overrides.c). */
void am_typing_frame(void (*gen)(void))
{
    static LONG last;
    uint32_t st = MEM32(VA_KBD);
    LONG k = 0;
    int fresh = !am_typing();
    LONG now = (LONG)GetTickCount();
    InterlockedExchange(&s_at, now ? now : 1);
    if (fresh) { InterlockedExchange(&s_got, s_put); InterlockedExchange(&s_held, 0); last = 0; }
    if (s_got != s_put) {
        k = s_ring[s_got & 31];
        if (last && (last & 0xFF) == (k & 0xFF) && MEM8(st + 0x55)) k = 0;    /* the same key twice: a frame without it between */
        else InterlockedIncrement(&s_got);
    } else if (last && last == s_held) k = last;
    last = k;
    if (k) {
        int shift = k >> 8 & 1;
        if (k & 0x200) {                   /* which case the page's letters have without Shift */
            uint8_t page = MEM8(st + 0x22);
            int lower = MEM8(st + 0x23) ? page == 1 || page == 4 : page != 2;
            shift = shift == lower;
        }
        MEM8(VA_KEY) = (uint8_t)k;
        MEM8(VA_MODS) = shift ? SHIFT : 0;
    }
    gen();
    if (k) { MEM8(VA_KEY) = 0; MEM8(VA_MODS) = 0; }
}
