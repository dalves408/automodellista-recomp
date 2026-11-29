/*
 * am_netmenu.c -- the main menu's "network" level: Xbox Live or System Link.
 *
 * The Japanese release asks how to connect after "Xbox Live" (broadband,
 * dial-up); the US one goes straight on, but the level is all still there: the
 * second-level list the arcade and VJ & theater items use (state 7,
 * sub_000F1D40), two entries for item 3 (0x393D74), the "network" title, and
 * state 9's Xbox Live case (sub_000F0E40), which goes on to the same Xbox Live
 * mode (state 0xB, 0x393DC4[3]) the US path reaches through state 0xA.
 *
 * Here "Xbox Live" opens that level, its two entries are Xbox Live and System
 * Link (the renderer draws their labels, d3d11_backend.c), and the choice sets
 * am_lan's mode. The main menu's "Xbox Live" reads "network" (the renderer
 * too). Each entry's help, and the main menu item's, is two lines of our own,
 * in a copy of the language's help table with two entries more.
 *
 * The menu's state block is MEM32(0x918DA0): +1 the state, +0x3A the item,
 * +0x53 the second-level cursor, +0x48 a transition timer, +0x30 a mode word;
 * 0x8F2A80 the menu's flags; 0x93A47C the help table, 0x89B324 the help shown.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp/gen/recomp_types.h"

uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);
recomp_func_t recomp_lookup(uint32_t xbox_va);
void am_lan_set_mode(int lan);
int am_lan_on(void);

#define MENU            MEM32(0x918DA0)
#define LIVE_UI         0x80BFB4u   /* the Xbox Live screens' object; +0x341C its screen, +0x341D the step */
#define ITEM_LIVE       3
#define ST_SECOND       7           /* the second-level list */
#define ST_CHOSEN       9           /* a second-level entry chosen */
#define ST_LIVE         0xAu        /* the US path into Xbox Live */
#define HELP_TABLE      0x93A47Cu
#define HELP_SHOWN      0x89B324u
#define HELP_ENTRIES    0x168u      /* the game's help ids: 0..0x167 */
#define HELP_LIVE       HELP_ENTRIES          /* ours: Xbox Live, then System Link */
#define VA_LIST_START   0x00032D80u /* what arcade and VJ & theater call to open their list */
#define FAKE_RETURN     0xFFFF0000u

static int on(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("AM_NETWORK_MENU");
        v = !(e && e[0] == '0');
    }
    return v;
}

static uint32_t galloc(uint32_t size)
{
    uint32_t va = xbox_HeapAlloc(size, 16), i;
    for (i = 0; va && i < size; i++) MEM8(va + i) = 0;
    return va;
}

static void gcall0(uint32_t va)
{
    recomp_func_t f = recomp_lookup(va);
    uint32_t esp = g_esp;
    if (!f) return;
    g_esp -= 4; MEM32(g_esp) = FAKE_RETURN;
    f();
    g_esp = esp;
}

static uint32_t gstr(const char *s)
{
    uint32_t n = (uint32_t)strlen(s) + 1, va = galloc(n), i;
    for (i = 0; va && i < n; i++) MEM8(va + i) = (uint8_t)s[i];
    return va;
}

/* An entry: up to three line pointers, then 0. */
static uint32_t help_entry(const char *l1, const char *l2)
{
    uint32_t e = galloc(16);
    if (!e) return 0;
    MEM32(e) = gstr(l1);
    MEM32(e + 4) = l2 ? gstr(l2) : 0;
    return e;
}

/* The language's table, copied once per table with our two entries after the
 * game's; the game sets its own again when the language changes. */
static void help_install(void)
{
    static uint32_t orig, copy, live, link, net;
    uint32_t cur = MEM32(HELP_TABLE), i;
    if (!cur || cur == copy) return;
    if (!live) {
        live = help_entry("Race and talk with players around", "the world on Xbox Live.");
        link = help_entry("Race other players on your local", "network with System Link.");
        net = help_entry("Race online with Xbox Live, or on", "your local network with System Link.");
    }
    copy = galloc(4 * (HELP_ENTRIES + 2));
    if (!copy || !live || !link || !net) return;
    orig = cur;
    for (i = 0; i < HELP_ENTRIES; i++) MEM32(copy + 4 * i) = MEM32(orig + 4 * i);
    MEM32(copy + 4 * (ITEM_LIVE + 1)) = net;        /* the main menu's "network" (its help is the item + 1) */
    MEM32(copy + 4 * HELP_LIVE) = live;
    MEM32(copy + 4 * (HELP_LIVE + 1)) = link;
    MEM32(HELP_TABLE) = copy;
}

/* After the main menu's frame (sub_000F19D0): "Xbox Live" opens its network
 * level, as VJ & theater opens its own. */
void am_netmenu_main(void)
{
    uint32_t m = MENU;
    if (on()) help_install();
    if (!on() || !m || MEM8(m + 1) != ST_LIVE || MEM8(m + 0x3A) != ITEM_LIVE) return;
    MEM8(m + 1) = ST_SECOND;
    MEM32(m + 0x30) = MEM16(0x393D7Cu + 2 * ITEM_LIVE);
    MEM8(m + 0x48) = 0x2D;
    MEM8(m + 0x53) = 0;
    MEM32(0x8F2A80) = (MEM32(0x8F2A80) | 2u) & ~4u;
    gcall0(VA_LIST_START);
}

/* After the second level's frame (sub_000F1D40): our help for the network level's entries. */
void am_netmenu_second(void)
{
    uint32_t m = MENU;
    if (!on() || !m || MEM8(m + 0x3A) != ITEM_LIVE) return;
    help_install();
    if (MEM32(HELP_TABLE) && MEM8(m + 1) == ST_SECOND)
        MEM16(HELP_SHOWN) = (uint16_t)(HELP_LIVE + (MEM8(m + 0x53) ? 1 : 0));
}

/* Before an entry is acted on (sub_000F0E40): Xbox Live (0) or System Link (1). */
void am_netmenu_chosen(void)
{
    uint32_t m = MENU;
    if (on() && m && MEM8(m + 1) == ST_CHOSEN && MEM8(m + 0x3A) == ITEM_LIVE)
        am_lan_set_mode(MEM8(m + 0x53) == 1);
}

/* The Xbox Live mode (sub_00097A30, each frame): its screen is +3 of the menu
 * block (the table at 0x381394). */
void am_netmenu_live(void)
{
    static uint32_t last = 0xFFFFFFFFu;
    uint32_t m = MENU, o = MEM32(LIVE_UI), now;
    if (!m) return;
    /* the screen (+3), its step (+4), the Xbox Live UI's screen and step */
    now = (uint32_t)MEM8(m + 3) << 24 | (uint32_t)MEM8(m + 4) << 16 |
          (o ? (uint32_t)MEM8(o + 0x341C) << 8 | MEM8(o + 0x341D) : 0xFFFFu);
    /* System Link has no Xbox Live warning: on the warning screen (1), before
     * its first step opens the box (step 0) or while it waits for A (step 1),
     * A's own path: step 3, the menu flag 8, and a short timer to the sign-in. */
    if (am_lan_on() && MEM8(m + 3) == 1 && MEM8(m + 4) <= 1) {
        MEM8(m + 4) = 3;
        MEM32(0x8F2A80) |= 8;
        MEM8(m + 0x48) = 2;
        fprintf(stderr, "[NETMENU] System Link: no Xbox Live warning\n");
    }
    if (now != last) {
        fprintf(stderr, "[NETMENU] Xbox Live screen %u step %u, UI %u.%u\n", now >> 24, (now >> 16) & 0xFF,
                (now >> 8) & 0xFF, now & 0xFF);
        last = now;
    }
}
