/*
 * am_lan.c -- System Link: LAN races through the game's own Xbox Live mode.
 *
 * Auto Modellista has no System Link mode; its network races are Xbox Live.
 * They run peer to peer through XNet, which the toolkit already carries
 * between PCs (nvnet_link.c), so only the Xbox Live services are answered
 * here instead of by a server: signing in, the matchmaking that finds a race,
 * and friends, presence and stats (empty). docs/system-link.md has the map
 * of the library this replaces (XDK 5558 XOnline) and how it was found.
 *
 * The game calls the library through its public API stubs (0x27FA00..);
 * am_overrides.c replaces the ones used here and calls in. Each am_lan_*
 * returns 0 when System Link is off or the call is not ours, and the stub's
 * generated body then runs as before.
 *
 * Stage 1, signing in:
 *   XOnlineGetUsers      the drive's accounts as before (an Insignia gamertag
 *                        signs in with its own name); with none, one LAN
 *                        profile named AM_SYSLINK_NAME
 *   XOnlineLogon         a local task: XOnlineTaskContinue answers it with
 *                        XONLINE_S_LOGON_CONNECTION_ESTABLISHED at once
 *   XOnlineGetLogonUsers the users the game signed in, each with hr 0
 *   XOnlineGetServiceInfo every service there
 *
 * AM_SYSLINK=1 turns it on (for now, until the main menu has its own entry).
 */
#define _CRT_RAND_S                 /* rand_s: the LAN profile's id */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_config.h"
#include "recomp/gen/recomp_types.h"
#include "am_ps2handling.h"

uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);

#define USER_SIZE    0x70u          /* XONLINE_USER: the drive's 0x6C-byte record, then hr */
#define USER_XUID    0x00u
#define USER_TAG     0x0Cu          /* gamertag, 16 bytes */
#define USER_HR      0x6Cu
#define MAX_LOGON    4u

#define S_LOGON_OK   0x001510F0u    /* XONLINE_S_LOGON_CONNECTION_ESTABLISHED: the game then reads the users (0x1512F0 leads to its "new message" screen) */

/* Local tasks: handles no real task has (the library's are guest heap addresses). */
#define TASK_BASE    0xFEED0000u
#define TASK_MAX     64u
#define SEARCH_MS    1500u          /* how long a LAN search runs */
static uint32_t s_task_result[TASK_MAX];
static int      s_task_used[TASK_MAX];
static DWORD    s_task_due[TASK_MAX];   /* nonzero: running until this tick (a search takes a moment, as on Live) */

static uint32_t s_logon_users;      /* guest: MAX_LOGON users the game signed in */

/* System Link: chosen in the main menu's network level (am_netmenu.c), or
 * always with AM_SYSLINK=1. Set before the Xbox Live mode starts and kept for
 * that visit. */
static int s_mode;

void am_lan_set_mode(int lan)
{
    if (lan != s_mode)
        fprintf(stderr, "[LAN] %s\n", lan ? "System Link chosen: Xbox Live sign-in and matchmaking answered on the LAN"
                                         : "Xbox Live chosen");
#ifdef __ANDROID__
    extern void am_android_link_play(int on);
    am_android_link_play(lan);                  /* Wi-Fi as games on the network need it */
#endif
    s_mode = lan;
}

int am_lan_on(void)
{
    static int env = -1;
    if (env < 0) {
        const char *e = getenv("AM_SYSLINK");
        env = e && e[0] == '1';
        if (env) fprintf(stderr, "[LAN] System Link on (AM_SYSLINK=1): Xbox Live sign-in and matchmaking answered on the LAN\n");
    }
    return env || s_mode;
}

static uint32_t galloc(uint32_t size)
{
    uint32_t va = xbox_HeapAlloc(size, 16), i;
    for (i = 0; va && i < size; i++) MEM8(va + i) = 0;
    return va;
}

static uint32_t task_new(uint32_t result)
{
    uint32_t i;
    for (i = 0; i < TASK_MAX; i++)
        if (!s_task_used[i]) {
            s_task_used[i] = 1;
            s_task_result[i] = result;
            s_task_due[i] = 0;
            return TASK_BASE + i;
        }
    return 0;
}

static int task_ours(uint32_t h)
{
    return h >= TASK_BASE && h < TASK_BASE + TASK_MAX && s_task_used[h - TASK_BASE];
}

/* ---- System Link names ---------------------------------------------------
 *
 * Players pick a System Link name from a list in the game's own sign-in screen
 * (XOnlineGetUsers), never an Xbox Live account: SaveData\syslink_names.txt,
 * one name a line, up to NAMES_MAX, then a "New name" entry. Signing in with
 * "New name" opens the game's keyboard (the one garage life and the Xbox Live
 * team name use: sub_000272B0 opens it on a buffer, sub_00028610 runs a frame
 * of it and is nonzero once it closes) from the sign-in task the game polls
 * each frame; a name typed there joins the list and signs in.
 *
 * A name's user id: this PC's random id (syslink_id.bin, made once) with the
 * name's hash, so the same name on one PC is the same player and two players
 * on a PC are two. */
#define NAMES_FILE   "syslink_names.txt"   /* in the save folder (am_save_dir) */
#define ID_FILE      "syslink_id.bin"
#define NAMES_MAX    7u             /* the sign-in list holds 8; the last is "New name" */
#define NAME_MAX     15u            /* a gamertag's length */
/* "New name" in the game's language (am_config.h's order): a gamertag's room
 * and letters, so plain ASCII; Japanese keeps the English. */
static const char *const k_new_name[AM_LANG_COUNT] = {
    "New name", "Nombre nuevo", "Nouveau nom", "Neuer Name", "Nuovo nome", "New name", "Nome novo" };
#define NEW_NAME     (k_new_name[am_language()])
#define VA_KBD_OPEN  0x000272B0u    /* (0, 0, buffer, max length, 3): the Xbox Live team name's call */
#define VA_KBD_RUN   0x00028610u    /* a frame of the keyboard: nonzero once it closes */
#define MENU_BLOCK   0x918DA0u      /* the menus' state block; +0x3A the item */
#define S_LOGON_FAIL 0x80151000u    /* XONLINE_E_LOGON_SERVERS_TOO_BUSY-style failure: back to the list */

static char s_names[NAMES_MAX][NAME_MAX + 1];
static uint32_t s_nnames;
static const uint8_t k_new_xuid[8] = { 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE };

static uint32_t gcall(uint32_t va, uint32_t ecx, int n, const uint32_t *args);

const char *am_save_dir(void);

static FILE *save_open(const char *name, const char *mode)
{
    char path[MAX_PATH];
    const char *dir = am_save_dir();
    if (!dir || !dir[0]) dir = "SaveData";
    if (mode[0] == 'w') CreateDirectoryA(dir, NULL);
    snprintf(path, sizeof path, "%s\\%s", dir, name);
    return fopen(path, mode);
}

static void pc_id(uint8_t out[8])
{
    FILE *f = save_open(ID_FILE, "rb");
    if (f) {
        size_t n = fread(out, 1, 8, f);
        fclose(f);
        if (n == 8) return;
    }
    {
        unsigned r, i;
        for (i = 0; i < 8; i += 4) {
            rand_s(&r);
            memcpy(out + i, &r, 4);
        }
    }
    f = save_open(ID_FILE, "wb");
    if (f) { fwrite(out, 1, 8, f); fclose(f); }
}

static void name_xuid(const char *name, uint8_t out[8])
{
    uint64_t h = 1469598103934665603ull;
    uint8_t id[8];
    int i;
    pc_id(id);
    for (i = 0; name[i]; i++) h = (h ^ (uint8_t)name[i]) * 1099511628211ull;
    for (i = 0; i < 8; i++) out[i] = (uint8_t)(id[i] ^ (h >> (8 * i)));
    out[7] |= 0x80;                 /* never zero, never the "New name" id */
    if (out[0] == 0xEE) out[0] = 0xED;
}

static int name_clean(const char *in, char out[NAME_MAX + 1])
{
    size_t i, n = 0;
    for (i = 0; in[i] && in[i] != '\r' && in[i] != '\n' && n < NAME_MAX; i++)
        if ((unsigned char)in[i] >= 0x20 && (unsigned char)in[i] < 0x7F) out[n++] = in[i];
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    return n > 0;
}

static void names_load(void)
{
    char line[128], name[NAME_MAX + 1];
    FILE *f = save_open(NAMES_FILE, "r");
    s_nnames = 0;
    if (!f) return;
    while (s_nnames < NAMES_MAX && fgets(line, sizeof line, f))
        if (name_clean(line, name)) strcpy(s_names[s_nnames++], name);
    fclose(f);
}

static void names_add(const char *name)
{
    uint32_t i;
    FILE *f;
    for (i = 0; i < s_nnames; i++) if (!_stricmp(s_names[i], name)) return;
    if (s_nnames == NAMES_MAX) {                    /* full: the oldest goes */
        memmove(s_names[0], s_names[1], (NAMES_MAX - 1) * sizeof s_names[0]);
        s_nnames--;
    }
    strcpy(s_names[s_nnames++], name);
    f = save_open(NAMES_FILE, "w");
    if (!f) return;
    for (i = 0; i < s_nnames; i++) fprintf(f, "%s\n", s_names[i]);
    fclose(f);
}

static void user_set(uint32_t u, const uint8_t xuid[8], const char *name)
{
    uint32_t i;
    for (i = 0; i < USER_SIZE; i++) MEM8(u + i) = 0;
    for (i = 0; i < 8; i++) MEM8(u + USER_XUID + i) = xuid[i];
    for (i = 0; i < 16 && name[i]; i++) MEM8(u + USER_TAG + i) = (uint8_t)name[i];
}

/* XOnlineGetUsers(pUsers, pdwUsers), after the library's own: in System
 * Link, the System Link names and "New name" in place of the drive's accounts. */
void am_lan_get_users_after(uint32_t users, uint32_t pcount)
{
    uint8_t xuid[8];
    uint32_t i;
    if (!am_lan_on() || !users || !pcount) return;
    names_load();
    if (!s_nnames) {                                /* AM_SYSLINK_NAME: a name to start with (tests) */
        const char *e = getenv("AM_SYSLINK_NAME");
        char name[NAME_MAX + 1];
        if (e && name_clean(e, name)) names_add(name);
    }
    for (i = 0; i < s_nnames; i++) {
        name_xuid(s_names[i], xuid);
        user_set(users + i * USER_SIZE, xuid, s_names[i]);
    }
    user_set(users + s_nnames * USER_SIZE, k_new_xuid, NEW_NAME);
    MEM32(pcount) = s_nnames + 1;
    fprintf(stderr, "[LAN] the sign-in list: %u System Link name%s and \"New name\"\n", s_nnames, s_nnames == 1 ? "" : "s");
}

/* The game copies the user it signs in with (XONLINE_USER: the id, then the
 * name at +0x0C) and the name alone, as it is picked, before the keyboard
 * opens: every "New name" user in guest RAM gets the typed name and its id,
 * and every "New name" string (8 bits or 16) the typed name, in a name's
 * 16-character room. */
ptrdiff_t xbox_GetMemoryOffset(void);
size_t xbox_GetMappedSize(void);

static unsigned rename_copies(const uint8_t xuid[8], const char *name)
{
    const char *nn = NEW_NAME;
    uint8_t *ram = (uint8_t *)xbox_GetMemoryOffset();
    size_t size = xbox_GetMappedSize(), i, k, len = strlen(name), nl = strlen(nn);
    unsigned n = 0;
    if (size > 0x4000000u) size = 0x4000000u;    /* the console's 64 MB */
    for (i = 0x10000; i + 2 * NAME_MAX + 2 < size; i++) {
        uint8_t *p = ram + i;
        if (p[0] != (uint8_t)nn[0]) continue;
        if (!memcmp(p, nn, nl) && p[nl] == 0) {                     /* 8-bit */
            if (i >= USER_TAG && !memcmp(p - USER_TAG, k_new_xuid, 8))
                memcpy(p - USER_TAG, xuid, 8);
            memset(p, 0, NAME_MAX + 1);
            memcpy(p, name, len);
            n++;
        } else if (p[1] == 0) {                                      /* 16-bit */
            for (k = 0; k < nl && p[2 * k] == (uint8_t)nn[k] && p[2 * k + 1] == 0; k++) ;
            if (k == nl && p[2 * nl] == 0 && p[2 * nl + 1] == 0) {
                memset(p, 0, 2 * (NAME_MAX + 1));
                for (k = 0; k < len; k++) p[2 * k] = (uint8_t)name[k];
                n++;
            }
        }
    }
    return n;
}

/* "New name": the keyboard, run from the sign-in task's polls. */
static uint32_t s_kbd_task, s_kbd_buf, s_kbd_user;
static int s_kbd_open;

static int kbd_poll(void)
{
    uint32_t a[5], r;
    char name[NAME_MAX + 1], raw[64];
    uint32_t i;
    if (!s_kbd_open) {
        a[0] = 0; a[1] = 0; a[2] = s_kbd_buf; a[3] = NAME_MAX; a[4] = 3;
        gcall(VA_KBD_OPEN, 0, 5, a);
        s_kbd_open = 1;
        fprintf(stderr, "[LAN] New name: the keyboard\n");
        return 0;
    }
    /* In the Xbox Live mode (the main menu's item 3, +0x3A of the menu block)
     * the keyboard reads the pad only when the Xbox Live screen behind it is
     * waiting for it; the sign-in screen is busy signing in, so the item is
     * another for the keyboard's frame. */
    {
        uint32_t m = MEM32(MENU_BLOCK);
        uint8_t item = m ? MEM8(m + 0x3A) : 0;
        if (m && item == 3) MEM8(m + 0x3A) = 0;
        r = gcall(VA_KBD_RUN, 0, 0, NULL);
        if (m && item == 3) MEM8(m + 0x3A) = 3;
    }
    if (!r) return 0;
    s_kbd_open = 0;
    for (i = 0; i < sizeof raw - 1 && MEM8(s_kbd_buf + i); i++) raw[i] = (char)MEM8(s_kbd_buf + i);
    raw[i] = 0;
    if (!name_clean(raw, name)) {
        fprintf(stderr, "[LAN] New name: none given\n");
        return -1;
    }
    {
        uint8_t xuid[8];
        name_xuid(name, xuid);
        names_add(name);
        user_set(s_kbd_user, xuid, name);
        fprintf(stderr, "[LAN] New name: a %u-character name, now on the list (%u copies renamed)\n",
                (unsigned)strlen(name), rename_copies(xuid, name));
    }
    return 1;
}

void am_lan_listen(void);

/* XOnlineLogon(pUsers[4], pServices, cServices, hEvent, phTask) */
int am_lan_logon(void)
{
    uint32_t users = MEM32(g_esp + 4), ptask = MEM32(g_esp + 20), i, n = 0;
    if (!am_lan_on()) return 0;
    if (!s_logon_users) s_logon_users = galloc(MAX_LOGON * USER_SIZE);
    for (i = 0; i < MAX_LOGON * USER_SIZE; i++) MEM8(s_logon_users + i) = users ? MEM8(users + i) : 0;
    for (i = 0; i < MAX_LOGON; i++) {
        uint32_t u = s_logon_users + i * USER_SIZE;
        MEM32(u + USER_HR) = 0;
        if (MEM32(u) | MEM32(u + 4)) {
            n++;
            fprintf(stderr, "[LAN] user %u flags +08 %08X +1C %08X\n", i, MEM32(u + 0x08), MEM32(u + 0x1C));
        }
    }
    s_kbd_task = 0;
    for (i = 0; i < MAX_LOGON; i++) {
        uint32_t u = s_logon_users + i * USER_SIZE, k;
        int is_new = 1;
        for (k = 0; k < 8; k++) if (MEM8(u + USER_XUID + k) != k_new_xuid[k]) is_new = 0;
        if (is_new && !s_kbd_task) {
            if (!s_kbd_buf) s_kbd_buf = galloc(64);
            for (k = 0; k < 64; k++) MEM8(s_kbd_buf + k) = 0;
            s_kbd_user = u;
            s_kbd_open = 0;
            s_kbd_task = task_new(0);               /* running until the keyboard closes */
        }
    }
    if (ptask) MEM32(ptask) = s_kbd_task ? s_kbd_task : task_new(S_LOGON_OK);
    fprintf(stderr, "[LAN] signed in on the LAN (%u player%s)\n", n, n == 1 ? "" : "s");
    am_lan_listen();
    g_eax = 0;
    g_esp += 4 + 20;
    return 1;
}

/* XOnlineTaskContinue(hTask) */
int am_lan_task_continue(void)
{
    uint32_t h = MEM32(g_esp + 4);
    if (am_lan_on() && s_logon_users) {         /* each task handle the game polls, once (with its caller) */
        static uint32_t seen[32];
        static int nseen;
        int i, dup = 0;
        for (i = 0; i < nseen; i++) if (seen[i] == h) dup = 1;
        if (!dup && nseen < 32) {
            seen[nseen++] = h;
            fprintf(stderr, "[LAN] polled task %08X (%s, result %08X), from %08X via %08X\n", h,
                    task_ours(h) ? "local" : "the library's", task_ours(h) ? s_task_result[h - TASK_BASE] : 0,
                    MEM32(g_esp), MEM32(g_esp + 8));
        }
    }
    if (!task_ours(h)) return 0;
    if (h == s_kbd_task && !s_task_result[h - TASK_BASE]) {
        uint32_t esp = g_esp;
        int r = kbd_poll();
        g_esp = esp;
        if (r) s_task_result[h - TASK_BASE] = r > 0 ? S_LOGON_OK : S_LOGON_FAIL;
    }
    { static int n; if (n++ < 3) fprintf(stderr, "[LAN] XOnlineTaskContinue(local) -> %08X\n", s_task_result[h - TASK_BASE]); }
    if (s_task_due[h - TASK_BASE] && (int32_t)(GetTickCount() - s_task_due[h - TASK_BASE]) < 0) {
        g_eax = 0;                                  /* still running */
        g_esp += 4 + 4;
        return 1;
    }
    s_task_due[h - TASK_BASE] = 0;
    g_eax = s_task_result[h - TASK_BASE];
    g_esp += 4 + 4;
    return 1;
}

/* 0x27FA30 (hTask): the logon task's result, asked for once it is done */
int am_lan_logon_result(void)
{
    uint32_t h = MEM32(g_esp + 4);
    if (!task_ours(h)) return 0;
    g_eax = s_task_result[h - TASK_BASE] ? s_task_result[h - TASK_BASE] : S_LOGON_OK;
    g_esp += 4 + 4;
    return 1;
}

/* The other services a signed-in game uses (friends, presence, notifications,
 * stats): answered empty. XDK calls that start a task take its handle's
 * address last; that gets a local task that ends with XONLINETASK_S_SUCCESS,
 * and the call returns S_OK, so lists come back empty. Only after a local
 * sign-in; each stub is logged once with its arguments. */
#define S_TASK_DONE  0x001500F0u    /* XONLINETASK_S_SUCCESS: the library's own "done" */

int am_lan_generic(uint32_t stub, int nargs)
{
    uint32_t last = nargs > 0 ? MEM32(g_esp + 4 * (uint32_t)nargs) : 0;
    static uint32_t seen[64];
    static int nseen;
    int i, dup = 0, task = 0;
    if (!am_lan_on() || !s_logon_users) return 0;
    (void)last;
    /* The task's slot: the XDK's "hEvent, phTask" pair, so the first pointer
     * that follows a 0 (no event); pointers after it are outputs (a count, a
     * buffer), whose first word becomes 0: nothing found. */
    for (i = 2; i <= nargs; i++) {
        uint32_t a = MEM32(g_esp + 4 * (uint32_t)i), prev = MEM32(g_esp + 4 * (uint32_t)(i - 1));
        if (!task && prev == 0 && a >= 0x10000u && a < 0x08000000u) {
            MEM32(a) = task_new(S_TASK_DONE);
            task = i;
        } else if (task && a >= 0x10000u && a < 0x08000000u)
            MEM32(a) = 0;
    }
    for (i = 0; i < nseen; i++) if (seen[i] == stub) dup = 1;
    if (!dup && nseen < 64) {
        seen[nseen++] = stub;
        fprintf(stderr, "[LAN] answered %08X (%d args, task in arg %d):", stub, nargs, task);
        for (i = 1; i <= nargs; i++) fprintf(stderr, " %08X", MEM32(g_esp + 4 * (uint32_t)i));
        fprintf(stderr, "\n");
    }
    g_eax = 0;
    g_esp += 4 + 4 * (uint32_t)nargs;
    return 1;
}

/* XOnlineTaskClose(hTask) */
int am_lan_task_close(void)
{
    uint32_t h = MEM32(g_esp + 4);
    if (!task_ours(h)) return 0;
    s_task_used[h - TASK_BASE] = 0;
    g_eax = 0;
    g_esp += 4 + 4;
    return 1;
}

/* XOnlineGetLogonUsers() */
int am_lan_get_logon_users(void)
{
    if (!am_lan_on() || !s_logon_users) return 0;
    { static int n; if (n++ < 3) fprintf(stderr, "[LAN] XOnlineGetLogonUsers\n"); }
    g_eax = s_logon_users;
    g_esp += 4;
    return 1;
}

/* System Link's way through the Xbox Live screens. It has no use for the
 * Xbox Live menu (optimatch, club meeting, ranking, online status): after
 * the sign-in, quick match; and whenever the menu comes back (quick match
 * cancelled with B, "no" to creating a game, a game over), sign out, back to
 * the sign-in list. The presses are the pad's own
 * (xbox_PadPress), one at a time, each when its screen is waiting:
 *
 *   the online screen (0x77E6A4) and its state (0x77E6A8):
 *   0, 2   the Xbox Live menu, cursor on quick match: A
 *   1, 1   quick match's own screen: A
 *   2, 6   searching (19 and 20 the waits between searches)
 *   0, 2   the menu again: B (the cursor to sign out), A
 *   0, 21  "You're going to sign out from Xbox Live." yes / no (no first):
 *          left, A
 *   then the sign-in list: a name searches again, B leaves Xbox Live
 *
 * While it searches the round counter (+0xAC of the quick match globals,
 * 0x791B00) goes back to its first round: quick match searches until X (a
 * game to create, below) or B. */
#define ONLINE_STATE  0x77E6A8u
#define QM_GLOBALS    0x791B00u     /* +0xA8: the wait's frames, +0xAC: the round */
#define PAD1_BUTTONS  0x8D2968u
#define PAD_X         0x100u
static volatile int s_fast;         /* X pressed, until quick match is left */
void xbox_PadPress(const char *spec);
#define ONLINE_SCREEN 0x77E6A4u
#define STEP_MS       250u          /* a press, then this long for its screen to change */
enum { NET_OFF, NET_TO_QM, NET_IN_QM, NET_SIGN_OUT, NET_CONFIRM };
static volatile int s_net = NET_OFF;
static int s_net_presses;
static DWORD s_net_last;

static void qm_arm(void)
{
    s_net = NET_TO_QM;
    s_net_presses = 0;
    s_net_last = 0;
}

static int net_press(const char *spec, const char *why)
{
    if (GetTickCount() - s_net_last < STEP_MS) return 0;
    s_net_last = GetTickCount();
    fprintf(stderr, "[LAN] %s\n", why);
    xbox_PadPress(spec);
    return 1;
}

/* Each 2 ms (fast_thread), with the online state. */
static void net_tick(uint32_t st)
{
    uint32_t screen = MEM32(ONLINE_SCREEN), g;
    switch (s_net) {
    case NET_TO_QM:
        if (screen == 2 && st == 6) { s_net = NET_IN_QM; break; }
        if ((screen == 0 && st == 2) || (screen == 1 && st == 1)) net_press("a:80", "straight to quick match");
        break;
    case NET_IN_QM:
        g = MEM32(QM_GLOBALS);
        if (screen == 2 && (st == 19 || st == 20) && g && MEM32(g + 0xAC) > 0x401u && !s_fast)
            MEM32(g + 0xAC) = 1;                       /* keep searching */
        if (screen == 0 && st == 2) {                   /* the menu is back */
            s_net = NET_SIGN_OUT;
            s_net_presses = 0;
            s_net_last = GetTickCount();                /* a moment before the first press */
        }
        break;
    case NET_SIGN_OUT:
        if (screen == 0 && st == 21) { s_net = NET_CONFIRM; s_net_presses = 0; s_net_last = GetTickCount(); break; }
        if (screen == 0 && st == 2 && net_press(s_net_presses ? "a:80" : "b:80", "leaving: sign out")) s_net_presses ^= 1;
        break;
    case NET_CONFIRM:
        if (st != 21) {                                 /* answered */
            if (s_net_presses >= 2) {
                fprintf(stderr, "[LAN] signed out: the sign-in list\n");
                s_net = NET_OFF;
            } else s_net = NET_SIGN_OUT;
            break;
        }
        if (net_press(s_net_presses ? "a:80" : "left:80", "leaving: yes")) s_net_presses++;
        break;
    default:
        break;
    }
}

/* XOnlineGetServiceInfo(dwServiceID, pServiceInfo) */
int am_lan_get_service_info(void)
{
    uint32_t svc = MEM32(g_esp + 4), info = MEM32(g_esp + 8), i;
    if (!am_lan_on() || !s_logon_users) return 0;
    { static int n; if (n++ < 8) fprintf(stderr, "[LAN] XOnlineGetServiceInfo(%u)\n", svc); }
    if (svc == 8) qm_arm();
    if (info) {
        for (i = 0; i < 12; i++) MEM8(info + i) = 0;
        MEM32(info) = svc;
    }
    g_eax = 0;
    g_esp += 4 + 8;
    return 1;
}

/* ======================================================================
 * Stage 2, matchmaking on the LAN
 *
 * Hosting: XOnlineMatchSessionCreate keeps the session's slot counts and its
 * attributes, makes a System Link session ID and key (an XNKID with the
 * system-link type bits, as XNetCreateKey makes one) and reads this
 * console's address (XNetGetTitleXnAddr); a thread announces the session on
 * the LAN every second until XOnlineMatchSessionDelete. The game registers
 * the key and listens for QoS probes itself, through XNet.
 *
 * Finding: announcements heard in the last few seconds are the sessions an
 * XOnlineMatchSearch returns, laid out as the library lays out a search
 * result (XMATCH_SEARCHRESULT, then offsets to the attributes, each a type
 * word and its value), so the library's own XOnlineMatchSearchParse reads
 * them for the game. The game then probes the hosts (XNetQosLookup) and
 * connects through XNet, as a System Link title does.
 *
 * The wire: broadcast Ethernet frames of EtherType 0x88B5 on the system link
 * (nvlink_send; received through xbox_NvnetSetFrameHook), so they reach every
 * PC the game's own System Link traffic reaches (the LAN, RECOMP_NET_PEERS,
 * Tailscale).
 * ====================================================================== */

typedef void (*lan_frame_hook_t)(const uint8_t *frame, int len);
void xbox_NvnetSetFrameHook(uint16_t ethertype, lan_frame_hook_t hook);
void nvlink_send(const uint8_t *frame, int len);
void xbox_ConsoleMac(uint8_t mac[6]);

#define LAN_ETHERTYPE   0x88B5u     /* IEEE local experimental */
#define LAN_MAGIC       0x4C534D41u /* "AMSL" */
#define LAN_ANNOUNCE    1u
#define LAN_GONE        2u
#define LAN_HANDLING    0x444E4148u /* "HAND": then 1 Japanese, 0 US. After the attributes, where
                                     * versions before 1.2 don't look; without it the host is US */
#define LAN_MAX_ATTR    1024u       /* the attributes, in the library's search-result form */
#define LAN_MAX_SESS    16
#define LAN_STALE_MS    5000u

#define XNADDR_SIZE     36u
#define RESULT_HEADER   0x54u       /* XMATCH_SEARCHRESULT */

#define VA_XNET_GET_XNADDR 0x0026B9B6u  /* XNetGetTitleXnAddr(pxna): the stub the library calls */
#define FAKE_RETURN        0xFFFF0000u

typedef struct {
    uint32_t instance;              /* the announcing game's random id */
    uint8_t  kid[8], key[16], xnaddr[XNADDR_SIZE];
    uint32_t open_pub, open_priv, filled_pub, filled_priv;
    uint32_t nattr, attr_len;
    uint8_t  attr[LAN_MAX_ATTR];    /* nattr records: type (4), then the value */
    int      jp;                    /* its races have the Japanese handling (am_ps2handling.c) */
    DWORD    seen;
} LanSession;

static CRITICAL_SECTION s_lock;
static int s_lock_ready;
static uint32_t s_instance;
static LanSession s_host;           /* this game's own session, while s_hosting */
static volatile LONG s_hosting;
static LanSession s_heard[LAN_MAX_SESS];
static int s_nheard;

/* a search's results, by task */
static uint32_t s_search_task[TASK_MAX], s_search_buf[TASK_MAX], s_search_n[TASK_MAX];

static uint32_t gcall(uint32_t va, uint32_t ecx, int n, const uint32_t *args)
{
    recomp_func_t f = recomp_lookup(va);
    uint32_t esp = g_esp;
    int i;
    if (!f) { fprintf(stderr, "[LAN] no translated function at %08X\n", va); return 0x80004005u; }
    for (i = n - 1; i >= 0; i--) { g_esp -= 4; MEM32(g_esp) = args[i]; }
    g_esp -= 4; MEM32(g_esp) = FAKE_RETURN;
    g_ecx = ecx;
    f();
    g_esp = esp;
    return g_eax;
}

/* RECOMP_NET_TRACE: an XNADDR in the log (ina, inaOnline, port, Ethernet address). */
static void xnaddr_log(const char *what, const uint8_t *x, uint32_t status)
{
    int i;
    if (!getenv("RECOMP_NET_TRACE")) return;
    fprintf(stderr, "[LAN] %s: status %08X ina %u.%u.%u.%u online %u.%u.%u.%u:%u enet", what, status,
            x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7], x[8] << 8 | x[9]);
    for (i = 10; i < 16; i++) fprintf(stderr, "%s%02X", i == 10 ? " " : ":", x[i]);
    fprintf(stderr, "\n");
}

static void lan_lock(void) { EnterCriticalSection(&s_lock); }
static void lan_unlock(void) { LeaveCriticalSection(&s_lock); }

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* One frame: Ethernet header, then magic, kind, then the session. */
static int frame_build(uint8_t *f, uint32_t kind, const LanSession *s)
{
    uint8_t mac[6];
    int n = 14;
    memset(f, 0xFF, 6);
    xbox_ConsoleMac(mac);
    memcpy(f + 6, mac, 6);
    f[12] = (uint8_t)(LAN_ETHERTYPE >> 8);
    f[13] = (uint8_t)LAN_ETHERTYPE;
    put32(f + n, LAN_MAGIC); n += 4;
    put32(f + n, kind); n += 4;
    put32(f + n, s->instance); n += 4;
    memcpy(f + n, s->kid, 8); n += 8;
    memcpy(f + n, s->key, 16); n += 16;
    memcpy(f + n, s->xnaddr, XNADDR_SIZE); n += XNADDR_SIZE;
    put32(f + n, s->open_pub); n += 4;
    put32(f + n, s->open_priv); n += 4;
    put32(f + n, s->filled_pub); n += 4;
    put32(f + n, s->filled_priv); n += 4;
    put32(f + n, s->nattr); n += 4;
    put32(f + n, s->attr_len); n += 4;
    memcpy(f + n, s->attr, s->attr_len); n += (int)s->attr_len;
    put32(f + n, LAN_HANDLING); n += 4;
    put32(f + n, (uint32_t)s->jp); n += 4;
    return n;
}

static void lan_rx(const uint8_t *f, int len)
{
    LanSession s;
    int n = 14, i, slot = -1;
    uint32_t kind;
    if (len < 14 + 4 * 11 + 8 + 16 + (int)XNADDR_SIZE || get32(f + n) != LAN_MAGIC) return;
    n += 4;
    kind = get32(f + n); n += 4;
    memset(&s, 0, sizeof s);
    s.instance = get32(f + n); n += 4;
    if (s.instance == s_instance) return;          /* our own, back from the LAN */
    memcpy(s.kid, f + n, 8); n += 8;
    memcpy(s.key, f + n, 16); n += 16;
    memcpy(s.xnaddr, f + n, XNADDR_SIZE); n += XNADDR_SIZE;
    s.open_pub = get32(f + n); n += 4;
    s.open_priv = get32(f + n); n += 4;
    s.filled_pub = get32(f + n); n += 4;
    s.filled_priv = get32(f + n); n += 4;
    s.nattr = get32(f + n); n += 4;
    s.attr_len = get32(f + n); n += 4;
    if (s.attr_len > LAN_MAX_ATTR || n + (int)s.attr_len > len) return;
    memcpy(s.attr, f + n, s.attr_len);
    n += (int)s.attr_len;
    s.jp = len >= n + 8 && get32(f + n) == LAN_HANDLING && get32(f + n + 4) == 1;
    s.seen = GetTickCount();
    lan_lock();
    for (i = 0; i < s_nheard; i++)
        if (s_heard[i].instance == s.instance) slot = i;
    if (kind == LAN_GONE) {
        if (slot >= 0) s_heard[slot] = s_heard[--s_nheard];
    } else if (kind == LAN_ANNOUNCE) {
        if (slot < 0) {
            slot = s_nheard < LAN_MAX_SESS ? s_nheard++ : 0;
            fprintf(stderr, "[LAN] heard a session (%u attributes, %s handling)\n", s.nattr, s.jp ? "Japanese" : "US");
            xnaddr_log("its host", s.xnaddr, 0);
            fprintf(stderr, "[LAN] its session id %02X%02X%02X%02X%02X%02X%02X%02X\n",
                    s.kid[0], s.kid[1], s.kid[2], s.kid[3], s.kid[4], s.kid[5], s.kid[6], s.kid[7]);
        }
        s_heard[slot] = s;
    }
    lan_unlock();
}

static DWORD WINAPI announce_thread(LPVOID unused)
{
    static uint8_t f[1600];
    (void)unused;
    for (;;) {
        int n;
        static unsigned beat;
        Sleep(250);
        if (++beat % 4 || !s_hosting) continue;
        lan_lock();
        n = frame_build(f, LAN_ANNOUNCE, &s_host);
        lan_unlock();
        nvlink_send(f, n);
    }
    return 0;
}

/* X on quick match: host now. Quick match searches and waits (the online
 * screens' state 0x77E6A8: 6 a search, 19 the wait after it in the first pass,
 * 20 in the second). After each search the round (+0xAD of the quick match
 * globals, 0x791B00) goes up; past its phase's list (sub_00153590) the phase
 * (+0xAE) goes up, and at phase 3 the pass ends (sub_00165A70). After the
 * second pass it asks "No opponent could be found. Will you create a game
 * session?". X (pad 1's bit 0x100 at 0x8D2968) ends the search running and
 * makes each wait the last phase, its round past any list, a frame long: the
 * pass ends at once, then the next, and the question is up. */

static int in_quick_match(uint32_t st) { return st == 6 || st == 19 || st == 20; }

/* RECOMP_NET_TRACE: on each online state change, the words around the state
 * and the quick match globals that changed (how the counter above was found). */
static void online_trace(uint32_t st)
{
    static int on = -1;
    static uint32_t prev = 0xFFFFFFFFu, snap[96];
    uint32_t g, w[96], i;
    if (on < 0) on = getenv("RECOMP_NET_TRACE") != NULL;
    if (!on) return;
    {   /* pad 1's word, as it changes */
        static uint32_t pad;
        uint32_t now = MEM32(0x8D2968u);
        if (now != pad) { fprintf(stderr, "[LAN] pad 1 %08X\n", now); pad = now; }
    }
    if (st == prev) return;
    g = MEM32(QM_GLOBALS);
    for (i = 0; i < 16; i++) w[i] = MEM32(0x77E690u + 4 * i);
    for (i = 0; i < 80; i++) w[16 + i] = g ? MEM32(g + 4 * i) : 0;
    fprintf(stderr, "[LAN] online state %u -> %u:", prev, st);
    for (i = 0; i < 96; i++)
        if (w[i] != snap[i]) fprintf(stderr, " %s%02X=%X", i < 16 ? "s" : "g", i < 16 ? 0x90 + 4 * i : 4 * (i - 16), w[i]);
    fprintf(stderr, "\n");
    memcpy(snap, w, sizeof w);
    prev = st;
}

static DWORD WINAPI fast_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        uint32_t st, g;
        Sleep(2);
        if (!am_lan_on() || !s_logon_users) { s_fast = 0; continue; }
        st = MEM32(ONLINE_STATE);
        online_trace(st);
        net_tick(st);
        if (!in_quick_match(st)) {
            s_fast = 0;
            continue;
        }
        if (!s_fast && (MEM32(PAD1_BUTTONS) & PAD_X)) {
            uint32_t i;
            s_fast = 1;
            for (i = 0; i < TASK_MAX; i++) s_task_due[i] = 0;      /* a search running ends now */
            fprintf(stderr, "[LAN] X: no more searching, a game session to create\n");
        }
        g = MEM32(QM_GLOBALS);
        /* each wait (a search over) its pass's last round, a frame long: the
         * first pass ends, then the second, and the question is up */
        if (s_fast && (st == 19 || st == 20) && g) {
            if (MEM8(g + 0xAE) != 2 || MEM8(g + 0xAD) < 0x40) {
                MEM8(g + 0xAE) = 2;                     /* the last phase, */
                MEM8(g + 0xAD) = 0x40;                  /* a round past any phase's list: the pass ends */
            }
            if (MEM16(g + 0xA8) > 1) MEM16(g + 0xA8) = 1;
        }
    }
    return 0;
}

/* For the renderer: System Link's quick match is on screen (its "create
 * game: (X)", d3d11_backend.c). */
int am_lan_quick_match_shown(void)
{
    return am_lan_on() && s_logon_users && in_quick_match(MEM32(ONLINE_STATE));
}

static void lan_init(void)
{
    if (s_lock_ready) return;
    s_lock_ready = 1;
    InitializeCriticalSection(&s_lock);
    rand_s(&s_instance);
    if (!s_instance) s_instance = 1;
    xbox_NvnetSetFrameHook(LAN_ETHERTYPE, lan_rx);
    CloseHandle(CreateThread(NULL, 0, announce_thread, NULL, 0, NULL));
    CloseHandle(CreateThread(NULL, 0, fast_thread, NULL, 0, NULL));
}

/* RECOMP_NET_TRACE: the game's attributes (XONLINE_ATTRIBUTE: id, fChanged, value). */
static void attrs_log(const char *what, uint32_t n, uint32_t pattrs)
{
    uint32_t i;
    if (!getenv("RECOMP_NET_TRACE") || !pattrs) return;
    fprintf(stderr, "[LAN] %s: %u attributes\n", what, n);
    for (i = 0; i < n && i < 64; i++) {
        uint32_t a = pattrs + i * 16u, id = MEM32(a);
        fprintf(stderr, "[LAN]   %2u id %08X: %08X %08X\n", i, id, MEM32(a + 8), MEM32(a + 12));
    }
}

/* A search result carries what Live's search procedure returns, not the
 * session's attributes: the game parses it with the spec at 0x31A838, five
 * integers then one string of 0x42 bytes, into 106 bytes of its session table
 * that the session ID follows. More, or other types, overrun the ID and the
 * QoS probes go out with a zero ID that no host knows.
 *
 * The columns: the session's integers 1..5 and the host's name (0x0C; 0x0B is
 * the course, 0x0C..0x13 the players' names). The game passes its whole table
 * (XONLINE_ATTRIBUTE, 16 bytes each: id, fChanged, then an integer or a
 * string pointer) at create and update; a value not passed keeps the last. */
static const uint32_t k_columns[6] = { 1, 2, 3, 4, 5, 0x0010000Cu };
static uint8_t s_col_int[5][8];
static WCHAR s_col_str[34];

static void attrs_take(LanSession *s, uint32_t n, uint32_t pattrs, int reset)
{
    uint32_t i, k, c, at = 0, len;
    char buf[128];
    if (reset) { memset(s_col_int, 0, sizeof s_col_int); s_col_str[0] = 0; }
    for (i = 0; i < n && pattrs; i++) {
        uint32_t a = pattrs + i * 16u, id = MEM32(a);
        for (c = 0; c < 6 && k_columns[c] != id; c++) ;
        if (c == 6) continue;
        if (c < 5) {
            for (k = 0; k < 8; k++) s_col_int[c][k] = MEM8(a + 8 + k);
        } else {
            uint32_t q = MEM32(a + 8);
            for (k = 0; q && k < 32 && MEM16(q + k * 2); k++) s_col_str[k] = (WCHAR)MEM16(q + k * 2);
            s_col_str[k] = 0;
        }
    }
    for (c = 0; c < 5; c++) {                       /* the integers: type 0, then 8 bytes */
        put32(s->attr + at, 0);
        memcpy(s->attr + at + 4, s_col_int[c], 8);
        at += 12;
    }
    len = (uint32_t)WideCharToMultiByte(CP_UTF8, 0, s_col_str, -1, buf, sizeof buf, NULL, NULL);
    if (!len) { buf[0] = 0; len = 1; }
    put32(s->attr + at, 0x100000u);                 /* the string: its length (with the 0), then UTF-8 */
    s->attr[at + 4] = (uint8_t)len; s->attr[at + 5] = 0;
    memcpy(s->attr + at + 6, buf, len);
    at += 6 + len;
    s->nattr = 6;
    s->attr_len = at;
}

/* XOnlineMatchSessionCreate(pubCur, pubAvail, privCur, privAvail, nAttr, pAttr, hEvent, phTask) */
int am_lan_session_create(void)
{
    uint32_t ptask = MEM32(g_esp + 32), xna, i, a[1];
    if (!am_lan_on() || !s_logon_users) return 0;
    lan_init();
    xna = galloc(64);
    a[0] = xna;
    i = gcall(VA_XNET_GET_XNADDR, 0, 1, a);
    lan_lock();
    memset(&s_host, 0, sizeof s_host);
    s_host.instance = s_instance;
    s_host.jp = am_ps2h_wanted();
    s_host.filled_pub = MEM32(g_esp + 4);
    s_host.open_pub = MEM32(g_esp + 8);
    s_host.filled_priv = MEM32(g_esp + 12);
    s_host.open_priv = MEM32(g_esp + 16);
    for (i = 0; i < 8; i += 4) { unsigned r; rand_s(&r); memcpy(s_host.kid + i, &r, 4); }
    for (i = 0; i < 16; i += 4) { unsigned r; rand_s(&r); memcpy(s_host.key + i, &r, 4); }
    s_host.kid[0] &= 0x0Fu;                         /* XNET_XNKID_SYSTEM_LINK: the type bits clear */
    {
        uint32_t st = i;
        for (i = 0; i < XNADDR_SIZE; i++) s_host.xnaddr[i] = MEM8(xna + i);
        xnaddr_log("our address", s_host.xnaddr, st);
    }
    attrs_log("session create", MEM32(g_esp + 20), MEM32(g_esp + 24));
    attrs_take(&s_host, MEM32(g_esp + 20), MEM32(g_esp + 24), 1);
    s_hosting = 1;
    lan_unlock();
    if (ptask) MEM32(ptask) = task_new(S_TASK_DONE);
    fprintf(stderr, "[LAN] hosting a session: %u public slots, %u attributes (%u bytes), %s handling\n",
            s_host.open_pub, s_host.nattr, s_host.attr_len, s_host.jp ? "Japanese" : "US");
    g_eax = 0;
    g_esp += 4 + 32;
    return 1;
}

/* XOnlineMatchSessionGetInfo(hTask, pSessionID, pKeyExchangeKey) */
int am_lan_session_get_info(void)
{
    uint32_t h = MEM32(g_esp + 4), pkid = MEM32(g_esp + 8), pkey = MEM32(g_esp + 12), i;
    if (!task_ours(h)) return 0;
    for (i = 0; i < 8 && pkid; i++) MEM8(pkid + i) = s_host.kid[i];
    for (i = 0; i < 16 && pkey; i++) MEM8(pkey + i) = s_host.key[i];
    g_eax = 0;
    g_esp += 4 + 12;
    return 1;
}

/* XOnlineMatchSessionUpdate(SessionID (8), pubCur, pubAvail, privCur, privAvail, nAttr, pAttr, hEvent, phTask) */
int am_lan_session_update(void)
{
    uint32_t ptask = MEM32(g_esp + 40);
    if (!am_lan_on() || !s_logon_users) return 0;
    lan_init();
    lan_lock();
    s_host.filled_pub = MEM32(g_esp + 12);
    s_host.open_pub = MEM32(g_esp + 16);
    s_host.filled_priv = MEM32(g_esp + 20);
    s_host.open_priv = MEM32(g_esp + 24);
    if (MEM32(g_esp + 28)) attrs_take(&s_host, MEM32(g_esp + 28), MEM32(g_esp + 32), 0);
    lan_unlock();
    if (ptask) MEM32(ptask) = task_new(S_TASK_DONE);
    g_eax = 0;
    g_esp += 4 + 40;
    return 1;
}

/* XOnlineMatchSessionDelete(SessionID (8), hEvent, phTask) */
int am_lan_session_delete(void)
{
    uint32_t ptask = MEM32(g_esp + 16);
    static uint8_t f[1600];
    if (!am_lan_on() || !s_logon_users) return 0;
    lan_init();
    if (s_hosting) {
        int n;
        lan_lock();
        s_hosting = 0;
        n = frame_build(f, LAN_GONE, &s_host);
        lan_unlock();
        nvlink_send(f, n);
        fprintf(stderr, "[LAN] session closed\n");
    }
    if (ptask) MEM32(ptask) = task_new(S_TASK_DONE);
    g_eax = 0;
    g_esp += 4 + 16;
    return 1;
}

/* Hosts that never answer. A session heard on the LAN can be one this PC
 * cannot reach (another subnet); the game's quick match then probes it,
 * hears nothing and searches again, forever, as Xbox Live never lists such a
 * session. A QoS lookup's results (XNQOS: count, pending, then XNQOSINFO of 24
 * bytes, bFlags first: 1 complete, 2 target contacted), read as the game
 * releases them (XNetQosRelease), mark a session whose host was never contacted;
 * searches leave it out for UNREACH_MS. */
#define UNREACH_MAX  16
#define UNREACH_MS   30000u
static uint8_t  s_unreach_kid[UNREACH_MAX][8];
static DWORD    s_unreach_at[UNREACH_MAX];
static uint32_t s_qos_ptr, s_qos_n;
static uint8_t  s_qos_kid[LAN_MAX_SESS][8];

void am_lan_qos_started(uint32_t cxna, uint32_t apkid, uint32_t pxnqos)
{
    uint32_t i, k;
    if (!am_lan_on() || !pxnqos || !apkid) return;
    s_qos_ptr = pxnqos;
    s_qos_n = cxna < LAN_MAX_SESS ? cxna : LAN_MAX_SESS;
    for (i = 0; i < s_qos_n; i++) {
        uint32_t p = MEM32(apkid + 4 * i);
        for (k = 0; k < 8; k++) s_qos_kid[i][k] = p ? MEM8(p + k) : 0;
    }
}

void am_lan_qos_release(uint32_t pxnqos)
{
    uint32_t i, j;
    if (!am_lan_on() || !pxnqos || pxnqos != s_qos_ptr) return;
    for (i = 0; i < s_qos_n && i < MEM32(pxnqos); i++) {
        uint32_t q = pxnqos + 8 + 24 * i;
        uint8_t flags = MEM8(q);
        fprintf(stderr, "[LAN] QoS result %u of %u (%u pending): flags %02X, probes %u sent %u back, rtt %u/%u ms, id "
                "%02X%02X%02X%02X%02X%02X%02X%02X\n", i + 1, MEM32(pxnqos), MEM32(pxnqos + 4), flags,
                MEM16(q + 2), MEM16(q + 4), MEM16(q + 12), MEM16(q + 14), s_qos_kid[i][0], s_qos_kid[i][1],
                s_qos_kid[i][2], s_qos_kid[i][3], s_qos_kid[i][4], s_qos_kid[i][5], s_qos_kid[i][6], s_qos_kid[i][7]);
        if ((flags & 1) && !(flags & 2)) {
            int slot = 0;
            for (j = 1; j < UNREACH_MAX; j++) if (s_unreach_at[j] < s_unreach_at[slot]) slot = (int)j;
            memcpy(s_unreach_kid[slot], s_qos_kid[i], 8);
            s_unreach_at[slot] = GetTickCount() | 1;
            fprintf(stderr, "[LAN] a session's host did not answer: left out of searches for %u s\n", UNREACH_MS / 1000);
        }
    }
    s_qos_ptr = 0;
}

static int unreachable(const uint8_t kid[8])
{
    DWORD now = GetTickCount();
    int i;
    for (i = 0; i < UNREACH_MAX; i++)
        if (s_unreach_at[i] && now - s_unreach_at[i] < UNREACH_MS && !memcmp(s_unreach_kid[i], kid, 8)) return 1;
    return 0;
}

/* The sessions heard lately, as search results in guest memory: an array of
 * pointers, then each result. */
static uint32_t results_build(uint32_t *count)
{
    static LanSession list[LAN_MAX_SESS];
    uint32_t n = 0, i, size, buf, at;
    DWORD now = GetTickCount();
    lan_lock();
    for (i = 0; i < (uint32_t)s_nheard; i++)
        if (now - s_heard[i].seen <= LAN_STALE_MS && !unreachable(s_heard[i].kid)) list[n++] = s_heard[i];
    lan_unlock();
    {   /* AM_LAN_FAKE=<n>: n made-up sessions more (a test of several results) */
        const char *e = getenv("AM_LAN_FAKE");
        int k, fake = e ? atoi(e) : 0;
        for (k = 0; k < fake && n < LAN_MAX_SESS; k++) {
            LanSession *f = &list[n++];
            uint32_t a = 0;
            memset(f, 0, sizeof *f);
            f->instance = 0xF00 + k;
            for (i = 0; i < 8; i++) f->kid[i] = (uint8_t)(0x11 * (k + 1) + i);
            f->kid[0] &= 0x0F;
            for (i = 0; i < 16; i++) f->key[i] = (uint8_t)(k + i);
            f->xnaddr[0] = 169; f->xnaddr[1] = 254; f->xnaddr[2] = 9; f->xnaddr[3] = (uint8_t)(k + 1);
            f->xnaddr[10] = 0x00; f->xnaddr[11] = 0x50; f->xnaddr[12] = 0xF2; f->xnaddr[15] = (uint8_t)(k + 1);
            f->open_pub = 7;
            for (i = 0; i < 5; i++) { put32(f->attr + a, 0); a += 4; memset(f->attr + a, 0, 8); f->attr[a] = (uint8_t)(i + 1); a += 8; }
            put32(f->attr + a, 0x100000u); f->attr[a + 4] = 5; f->attr[a + 5] = 0; memcpy(f->attr + a + 6, "fake", 5); a += 11;
            f->nattr = 6; f->attr_len = a;
            if (unreachable(f->kid)) n--;
        }
    }
    size = 4 * LAN_MAX_SESS;
    for (i = 0; i < n; i++) size += RESULT_HEADER + 4 * list[i].nattr + list[i].attr_len + 8;
    buf = galloc(size + 64);
    at = buf + 4 * LAN_MAX_SESS;
    for (i = 0; i < n && buf; i++) {
        const LanSession *s = &list[i];
        uint32_t r = at, k, off, p;
        MEM32(buf + 4 * i) = r;
        MEM32(r) = 0;
        for (k = 0; k < 8; k++) MEM8(r + 4 + k) = s->kid[k];
        for (k = 0; k < XNADDR_SIZE; k++) MEM8(r + 0x0C + k) = s->xnaddr[k];
        for (k = 0; k < 16; k++) MEM8(r + 0x30 + k) = s->key[k];
        MEM32(r + 0x40) = s->open_pub;
        MEM32(r + 0x44) = s->open_priv;
        MEM32(r + 0x48) = s->filled_pub;
        MEM32(r + 0x4C) = s->filled_priv;
        MEM32(r + 0x50) = s->nattr;
        off = RESULT_HEADER + 4 * s->nattr;         /* the attributes after the offset table */
        for (k = 0, p = 0; k < s->nattr; k++) {
            uint32_t type = get32(s->attr + p), len;
            MEM32(r + RESULT_HEADER + 4 * k) = off + p;
            if (type == 0x100000u || type == 0x200000u) len = 6u + (s->attr[p + 4] | (uint32_t)s->attr[p + 5] << 8);
            else if (type == 0xF00000u) len = 4;
            else len = 12;
            p += len;
        }
        for (k = 0; k < s->attr_len; k++) MEM8(r + off + k) = s->attr[k];
        at = (r + off + s->attr_len + 8 + 3u) & ~3u;
    }
    *count = buf ? n : 0;
    return buf;
}

static void search_start(uint32_t ptask)
{
    uint32_t h, n = 0, buf;
    lan_init();
    h = task_new(S_TASK_DONE);
    /* Running a moment, as a search on Live is: quick match searches every
     * two seconds or so, not every frame. After X (fast_thread): at once, and
     * nothing found. */
    if (!s_fast && h) s_task_due[h - TASK_BASE] = (GetTickCount() + SEARCH_MS) | 1;
    buf = results_build(&n);
    if (s_fast) n = 0;
    if (h) {
        s_search_task[h - TASK_BASE] = h;
        s_search_buf[h - TASK_BASE] = buf;
        s_search_n[h - TASK_BASE] = n;
    }
    if (ptask) MEM32(ptask) = h;
    {   /* each change of the count (quick match searches every two seconds) */
        static uint32_t last = 0xFFFFFFFFu;
        if (n != last) fprintf(stderr, "[LAN] search: %u session%s on the LAN\n", n, n == 1 ? "" : "s");
        last = n;
    }
}

/* XOnlineMatchSearch(procIndex, nResults, nAttr, pAttr, resultsLen, hEvent, phTask) */
int am_lan_search(void)
{
    if (!am_lan_on() || !s_logon_users) return 0;
    {
        static int once;
        if (!once++) {
            fprintf(stderr, "[LAN] search procedure %u, %u results wanted, results length %u\n",
                    MEM32(g_esp + 4), MEM32(g_esp + 8), MEM32(g_esp + 20));
            attrs_log("search", MEM32(g_esp + 12), MEM32(g_esp + 16));
        }
    }
    search_start(MEM32(g_esp + 28));
    g_eax = 0;
    g_esp += 4 + 28;
    return 1;
}

/* XOnlineMatchSessionFindFromID(SessionID (8), hEvent, phTask): the heard sessions too */
int am_lan_find_from_id(void)
{
    if (!am_lan_on() || !s_logon_users) return 0;
    search_start(MEM32(g_esp + 16));
    g_eax = 0;
    g_esp += 4 + 16;
    return 1;
}

/* XOnlineMatchSearchGetResults(hTask, pprgpResults, pdwCount) */
int am_lan_search_get_results(void)
{
    uint32_t h = MEM32(g_esp + 4), pp = MEM32(g_esp + 8), pc = MEM32(g_esp + 12);
    if (!task_ours(h)) return 0;
    if (pp) MEM32(pp) = s_search_task[h - TASK_BASE] == h ? s_search_buf[h - TASK_BASE] : 0;
    if (pc) MEM32(pc) = s_search_task[h - TASK_BASE] == h ? s_search_n[h - TASK_BASE] : 0;
    g_eax = 0;
    g_esp += 4 + 12;
    return 1;
}

/* At sign-in: listen on the LAN from the start, so a search finds what is there. */
void am_lan_listen(void)
{
    if (am_lan_on()) lan_init();
}

/* The handling of the session this PC is in: every car in a race is moved by
 * the PC it belongs to, so they must all have the same, the host's. Known from
 * its announcement, by the ID whose key the game registers to join (or to host). */
static int s_joined_jp;

void am_lan_joined(uint32_t pkid)
{
    uint8_t kid[8];
    int i, known = 0;
    if (!am_lan_on() || !pkid || !s_lock_ready) return;
    for (i = 0; i < 8; i++) kid[i] = MEM8(pkid + i);
    s_joined_jp = 0;
    lan_lock();
    if (!memcmp(s_host.kid, kid, 8)) { s_joined_jp = s_host.jp; known = 1; }
    for (i = 0; i < s_nheard && !known; i++)
        if (!memcmp(s_heard[i].kid, kid, 8)) { s_joined_jp = s_heard[i].jp; known = 1; }
    lan_unlock();
    fprintf(stderr, "[LAN] this session's handling: %s%s\n", s_joined_jp ? "Japanese" : "US", known ? "" : " (its host was not heard)");
}

int am_lan_handling(void) { return am_lan_on() ? s_joined_jp : -1; }

/* XNet's answers to the game, for system link's log. */
void am_lan_xnet_note(const char *what, uint32_t pkid, uint32_t a, uint32_t b, uint32_t ret)
{
    static unsigned n;
    int i;
    if (!am_lan_on() || n++ > 200) return;
    fprintf(stderr, "[LAN] %s -> %08X (%u, %08X) kid", what, ret, a, b);
    for (i = 0; i < 8 && pkid; i++) fprintf(stderr, "%s%02X", i ? "" : " ", MEM8(pkid + i));
    fprintf(stderr, "\n");
}
