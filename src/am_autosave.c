/*
 * am_autosave.c -- what is not saved yet, and saving it by itself.
 *
 * The game saves only when told to, on its save/load page. What it saves is
 * nine blocks of its memory, copied into one file (sub_000E8880), with the
 * date and the time played. A copy of those blocks from the last save or load
 * tells whether anything changed since: the quit prompt then says so
 * (am_overlay.c), and with AM_AUTOSAVE=on the file last saved or loaded is
 * written again, by the game's own two calls, once the player is back in a
 * menu. Without such a file (a new game) there is nothing to write over, and
 * the first save stays the player's.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp/gen/recomp_types.h"
#include "am_autosave.h"

extern void sub_00012C00(void);          /* (slot, name, data, size): writes the file; 0 done */
extern void sub_000E8880(void);          /* the blocks into the buffer at VA_BUF */
extern void sub_00102320(void);          /* (size): memory from the game's heap */
extern void sub_00102340(void);          /* (&mark) */
extern void sub_00102360(void);          /* (&mark): gives back what was taken since */
extern int nvlink_peer_recent(unsigned ms);
extern int nat_live_recent(unsigned ms);

#define VA_MENU   0x918DA0u              /* the menus' state block; +0x30 the screen */
#define VA_BUF    0x899D10u
#define VA_BUSY   0x428DF8u              /* a save call is going on */
#define SAVE_SIZE 0x31A30u

static const struct { uint32_t va, n; } BLOCK[] = {
    { 0x918060, 0x50 }, { 0x918CC0, 0x30 }, { 0x918DC0, 0xF78 }, { 0x89B2E0, 0x14 }, { 0x904F60, 0xCD00 },
    { 0x919D40, 0x13380 }, { 0x8D21A0, 0x704 }, { 0x9181C0, 0xAA0 }, { 0x911D00, 0x10 } };
#define BLOCKS  ((int)(sizeof BLOCK / sizeof BLOCK[0]))
#define BYTES   0x22240u

/* Not progress: the date of the save, the time played. */
static const struct { uint32_t va, n; } SKIP[] = { { 0x8D2202, 4 }, { 0x8D2810, 4 } };

static uint8_t s_was[BYTES], s_now[BYTES], s_last[BYTES];
static int s_have_was, s_have_last, s_file;
static uint32_t s_slot;
static char s_name[32];
static struct { uint32_t slot; char name[32]; } s_read;     /* the save last read, loaded or not */
static volatile LONG s_on, s_unsaved;
static DWORD s_changed_at, s_failed_at;

void am_autosave_set(int on) { InterlockedExchange(&s_on, on); }
int am_autosave_unsaved(void) { return (int)s_unsaved; }

static void take(uint8_t *to)
{
    int i, k;
    for (i = 0; i < BLOCKS; i++) {
        memcpy(to, (const void *)&MEM8(BLOCK[i].va), BLOCK[i].n);
        for (k = 0; k < (int)(sizeof SKIP / sizeof SKIP[0]); k++)
            if (SKIP[k].va >= BLOCK[i].va && SKIP[k].va < BLOCK[i].va + BLOCK[i].n) memset(to + (SKIP[k].va - BLOCK[i].va), 0, SKIP[k].n);
        to += BLOCK[i].n;
    }
}

/* AM_SAVE_TRACE=1: where the saved blocks changed. */
static void trace(const uint8_t *a, const uint8_t *b)
{
    static int on = -1;
    uint32_t at = 0, i;
    int k, n = 0;
    if (on < 0) { const char *e = getenv("AM_SAVE_TRACE"); on = e && e[0] == '1'; }
    if (!on) return;
    fprintf(stderr, "[SAVE] screen %X changed:", MEM32(MEM32(VA_MENU) + 0x30));
    for (k = 0; k < BLOCKS; k++)
        for (i = 0; i < BLOCK[k].n; i++, at++)
            if (a[at] != b[at] && n++ < 24) fprintf(stderr, " %06X:%02X>%02X", BLOCK[k].va + i, a[at], b[at]);
    fprintf(stderr, " (%d bytes)\n", n);
}

static void saved_now(void)
{
    take(s_was);
    s_have_was = 1;
    s_have_last = 0;
    InterlockedExchange(&s_unsaved, 0);
}

static void name_copy(char *to, uint32_t name)
{
    int i;
    for (i = 0; i < (int)sizeof s_name - 1 && MEM8(name + i); i++) to[i] = (char)MEM8(name + i);
    to[i] = 0;
}

void am_autosave_write(void (*gen)(void))
{
    uint32_t slot = MEM32(g_esp + 4), name = MEM32(g_esp + 8), size = MEM32(g_esp + 16);
    gen();
    if (size == SAVE_SIZE && MEM8(name) == 'G' && g_eax == 0) {      /* 'G': the game tells its own file by it, too */
        s_slot = slot;
        name_copy(s_name, name);
        s_file = 1;
        saved_now();
    }
}

/* (slot, name, data, size, 1). The game has two pages that load, each with the name in a place of its own. */
void am_autosave_read(void (*gen)(void))
{
    uint32_t slot = MEM32(g_esp + 4), name = MEM32(g_esp + 8);
    if (MEM8(name) == 'G') { s_read.slot = slot; name_copy(s_read.name, name); }
    gen();
}

/* What was read goes into the game's memory: it is the save in use from here on. */
void am_autosave_loaded(void (*gen)(void))
{
    gen();
    s_slot = s_read.slot;
    memcpy(s_name, s_read.name, sizeof s_name);
    s_file = s_name[0] != 0;
    saved_now();
}

static uint32_t call(void (*f)(void), int n, const uint32_t *args)
{
    uint32_t esp = g_esp;
    while (n) { g_esp -= 4; MEM32(g_esp) = args[--n]; }
    g_esp -= 4; MEM32(g_esp) = 0;
    g_seh_ebp = g_ebp;
    f();
    g_esp = esp;
    return g_eax;
}

static uint32_t s_why;                     /* what the game's save call gave back; 1 no memory */

static int save_it(void)
{
    uint32_t r[7] = { g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_ebp }, seh = g_seh_ebp, esp = g_esp;
    uint32_t mark, name, data, was = MEM32(VA_BUF), a[4];
    int ok = 0;
    s_why = 1;
    g_esp = (g_esp - 64) & ~15u;
    mark = g_esp; name = g_esp + 16;
    MEM32(mark) = 0;
    memcpy((void *)&MEM8(name), s_name, sizeof s_name);
    call(sub_00102340, 1, &mark);
    a[0] = SAVE_SIZE;
    if ((data = call(sub_00102320, 1, a)) != 0) {
        memset((void *)&MEM8(data), 0, SAVE_SIZE);
        MEM32(VA_BUF) = data;
        call(sub_000E8880, 0, NULL);
        MEM32(VA_BUF) = was;
        a[0] = s_slot; a[1] = name; a[2] = data; a[3] = SAVE_SIZE;
        ok = (s_why = call(sub_00012C00, 4, a)) == 0;
    }
    call(sub_00102360, 1, &mark);
    g_eax = r[0]; g_ecx = r[1]; g_edx = r[2]; g_ebx = r[3]; g_esi = r[4]; g_edi = r[5]; g_ebp = r[6];
    g_seh_ebp = seh; g_esp = esp;
    return ok;
}

/* In a menu, not in a race (loading, running, paused, its results) or a replay. */
static int in_menu(void)
{
    uint32_t st = MEM32(MEM32(VA_MENU) + 0x30);
    return st && !(st >= 0x1C && st <= 0x1F) && st != 0x7C && st != 0xAE && st != 0x81;
}

void am_autosave_tick(void)
{
    static DWORD next;
    DWORD now = GetTickCount();
    if ((int)(now - next) < 0 || !MEM32(VA_MENU)) return;
    next = now + 500;
    if (!s_have_was) {                    /* a new game: from the main menu on */
        if (MEM32(MEM32(VA_MENU) + 0x30) == 0x15) saved_now();
        return;
    }
    take(s_now);
    if (!s_have_last || memcmp(s_last, s_now, BYTES)) {
        trace(s_have_last ? s_last : s_was, s_now);
        memcpy(s_last, s_now, BYTES);
        s_have_last = 1;
        s_changed_at = now;
    }
    InterlockedExchange(&s_unsaved, memcmp(s_was, s_now, BYTES) != 0);
    if (!s_on || !s_unsaved || !s_file || now - s_changed_at < 1000 || (s_failed_at && now - s_failed_at < 60000)) return;
    if (!in_menu() || MEM32(VA_BUSY) || nat_live_recent(10000) || nvlink_peer_recent(5000)) return;
    if (save_it()) { s_failed_at = 0; fprintf(stderr, "[SAVE] saved by itself: %s\n", s_name); }
    else { s_failed_at = now ? now : 1; fprintf(stderr, "[SAVE] could not save by itself: %s, slot %u, error %d\n", s_name, s_slot, (int)s_why); }
}
