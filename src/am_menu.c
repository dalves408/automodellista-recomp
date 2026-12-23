/*
 * am_menu.c -- see am_menu.h.
 */
#include <stdio.h>
#include <string.h>

#include "am_menu.h"
#include "am_lang.h"
#include "am_ui.h"

enum { PAGE_VIDEO, PAGE_CONTROLS, PAGE_WHEEL, PAGE_TEXTURES, PAGE_COUNT };
static const char *const TAB_NAME[PAGE_COUNT] = { "video", "controls", "wheel", "textures" };

/* VIDEO: the options, then two buttons. CONTROLS: keyboard on/off, the
 * actions, "restore defaults". */
#define V_BTN1     OPT_VIDEO_COUNT
#define V_BTN2     (OPT_VIDEO_COUNT + 1)
#define V_COUNT    (OPT_VIDEO_COUNT + 2)
#define C_KEYBOARD 0
#define C_ACTION0  1
#define C_DEFAULTS (am_action_count + 1)
#define C_COUNT    (am_action_count + 2)
/* WHEEL: the wheel options, one row each. */
#define W_COUNT    (OPT_COUNT - OPT_WHEEL)

static AmMenuHost s_host;
static int s_page, s_sel, s_slot, s_listen;
static int s_pages = PAGE_TEXTURES;              /* TEXTURES only when the host has it (Config) */
static int s_val[OPT_COUNT], s_start_val[OPT_COUNT];
static AmKeyMap s_map;
static char s_status[200];
static int s_status_warn;
static int s_hover = -1, s_hover_slot = -1;

/* Where the last drawing put things. */
static RECT s_tab_r[PAGE_COUNT];
static RECT s_item_r[64], s_prev_r[64], s_next_r[64], s_slot_r[64][AM_KEY_SLOTS];

static int item_count(void)
{
    return s_page == PAGE_VIDEO ? V_COUNT : s_page == PAGE_WHEEL ? W_COUNT : s_page == PAGE_TEXTURES ? 1 : C_COUNT;
}

void am_menu_init(const AmMenuHost *host)
{
    int i;
    s_host = *host;
    s_pages = s_host.tex_info && !s_host.in_game ? PAGE_COUNT : PAGE_TEXTURES;
    for (i = 0; i < OPT_COUNT; i++)
        s_start_val[i] = am_opt_get(i, s_host.in_game);
    am_menu_reload();
}

void am_menu_reload(void)
{
    int i;
    for (i = 0; i < OPT_COUNT; i++)
        s_val[i] = am_opt_get(i, s_host.in_game);
    am_tr_set(s_val[OPT_LANGUAGE]);
    am_keys_load(&s_map);
    s_listen = 0;
    s_status[0] = 0;
    if (s_sel >= item_count()) s_sel = 0;
}

int am_menu_listening(void) { return s_listen; }

static void status(int warn, const char *fmt, const char *a, const char *b)
{
    snprintf(s_status, sizeof s_status, T(fmt), a ? T(a) : "", b ? T(b) : "");
    s_status_warn = warn;
}

/* ---- changing things ------------------------------------------------------ */

static void nudge(int opt, int dir)
{
    const AmOption *o = &am_options[opt];
    s_val[opt] = (s_val[opt] + dir + o->n) % o->n;
    if (opt == OPT_LANGUAGE) am_tr_set(s_val[opt]);      /* the menus change at once */
    if (!am_opt_set(opt, s_val[opt])) {
        status(1, "Could not save automodellista.ini.", NULL, NULL);
        return;
    }
    if (s_host.apply) s_host.apply(opt, s_val[opt]);
    if (s_host.in_game && o->when == AM_NEXT_START && s_val[opt] != s_start_val[opt])
        status(1, "Saved. The %s changes the next time you start the game.", o->label, NULL);
    else
        status(0, "Saved.", NULL, NULL);
}

static void keys_saved(void)
{
    if (!am_keys_save(&s_map))
        status(1, "Could not save automodellista.ini.", NULL, NULL);
    if (s_host.keys_changed) s_host.keys_changed(&s_map);
}

static void bind(int vk)
{
    int a = s_sel - C_ACTION0, from;
    const char *name = am_key_name(vk);
    s_listen = 0;
    if (!name) {
        status(1, "That key stays with the menu (Esc, F1, F11, Delete). Pick another.", NULL, NULL);
        return;
    }
    from = am_keys_bind(&s_map, a, s_slot, vk);
    if (from >= 0 && from != a)
        status(0, "%s now does this. It no longer does %s.", name, am_actions[from].label);
    else
        status(0, "%s now does %s.", name, am_actions[a].label);
    keys_saved();
}

static void activate(void)
{
    if (s_sel < 0) { s_sel = 0; return; }
    if (s_page == PAGE_VIDEO) {
        if (s_sel < OPT_VIDEO_COUNT) nudge(s_sel, 1);
        else if (s_sel == V_BTN1) { if (s_host.in_game) { if (s_host.close) s_host.close(); } else if (s_host.play) s_host.play(); }
        else if (s_sel == V_BTN2) { if (s_host.in_game) { if (s_host.quit) s_host.quit(); } else if (s_host.close) s_host.close(); }
        return;
    }
    if (s_page == PAGE_WHEEL) { nudge(OPT_WHEEL + s_sel, 1); return; }
    if (s_page == PAGE_TEXTURES) {
        AmTexInfo t;
        memset(&t, 0, sizeof t);
        s_host.tex_info(&t);
        if (t.state == AM_TEX_CURRENT) status(0, "The hi-res textures are installed.", NULL, NULL);
        else if (t.state != AM_TEX_CHECKING && t.state != AM_TEX_UNAVAILABLE && s_host.tex_go) {
            s_status[0] = 0;
            s_host.tex_go();
        }
        return;
    }
    if (s_sel == C_KEYBOARD) nudge(OPT_KEYBOARD, 1);
    else if (s_sel == C_DEFAULTS) {
        am_keys_defaults(&s_map);
        keys_saved();
        status(0, "Every key is back to its default.", NULL, NULL);
    } else {
        s_listen = 1;
        status(0, "Press the key for %s. Esc cancels, Delete clears.", am_actions[s_sel - C_ACTION0].label, NULL);
    }
}

static void set_page(int p)
{
    s_page = (p + s_pages) % s_pages;
    s_listen = 0;
    s_status[0] = 0;
    if (s_sel >= item_count()) s_sel = item_count() - 1;
}

static void move(int dir)
{
    if (s_sel < 0) { if (dir > 0) s_sel = 0; return; }
    s_sel += dir;
    if (s_sel < 0) s_sel = -1;                    /* up from the first row: the tabs */
    if (s_sel >= item_count()) s_sel = item_count() - 1;
    s_status[0] = 0;
}

static void sideways(int dir)
{
    if (s_sel < 0) { set_page(s_page + dir); return; }
    if (s_page == PAGE_VIDEO) {
        if (s_sel < OPT_VIDEO_COUNT) nudge(s_sel, dir);
    } else if (s_page == PAGE_WHEEL)
        nudge(OPT_WHEEL + s_sel, dir);
    else if (s_page == PAGE_TEXTURES)
        return;
    else if (s_sel == C_KEYBOARD)
        nudge(OPT_KEYBOARD, dir);
    else if (s_sel >= C_ACTION0 && s_sel < C_DEFAULTS)
        s_slot = dir > 0 ? 1 : 0;
}

int am_menu_key(int vk)
{
    if (s_listen) {
        if (vk == VK_ESCAPE) { s_listen = 0; s_status[0] = 0; }
        else if (vk == VK_DELETE) {
            s_listen = 0;
            am_keys_clear(&s_map, s_sel - C_ACTION0, s_slot);
            keys_saved();
            status(0, "Cleared.", NULL, NULL);
        } else if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS)
            return 1;
        else
            bind(vk);
        return 1;
    }
    switch (vk) {
    case VK_UP: move(-1); return 1;
    case VK_DOWN: move(1); return 1;
    case VK_LEFT: sideways(-1); return 1;
    case VK_RIGHT: sideways(1); return 1;
    case VK_PRIOR: set_page(s_page - 1); return 1;
    case VK_NEXT: case VK_TAB: set_page(s_page + 1); return 1;
    case VK_RETURN: case VK_SPACE: activate(); return 1;
    case VK_DELETE: case VK_BACK:
        if (s_page == PAGE_CONTROLS && s_sel >= C_ACTION0 && s_sel < C_DEFAULTS) {
            am_keys_clear(&s_map, s_sel - C_ACTION0, s_slot);
            keys_saved();
            status(0, "Cleared.", NULL, NULL);
        }
        return 1;
    }
    return 0;
}

void am_menu_pad(WORD pressed, WORD held)
{
    static DWORD repeat_at;
    static int repeat_dir;
    DWORD now = GetTickCount();
    if (s_listen) return;
    if (pressed & 0x0001) move(-1);
    if (pressed & 0x0002) move(1);
    if (pressed & 0x0004) sideways(-1);
    if (pressed & 0x0008) sideways(1);
    if (pressed & 0x1000) activate();
    if (pressed & 0x2000) { if (s_host.close) s_host.close(); return; }
    /* left/right repeat on a setting, after a short hold */
    if ((held & 0x000C) && s_sel >= 0 && s_page != PAGE_TEXTURES && !(s_page == PAGE_CONTROLS && s_sel != C_KEYBOARD)) {
        int dir = (held & 0x0008) ? 1 : -1;
        if (repeat_dir != dir) { repeat_dir = dir; repeat_at = now + 380; }
        else if (now >= repeat_at) { sideways(dir); repeat_at = now + 140; }
    } else
        repeat_dir = 0;
}

/* ---- mouse ------------------------------------------------------------------ */

static int hit_item(POINT p, int *slot)
{
    int i, n = item_count();
    *slot = -1;
    for (i = 0; i < n; i++) {
        if (s_page == PAGE_CONTROLS && i >= C_ACTION0 && i < C_DEFAULTS) {
            int k;
            for (k = 0; k < AM_KEY_SLOTS; k++)
                if (PtInRect(&s_slot_r[i][k], p)) { *slot = k; return i; }
        }
        if (PtInRect(&s_item_r[i], p)) return i;
    }
    return -1;
}

int am_menu_mouse(UINT msg, int x, int y, int wheel)
{
    POINT p;
    int i, slot, item;
    p.x = x; p.y = y;
    if (s_listen) return 0;
    if (msg == WM_MOUSEWHEEL) { move(wheel > 0 ? -1 : 1); return 1; }
    item = hit_item(p, &slot);
    if (msg == WM_MOUSEMOVE) {
        if (item == s_hover && slot == s_hover_slot) return 0;
        s_hover = item; s_hover_slot = slot;
        return 1;
    }
    if (msg != WM_LBUTTONDOWN && msg != WM_RBUTTONDOWN) return 0;
    for (i = 0; i < s_pages; i++)
        if (msg == WM_LBUTTONDOWN && PtInRect(&s_tab_r[i], p)) {
            if (i != s_page) { set_page(i); s_sel = 0; }
            return 1;
        }
    if (item < 0) return 0;
    if (s_sel != item) s_status[0] = 0;
    s_sel = item;
    if (s_page == PAGE_CONTROLS && slot >= 0) {
        s_slot = slot;
        if (msg == WM_LBUTTONDOWN) activate();
        else {
            am_keys_clear(&s_map, item - C_ACTION0, slot);
            keys_saved();
            status(0, "Cleared.", NULL, NULL);
        }
        return 1;
    }
    {
        int opt = s_page == PAGE_VIDEO ? (item < OPT_VIDEO_COUNT ? item : -1)
                : s_page == PAGE_WHEEL ? OPT_WHEEL + item
                : s_page == PAGE_TEXTURES ? -1
                : (item == C_KEYBOARD ? OPT_KEYBOARD : -1);
        if (opt >= 0) {
            if (msg == WM_RBUTTONDOWN || PtInRect(&s_prev_r[item], p)) nudge(opt, -1);
            else nudge(opt, 1);
        } else if (msg == WM_LBUTTONDOWN)
            activate();
    }
    return 1;
}

/* ---- drawing -------------------------------------------------------------------- */

static void help_for(char *out, size_t n)
{
    if (s_status[0]) { snprintf(out, n, "%s", s_status); return; }
    if (s_sel < 0) { snprintf(out, n, "%s", T("Left and right switch pages. Down picks a setting.")); return; }
    if (s_page == PAGE_VIDEO) {
        if (s_sel < OPT_VIDEO_COUNT)
            snprintf(out, n, "%s%s", T(am_options[s_sel].help),
                     am_options[s_sel].when == AM_NEXT_START && s_host.in_game ? T(" (Next start.)") : "");
        else if (s_sel == V_BTN1)
            snprintf(out, n, "%s", T(s_host.in_game ? "Close the menu and carry on. F1 or Esc also closes it."
                                                     : "Save and start Auto Modellista."));
        else
            snprintf(out, n, "%s", T(s_host.in_game ? "Leave Auto Modellista. Asks once more."
                                                     : "Close this window. Everything is saved already."));
        return;
    }
    if (s_page == PAGE_WHEEL) {
        const AmOption *o = &am_options[OPT_WHEEL + s_sel];
        snprintf(out, n, "%s%s", T(o->help), o->when == AM_NEXT_START && s_host.in_game ? T(" (Next start.)") : "");
        return;
    }
    if (s_page == PAGE_TEXTURES) {
        AmTexInfo t;
        memset(&t, 0, sizeof t);
        s_host.tex_info(&t);
        if (t.state == AM_TEX_BUSY)
            snprintf(out, n, "%s", T("Closing this window or pressing stop keeps what is downloaded. It goes on from there next time."));
        else if (t.state == AM_TEX_CURRENT)
            snprintf(out, n, "%s", T("The game uses them by itself. \"hi-res textures\" on the video page turns them off and on."));
        else
            snprintf(out, n, "%s", T("Downloads the pack from the project's GitHub page, checks it and unpacks it into the textures folder."));
        return;
    }
    if (s_sel == C_KEYBOARD) snprintf(out, n, "%s", T(am_options[OPT_KEYBOARD].help));
    else if (s_sel == C_DEFAULTS) snprintf(out, n, "%s", T("Put every key back the way it came."));
    else
        snprintf(out, n, T("%s. Enter or a click: press the new key. Right-click or Delete clears it."),
                 T(am_actions[s_sel - C_ACTION0].label));
}

static void draw_video(HDC dc, const AmFonts *f, const RECT *s, int rail_l, int rail_r)
{
    int i, x0 = s->left + am_px(f, 74), x1 = x0 + am_px(f, 470);
    int top = s->top + am_px(f, 54), pitch = am_px(f, 28), rh = am_px(f, 27);   /* 12 rows and 2 buttons */
    for (i = 0; i < V_COUNT; i++) {
        RECT row;
        int y = top + i * pitch + (i >= V_BTN1 ? am_px(f, 8) : 0);
        SetRect(&row, x0, y, x1, y + rh);
        s_item_r[i] = row;
        SetRect(&s_prev_r[i], 0, 0, 0, 0);
        SetRect(&s_next_r[i], 0, 0, 0, 0);
        if (i < OPT_VIDEO_COUNT) {
            const AmOption *o = &am_options[i];
            char v[64];
            snprintf(v, sizeof v, "%s%s", T(o->text[s_val[i]]),
                     s_host.in_game && o->when == AM_NEXT_START && s_val[i] != s_start_val[i] ? "*" : "");
            am_ui_row(dc, f, &row, T(o->label), v, i == s_sel, i == s_hover && i != s_sel,
                      i == s_sel ? rail_l : 0, rail_r, &s_prev_r[i], &s_next_r[i]);
        } else {
            const char *t = i == V_BTN1 ? (s_host.in_game ? "back to game" : "play")
                                        : (s_host.in_game ? "quit game" : "close");
            am_ui_button(dc, f, &row, T(t), i == s_sel, i == s_hover && i != s_sel, i == s_sel ? rail_l : 0, rail_r);
        }
    }
}

/* WHEEL: the wheel found and where its steering is, then the options. */
static void draw_wheel(HDC dc, const AmFonts *f, const RECT *s, int rail_l, int rail_r)
{
    int i, x0 = s->left + am_px(f, 74), x1 = x0 + am_px(f, 470);
    int top = s->top + am_px(f, 92), pitch = am_px(f, 29), rh = am_px(f, 27);
    char line[160];
    RECT st;
    double steer = 0;
    int have = 0;
    if (s_host.wheel_now) {
        char name[96];
        have = s_host.wheel_now(name, sizeof name, &steer);
        if (have) snprintf(line, sizeof line, "%s %s", T("Wheel:"), name);
        else snprintf(line, sizeof line, "%s", T("No wheel found. Plug it in; it is picked up within a second."));
    } else
        snprintf(line, sizeof line, "%s", T("The wheel is found when the game starts."));
    SetRect(&st, x0, s->top + am_px(f, 46), x1, s->top + am_px(f, 68));
    am_ui_text(dc, f->small, AM_C_NAVY, &st, line, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (have) {   /* the steering the game gets: a bar, centre mark, full lock at the ends */
        RECT bar, fill;
        HBRUSH bg = CreateSolidBrush(RGB(160, 166, 206)), fg = CreateSolidBrush(AM_C_GOLD), mk = CreateSolidBrush(AM_C_NAVY);
        int cx, w;
        if (steer < -1) steer = -1;
        if (steer > 1) steer = 1;
        SetRect(&bar, x0, s->top + am_px(f, 70), x1, s->top + am_px(f, 80));
        cx = (bar.left + bar.right) / 2;
        w = (int)(steer * (bar.right - bar.left) / 2);
        FillRect(dc, &bar, bg);
        SetRect(&fill, w < 0 ? cx + w : cx, bar.top, w < 0 ? cx : cx + w, bar.bottom);
        FillRect(dc, &fill, fg);
        SetRect(&fill, cx - 1, bar.top - am_px(f, 2), cx + 1, bar.bottom + am_px(f, 2));
        FillRect(dc, &fill, mk);
        DeleteObject(bg); DeleteObject(fg); DeleteObject(mk);
    }
    for (i = 0; i < W_COUNT; i++) {
        const AmOption *o = &am_options[OPT_WHEEL + i];
        RECT row;
        char v[64];
        int y = top + i * pitch;
        SetRect(&row, x0, y, x1, y + rh);
        s_item_r[i] = row;
        SetRect(&s_prev_r[i], 0, 0, 0, 0);
        SetRect(&s_next_r[i], 0, 0, 0, 0);
        snprintf(v, sizeof v, "%s%s", T(o->text[s_val[OPT_WHEEL + i]]),
                 s_host.in_game && o->when == AM_NEXT_START && s_val[OPT_WHEEL + i] != s_start_val[OPT_WHEEL + i] ? "*" : "");
        am_ui_row(dc, f, &row, T(o->label), v, i == s_sel, i == s_hover && i != s_sel,
                  i == s_sel ? rail_l : 0, rail_r, &s_prev_r[i], &s_next_r[i]);
    }
}

/* TEXTURES (Config): what the hi-res pack is, where it stands, a progress bar while it comes, one button. */
static void draw_textures(HDC dc, const AmFonts *f, const RECT *s, int rail_l, int rail_r)
{
    int x0 = s->left + am_px(f, 74), x1 = s->right - am_px(f, 74), y = s->top + am_px(f, 50);
    int xs = x0 + am_px(f, 420);                  /* the state, its bar and the button: left of the emblem */
    AmTexInfo t;
    RECT r;
    char line[320];
    const char *btn;
    memset(&t, 0, sizeof t);
    s_host.tex_info(&t);
    SetRect(&r, x0, y, x1, y + am_px(f, 30));
    am_ui_section(dc, f, &r, T("HI-RES TEXTURE PACK"));
    y += am_px(f, 36);
    SetRect(&r, x0, y, x1, y + am_px(f, 66));
    am_ui_text(dc, f->small, AM_C_NAVY, &r,
               T("The game's textures redrawn at up to four times their size. About 2.1 GB once unpacked, in the "
                 "textures folder beside the game. Optional: the game looks as it always did without them."),
               DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    y += am_px(f, 74);
    switch (t.state) {
    case AM_TEX_CHECKING: snprintf(line, sizeof line, "%s", T("Looking at the textures folder...")); break;
    case AM_TEX_NONE: snprintf(line, sizeof line, "%s", t.text[0] ? T(t.text) : T("Not installed.")); break;
    case AM_TEX_OLDER:
        snprintf(line, sizeof line, "%s", t.text[0] ? T(t.text) : T("An older revision is installed. An update brings it up to date."));
        break;
    case AM_TEX_CURRENT:
        snprintf(line, sizeof line, T("Installed (revision %s)."), t.revision[0] ? t.revision : "?");
        break;
    case AM_TEX_BUSY: snprintf(line, sizeof line, "%s", t.text[0] ? t.text : T("Starting...")); break;
    case AM_TEX_FAILED: snprintf(line, sizeof line, "%s", t.text[0] ? t.text : T("The texture pack could not be installed.")); break;
    default: snprintf(line, sizeof line, "%s", T("This copy of Config cannot install the texture pack. Use the texture pack Setup.")); break;
    }
    SetRect(&r, x0, y, xs, y + am_px(f, 44));
    am_ui_text(dc, f->small, t.state == AM_TEX_FAILED ? AM_C_RED : AM_C_NAVY, &r, line, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    y += am_px(f, 48);
    if (t.state == AM_TEX_BUSY) {   /* the bar: gold over the pale track */
        RECT bar, fill;
        HBRUSH bg = CreateSolidBrush(RGB(160, 166, 206)), fg = CreateSolidBrush(AM_C_GOLD);
        SetRect(&bar, x0, y, xs, y + am_px(f, 12));
        FillRect(dc, &bar, bg);
        if (t.permille > 0) {
            fill = bar;
            fill.right = bar.left + (int)((long long)(bar.right - bar.left) * (t.permille > 1000 ? 1000 : t.permille) / 1000);
            FillRect(dc, &fill, fg);
        }
        DeleteObject(bg); DeleteObject(fg);
    }
    y += am_px(f, 26);
    btn = t.state == AM_TEX_BUSY ? "stop" : t.state == AM_TEX_CURRENT ? "installed"
        : t.state == AM_TEX_OLDER ? "update" : t.state == AM_TEX_FAILED ? "try again" : "download";
    if (t.download[0] && (t.state == AM_TEX_NONE || t.state == AM_TEX_OLDER || t.state == AM_TEX_FAILED))
        snprintf(line, sizeof line, "%s (%s)", T(btn), t.download);
    else
        snprintf(line, sizeof line, "%s", T(btn));
    SetRect(&r, x0, y, x0 + am_px(f, 330), y + am_px(f, 27));
    s_item_r[0] = r;
    SetRect(&s_prev_r[0], 0, 0, 0, 0);
    SetRect(&s_next_r[0], 0, 0, 0, 0);
    if (t.state == AM_TEX_CHECKING || t.state == AM_TEX_UNAVAILABLE)
        am_ui_button_off(dc, f, &r, line);
    else
        am_ui_button(dc, f, &r, line, s_sel == 0, s_hover == 0 && s_sel != 0, s_sel == 0 ? rail_l : 0, rail_r);
}

static void draw_controls(HDC dc, const AmFonts *f, const RECT *s)
{
    int gap = am_px(f, 26), xl = s->left + am_px(f, 46), xr = s->right - am_px(f, 46);
    int cw = (xr - xl - gap) / 2, top = s->top + am_px(f, 50), pitch = am_px(f, 33), rh = am_px(f, 29);
    int col, y[2], sec_done[3] = { 0, 0, 0 };
    static const char *const SEC[3] = { "DRIVING", "CAR & CAMERA", "MENUS" };
    int i;
    y[0] = y[1] = top;

    /* keyboard on/off heads the left column */
    {
        RECT row;
        char v[32];
        SetRect(&row, xl, y[0], xl + cw, y[0] + rh);
        s_item_r[C_KEYBOARD] = row;
        snprintf(v, sizeof v, "%s", T(am_options[OPT_KEYBOARD].text[s_val[OPT_KEYBOARD]]));
        am_ui_row(dc, f, &row, T(am_options[OPT_KEYBOARD].label), v, s_sel == C_KEYBOARD,
                  s_hover == C_KEYBOARD && s_sel != C_KEYBOARD, 0, 0, &s_prev_r[C_KEYBOARD], &s_next_r[C_KEYBOARD]);
        y[0] += pitch + am_px(f, 4);
    }
    for (i = 0; i < am_action_count; i++) {
        const AmAction *a = &am_actions[i];
        int it = C_ACTION0 + i, k, sel = s_sel == it, x;
        RECT row, lab;
        col = a->section == AM_SEC_DRIVING ? 0 : 1;
        x = col ? xl + cw + gap : xl;
        if (!sec_done[a->section]) {
            RECT h;
            SetRect(&h, x, y[col], x + cw, y[col] + pitch);
            am_ui_section(dc, f, &h, T(SEC[a->section]));
            y[col] += pitch;
            sec_done[a->section] = 1;
        }
        SetRect(&row, x, y[col], x + cw, y[col] + rh);
        s_item_r[it] = row;
        {   /* the action's pill: navy with the dashed gold edge when selected */
            HBRUSH br;
            HPEN pen;
            HGDIOBJ ob, op;
            COLORREF fillc = sel ? AM_C_NAVY : (s_hover == it ? RGB(178, 184, 222) : RGB(160, 166, 206));
            br = CreateSolidBrush(fillc);
            pen = CreatePen(PS_INSIDEFRAME, am_px(f, sel ? 3 : 2), sel ? AM_C_GOLD : RGB(36, 62, 140));
            ob = SelectObject(dc, br); op = SelectObject(dc, pen);
            RoundRect(dc, row.left, row.top, row.right, row.bottom, rh, rh);
            SelectObject(dc, ob); SelectObject(dc, op);
            DeleteObject(br); DeleteObject(pen);
        }
        am_ui_glyph(dc, f, row.left + am_px(f, 8), (row.top + row.bottom) / 2, rh - am_px(f, 6), a->button);
        lab = row;
        lab.left += am_px(f, 8) + (rh - am_px(f, 6)) * (!strcmp(a->button, "BACK") || !strcmp(a->button, "START") ? 2 : 1)
                  + am_px(f, 8);
        lab.right = row.right - AM_KEY_SLOTS * am_px(f, 84) - am_px(f, 10);
        {
            RECT sh = lab;
            OffsetRect(&sh, 1, 1);
            am_ui_text(dc, f->key, RGB(64, 70, 118), &sh, T(a->label), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            am_ui_text(dc, f->key, AM_C_WHITE, &lab, T(a->label), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        for (k = 0; k < AM_KEY_SLOTS; k++) {
            RECT sr;
            int sx = row.right - am_px(f, 6) - (AM_KEY_SLOTS - k) * am_px(f, 84) + am_px(f, 4);
            int vk = s_map.vk[i][k];
            SetRect(&sr, sx, row.top + am_px(f, 3), sx + am_px(f, 78), row.bottom - am_px(f, 3));
            s_slot_r[it][k] = sr;
            am_ui_keyslot(dc, f, &sr, vk ? am_key_name(vk) : NULL, sel && s_slot == k, sel && s_slot == k && s_listen,
                          s_hover == it && s_hover_slot == k);
        }
        y[col] += pitch;
    }
    {
        RECT b;
        int x = xl + cw + gap;
        y[1] += am_px(f, 4);
        SetRect(&b, x + cw / 4, y[1], x + cw - cw / 4, y[1] + rh);
        s_item_r[C_DEFAULTS] = b;
        am_ui_button(dc, f, &b, T("restore defaults"), s_sel == C_DEFAULTS, s_hover == C_DEFAULTS && s_sel != C_DEFAULTS, 0, 0);
    }
}

void am_menu_draw(HDC dc, int w, int h)
{
    AmFonts f;
    RECT all, s, info;
    float sc = (float)w / 960.0f;
    int i, x;
    char help[260];

    if ((float)h / 640.0f < sc) sc = (float)h / 640.0f;
    am_fonts_make(&f, sc);
    SetRect(&all, 0, 0, w, h);
    am_ui_backdrop(dc, &f, &all, &s);

    /* the page tags across the top edge of the screen, the game's way */
    x = s.left + am_px(&f, 30);
    for (i = 0; i < s_pages; i++) {
        int big = i == s_page;
        int y = s.top - am_px(&f, big ? 30 : 12);
        x += am_ui_tag(dc, &f, x, y, T(TAB_NAME[i]), big, big, 0, &s_tab_r[i]) + am_px(&f, 6);
    }
    am_ui_legend(dc, &f, s.right - am_px(&f, 60), s.top + am_px(&f, 12), T("ok"), s_host.in_game ? T("back") : NULL);
    if (s_host.music_now) {                       /* the song playing, above the panel's right end */
        char now[64], line[96];
        const char *m = s_host.music_now(now, sizeof now);
        RECT mr;
        if (m) {
            snprintf(line, sizeof line, "%s %s", T("Music:"), m);
            SetRect(&mr, x, s.top - am_px(&f, 30), s.right - am_px(&f, 30), s.top - am_px(&f, 4));
            am_ui_text(dc, f.small, AM_C_WHITE, &mr, line, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }

    if (s_page == PAGE_VIDEO) draw_video(dc, &f, &s, all.left, all.right);
    else if (s_page == PAGE_WHEEL) draw_wheel(dc, &f, &s, all.left, all.right);
    else if (s_page == PAGE_TEXTURES) draw_textures(dc, &f, &s, all.left, all.right);
    else draw_controls(dc, &f, &s);

    SetRect(&info, s.left + am_px(&f, 60), s.bottom - am_px(&f, 82), s.right - am_px(&f, 60), s.bottom - am_px(&f, 16));
    help_for(help, sizeof help);
    am_ui_infobox(dc, &f, &info, help, s_status[0] && s_status_warn);
    am_fonts_free(&f);
}
