/* Steam Deck: Steam's desktop layout (the same fix as Halo 2 Recomp 1.2.2).
 *
 * In Desktop Mode the Deck's controls also run Steam's desktop layout: A is Enter, B Escape, the D-pad the arrow
 * keys, R2 / L2 mouse clicks. The program reads the controller itself as well, so each press arrived twice: menus
 * skipped, and B (Escape) asked to quit. Game Mode sends no keys. The keys come from the desktop's own keyboard (no
 * name to tell them from a real one), 0-2 ms after the controller's press and sometimes just before it. So on a
 * Steam Deck, while a controller is there, every key and click waits PAIR_MS (50 ms): one with a controller press within
 * PAIR_MS before or after it is Steam's copy and is dropped, the others go on (a real keyboard or mouse still works,
 * PAIR_MS later). Keyboards and mice named Steam or Valve are dropped at once; the touchscreen's mouse and mouse
 * movement go straight on. The first presses are logged ([INPUT]). */
#include "am_deck_keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAIR_MS 50   /* the game samples its pads once a frame: a key may land a frame from its press */
#define HELD_MAX 32

static int s_deck = -1;
static Uint64 s_pad_ms;                         /* last controller press */
static SDL_Event s_held[HELD_MAX];              /* keys and clicks waiting PAIR_MS */
static Uint64 s_held_ms[HELD_MAX];
static int s_nheld;
static int s_traced, s_logged;
static Uint8 s_steam_key[SDL_SCANCODE_COUNT];   /* keys whose press was Steam's: their repeats and release go too */

int am_deck_active(void)
{
    if (s_deck < 0) {
        char v[64] = "", n[64] = "";
        const char *env = getenv("AM_DECK_KEYS");
        FILE *f;
        if ((f = fopen("/sys/class/dmi/id/sys_vendor", "r"))) { if (!fgets(v, sizeof v, f)) v[0] = 0; fclose(f); }
        if ((f = fopen("/sys/class/dmi/id/product_name", "r"))) { if (!fgets(n, sizeof n, f)) n[0] = 0; fclose(f); }
        s_deck = strstr(v, "Valve") != NULL && (strstr(n, "Jupiter") || strstr(n, "Galileo"));
        if (env && env[0] == '1') s_deck = 0;
        if (env && env[0] == '2') s_deck = 1;
    }
    return s_deck;
}

static Uint64 ev_ms(const SDL_Event *e)
{
    Uint64 t = e->common.timestamp ? e->common.timestamp : SDL_GetTicksNS();
    return t / 1000000u;
}

static int is_key(const SDL_Event *e) { return e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP; }
static int is_up(const SDL_Event *e) { return e->type == SDL_EVENT_KEY_UP || e->type == SDL_EVENT_MOUSE_BUTTON_UP; }

static void mark_steam(const SDL_Event *e)
{
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode < SDL_SCANCODE_COUNT) s_steam_key[e->key.scancode] = 1;
}

static int steam_name(const char *n)
{
    return n && (SDL_strcasestr(n, "steam") || SDL_strcasestr(n, "valve"));
}

static void log_devices(void)
{
    int i, k = 0, m = 0, g = 0;
    SDL_KeyboardID *kb = SDL_GetKeyboards(&k);
    SDL_MouseID *ms = SDL_GetMice(&m);
    SDL_JoystickID *gp = SDL_GetGamepads(&g);
    const char *st = getenv("SteamGameId");
    fprintf(stderr, "[INPUT] %s, %s, %d controller(s): %s\n",
            am_deck_active() ? "Steam Deck" : "not a Steam Deck (or AM_DECK_KEYS=1)",
            st && *st ? "started by Steam" : "started outside Steam", g,
            am_deck_active() ? "a key or click within 50 ms of a controller press is Steam's copy and dropped"
                             : "all input kept");
    for (i = 0; i < k; i++) fprintf(stderr, "[INPUT] keyboard %u: %s\n", (unsigned)kb[i], SDL_GetKeyboardNameForID(kb[i]));
    for (i = 0; i < m; i++) fprintf(stderr, "[INPUT] mouse %u: %s\n", (unsigned)ms[i], SDL_GetMouseNameForID(ms[i]));
    for (i = 0; i < g; i++) fprintf(stderr, "[INPUT] controller %u: %s\n", (unsigned)gp[i], SDL_GetGamepadNameForID(gp[i]));
    SDL_free(kb);
    SDL_free(ms);
    SDL_free(gp);
}

static const char *what_of(const SDL_Event *e)
{
    if (e->type == SDL_EVENT_KEY_DOWN) return SDL_GetKeyName(e->key.key);
    if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) return e->button.button == 1 ? "left click" : e->button.button == 3 ? "right click" : "click";
    return "?";
}

static void trace(const SDL_Event *e, Uint64 t, const char *verdict)
{
    if (s_traced >= 60 || is_up(e)) return;
    s_traced++;
    fprintf(stderr, "[INPUT] %llu ms: %s: %s\n", (unsigned long long)t, what_of(e), verdict);
}

void am_deck_pad_pressed(Uint64 ns)
{
    Uint64 ms = ns / 1000000u;
    if (ms <= s_pad_ms) return;
    s_pad_ms = ms;
    if (!s_logged) { s_logged = 1; log_devices(); }
    if (s_traced < 60) { s_traced++; fprintf(stderr, "[INPUT] %llu ms: controller press\n", (unsigned long long)ms); }
}

void am_deck_flush(void (*deliver)(const SDL_Event *e, void *ctx), void *ctx)
{
    Uint64 now = SDL_GetTicks();
    int i, j = 0, n = s_nheld;
    SDL_Event out[HELD_MAX];
    int nout = 0;
    for (i = 0; i < n; i++) {
        SDL_Event *e = &s_held[i];
        Uint64 t = s_held_ms[i];
        Uint64 d = s_pad_ms > t ? s_pad_ms - t : t - s_pad_ms;
        if (e->type == SDL_EVENT_KEY_UP && e->key.scancode < SDL_SCANCODE_COUNT && s_steam_key[e->key.scancode]) {
            s_steam_key[e->key.scancode] = 0;           /* the release of a key Steam pressed */
            continue;
        }
        if (s_pad_ms && d <= PAIR_MS && !is_up(e)) {
            mark_steam(e);
            trace(e, t, "Steam's copy of a controller press, dropped");
            continue;
        }
        if (now < t + PAIR_MS) {                        /* still waiting; keep the order behind it */
            for (; i < n; i++) { s_held[j] = s_held[i]; s_held_ms[j] = s_held_ms[i]; j++; }
            break;
        }
        trace(e, t, "kept");
        out[nout++] = *e;
    }
    s_nheld = j;
    for (i = 0; i < nout; i++) deliver(&out[i], ctx);
}

int am_deck_wait_ms(int normal)
{
    Uint64 now, due;
    if (!s_nheld) return normal;
    now = SDL_GetTicks();
    due = s_held_ms[0] + PAIR_MS + 1;
    return due > now ? (int)(due - now) < normal ? (int)(due - now) : normal : 0;
}

int am_deck_filter(const SDL_Event *e)
{
    Uint32 id = 0;
    int key = 0;
    Uint64 t;
    const char *name;

    switch (e->type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        am_deck_pad_pressed(e->common.timestamp ? e->common.timestamp : SDL_GetTicksNS());
        return 0;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if ((e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) &&
            e->gaxis.value > 16384)
            am_deck_pad_pressed(e->common.timestamp ? e->common.timestamp : SDL_GetTicksNS());
        return 0;
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
        id = e->key.which; key = 1;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        id = e->button.which;
        break;
    default:
        return 0;                   /* mouse movement, the wheel, text, everything else: straight on */
    }
    if (!s_logged && !is_up(e)) { s_logged = 1; log_devices(); }
    if (!am_deck_active() || !SDL_HasGamepad() || (!key && id == SDL_TOUCH_MOUSEID)) return 0;
    t = ev_ms(e);
    if (key && e->key.scancode < SDL_SCANCODE_COUNT && s_steam_key[e->key.scancode]) {
        if (e->type == SDL_EVENT_KEY_DOWN) return 1;                    /* the desktop's repeat of a key Steam holds */
        if (!s_nheld) { s_steam_key[e->key.scancode] = 0; return 1; }  /* its release (else in order, below) */
    }
    if (key && e->type == SDL_EVENT_KEY_DOWN && e->key.repeat && !s_nheld) return 0;  /* a real key's repeat */
    name = id ? (key ? SDL_GetKeyboardNameForID(id) : SDL_GetMouseNameForID(id)) : NULL;
    if (steam_name(name)) { mark_steam(e); trace(e, t, "from a Steam device, dropped"); return 1; }
    if (s_pad_ms && t <= s_pad_ms + PAIR_MS && t + PAIR_MS >= s_pad_ms && !is_up(e)) {
        mark_steam(e);
        trace(e, t, "Steam's copy of a controller press, dropped");
        return 1;
    }
    if (s_nheld < HELD_MAX) {       /* wait: the controller's press may come just after */
        s_held[s_nheld] = *e;
        s_held_ms[s_nheld] = t;
        s_nheld++;
        return 1;
    }
    return 0;
}
