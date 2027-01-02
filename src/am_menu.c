/*
 * am_menu.c -- see am_menu.h.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_menu.h"
#include "am_lang.h"
#include "am_ui.h"

enum { PAGE_VIDEO, PAGE_CONTROLS, PAGE_WHEEL, PAGE_WBUTTONS, PAGE_TEXTURES, PAGE_LIVE, PAGE_REPORT, PAGE_COUNT };
static const char *const TAB_NAME[PAGE_COUNT] = { "video", "controls", "wheel", "wheel buttons", "textures", "xbox live", "report" };
/* The pages with text and one button. */
#define ONE_BUTTON(p) ((p) == PAGE_TEXTURES || (p) == PAGE_LIVE || (p) == PAGE_REPORT)

/* VIDEO: the options, then two buttons. CONTROLS: keyboard on/off, what
 * a controller's triggers do, the buttons swapped, the button symbols, tilt steering, the actions, "restore defaults". */
#define V_BTN1     OPT_VIDEO_COUNT
#define V_BTN2     (OPT_VIDEO_COUNT + 1)
#define V_COUNT    (OPT_VIDEO_COUNT + 2)
#define C_KEYBOARD 0
#define C_TRIGGERS 1
#define C_SWAP     2
#define C_PROMPTS  3
#define C_GYRO     4
#define C_GYRO_SENS 5
#define C_GYRO_DEAD 6
#define C_ACTION0  7
#define C_DEFAULTS (C_ACTION0 + am_action_count)
#define C_TOUCH    (C_DEFAULTS + 1)             /* only where there are on-screen controls */
#define C_COUNT    (C_DEFAULTS + 1 + (s_host.touch_edit != NULL))
/* WHEEL BUTTONS: the wheel to use, one row an action (AM_WB_*), two buttons. */
#define B_DEVICE   0
#define B_ACTION0  1
#define B_GUIDE    (B_ACTION0 + AM_WB_SHOWN)
#define B_DEFAULTS (B_GUIDE + 1)
#define B_COUNT    (B_GUIDE + 2)

static AmMenuHost s_host;
static void learn_stop(void);
static int s_page, s_sel, s_slot, s_listen;
static int s_tab[PAGE_COUNT], s_pages;           /* the pages this host has, in order */
static int s_learn = -1, s_guide, s_let_go;      /* WHEEL BUTTONS: waiting for this AM_WB_*'s input; step by step */
static DWORD s_learn_at;
static int s_pad_wait;                           /* a button that was just assigned is still down */
static int s_val[OPT_COUNT], s_start_val[OPT_COUNT];
static AmKeyMap s_map;
static char s_status[200];
static int s_status_warn;
static int s_hover = -1, s_hover_slot = -1;

/* Where the last drawing put things. */
static RECT s_tab_r[PAGE_COUNT];
static RECT s_item_r[64], s_prev_r[64], s_next_r[64], s_slot_r[64][AM_KEY_SLOTS];

/* The WHEEL page's settings, top to bottom: those that count with the car handling picked. */
static int wheel_rows(int *opt)
{
    static const int ROW[] = { OPT_WHEEL, OPT_HANDLING, OPT_WHEEL_LOCK, OPT_WHEEL_RANGE, OPT_WHEEL_CURVE, OPT_WHEEL_DEADZONE,
        OPT_WHEEL_GAME_DZ, OPT_WHEEL_PULSE, OPT_WHEEL_PEDALS, OPT_WHEEL_FORCES, OPT_WHEEL_FFB, OPT_WHEEL_SHAKE,
        OPT_WHEEL_ENGINE, OPT_WHEEL_CLUTCH, OPT_WHEEL_TYPE };
    int i, n = 0, jp = s_val[OPT_HANDLING] == 0;
    for (i = 0; i < (int)(sizeof ROW / sizeof ROW[0]); i++) {
        if (jp ? ROW[i] == OPT_WHEEL_GAME_DZ || ROW[i] == OPT_WHEEL_PULSE
               : ROW[i] == OPT_WHEEL_PEDALS || ROW[i] == OPT_WHEEL_FORCES || ROW[i] == OPT_WHEEL_ENGINE) continue;
        if (opt) opt[n] = ROW[i];
        n++;
    }
    return n;
}

static int wheel_opt(int row)
{
    int o[OPT_COUNT], n = wheel_rows(o);
    return o[row < 0 ? 0 : row < n ? row : n - 1];
}

/* The CONTROLS page's settings; -1 another row. */
static int controls_opt(int row) { return row == C_KEYBOARD ? OPT_KEYBOARD : row == C_TRIGGERS ? OPT_TRIGGERS : row == C_SWAP ? OPT_SWAP : row == C_PROMPTS ? OPT_PROMPTS
    : row >= C_GYRO && row <= C_GYRO_DEAD ? OPT_GYRO + row - C_GYRO : -1; }

static int item_count(void)
{
    return s_page == PAGE_VIDEO ? V_COUNT : s_page == PAGE_WHEEL ? wheel_rows(NULL) : s_page == PAGE_WBUTTONS ? B_COUNT
         : ONE_BUTTON(s_page) ? 1 : C_COUNT;
}

void am_menu_init(const AmMenuHost *host)
{
    int i;
    s_host = *host;
    for (i = s_pages = 0; i < PAGE_COUNT; i++)
        if ((i != PAGE_WBUTTONS || s_host.wheel_ui) && (i != PAGE_TEXTURES || s_host.tex_info) && (i != PAGE_LIVE || s_host.insignia)
            && (i != PAGE_REPORT || s_host.report))
            s_tab[s_pages++] = i;
    am_borders_scan();
    for (i = 0; i < OPT_COUNT; i++)
        s_start_val[i] = am_opt_get(i, s_host.in_game);
    am_menu_reload();
}

void am_menu_reload(void)
{
    int i;
    am_borders_scan();                                   /* a picture may have been added since */
    for (i = 0; i < OPT_COUNT; i++)
        s_val[i] = am_opt_get(i, s_host.in_game);
    am_tr_set(s_val[OPT_LANGUAGE]);
    am_keys_load(&s_map);
    s_listen = 0;
    if (s_learn >= 0) learn_stop();
    s_status[0] = 0;
    if (s_sel >= item_count()) s_sel = 0;
}

int am_menu_listening(void) { return s_listen || s_learn >= 0; }

static void status(int warn, const char *fmt, const char *a, const char *b)
{
    snprintf(s_status, sizeof s_status, T(fmt), a ? T(a) : "", b ? T(b) : "");
    s_status_warn = warn;
}

/* ---- WHEEL BUTTONS: which of the wheel's inputs does what ----------------- */

static const char *const WB_NAME[AM_WB_SHOWN] = {
    "steering", "accelerator", "brake", "clutch", "up shift", "down shift", "emergency brake",
    "gear 1", "gear 2", "gear 3", "gear 4", "gear 5", "gear 6", "reverse",
    "rear view", "change view", "hazard lights", "horn", "start / pause",
    "menu ok", "menu back", "menu up", "menu down", "menu left", "menu right" };

static const AmWheelUi *wheel_ui(void) { return s_host.wheel_ui ? s_host.wheel_ui() : NULL; }

static int is_gear(int w) { return w >= AM_WB_GEAR1 && w <= AM_WB_REVERSE; }

/* What to do on the wheel now, in the info box. */
static void learn_text(char *out, size_t n)
{
    char what[160], num[24] = "";
    int w = s_learn;
    if (s_let_go) snprintf(what, sizeof what, "%s", T("Got it. Now let go of it."));
    else if (w == AM_WB_STEER) snprintf(what, sizeof what, "%s", T("Turn the wheel to the right."));
    else snprintf(what, sizeof what, T(w == AM_WB_GAS || w == AM_WB_BRAKE || w == AM_WB_CLUTCH
                                       ? "Press the pedal all the way down, then let go: %s."
                                       : is_gear(w) ? "Put the shifter in this gear: %s."
                                       : "Press the wheel's button for this: %s."), T(WB_NAME[w]));
    if (s_guide) snprintf(num, sizeof num, "%d/%d  ", w + 1, AM_WB_SHOWN);
    snprintf(out, n, "%s%s %s", num, what,
             T(s_guide ? "Enter or a click skips it, Esc stops." : "Esc cancels, Delete clears."));
}

static void learn_stop(void)
{
    const AmWheelUi *u = wheel_ui();
    if (s_learn >= 0 && u) u->learn(-1);
    s_learn = -1;
    s_guide = s_let_go = 0;
    s_pad_wait = 1;                               /* the wheel's own buttons work the menu again once let go */
}

static void learn_start(int w, int guide)
{
    const AmWheelUi *u = wheel_ui();
    if (!u || !u->now(NULL, 0, NULL)) {
        learn_stop();
        status(1, "No wheel found. Plug it in; it is picked up within a second.", NULL, NULL);
        return;
    }
    s_learn = w;
    s_guide = guide;
    s_let_go = 0;
    s_learn_at = GetTickCount();
    s_status[0] = 0;
    s_sel = B_ACTION0 + w;
    u->learn(w);
}

/* Step by step: on to the next. No first gear: no H shifter, so none of its gears. */
static void learn_next(int skipped)
{
    int w = s_learn + 1;
    if (skipped && s_learn == AM_WB_GEAR1) w = AM_WB_REVERSE + 1;
    if (w < AM_WB_SHOWN) { learn_start(w, 1); return; }
    learn_stop();
    status(0, "All set. Pick any one here to change it.", NULL, NULL);
}

static int learn_key(int vk)
{
    const AmWheelUi *u = wheel_ui();
    int w = s_learn;
    if (vk == VK_ESCAPE) learn_stop();
    else if (s_guide) {
        if (vk == VK_RETURN || vk == VK_SPACE) learn_next(1);
    } else if (vk == VK_DELETE && u) {
        learn_stop();
        u->clear(w);
        status(0, "Cleared.", NULL, NULL);
    }
    return 1;
}

/* On one of the tilt steering rows: the live test stands where the right column's keys are. */
static int gyro_page(void)
{
    return s_page == PAGE_CONTROLS && s_host.gyro_now && s_sel >= C_GYRO && s_sel <= C_GYRO_DEAD;
}

int am_menu_tick(void)
{
    const AmWheelUi *u = wheel_ui();
    static unsigned seen;
    unsigned h = 0;
    double steer = 0;
    int r, from = -1, i, w = s_learn;
    if (gyro_page()) {               /* the live test follows the hand */
        static int was;
        double deg = 0;
        int now = s_host.gyro_now(&deg, &steer) ? 1 + ((int)(deg * 2 + 1000) << 10 | (int)(steer * 200 + 300)) : 0;
        if (now != was) { was = now; return 1; }
        return 0;
    }
    if (!u) return 0;
    r = u->poll(&from);
    if (w >= 0) {
        if (r == AM_WL_IDLE) {
            learn_stop();
            status(1, "No wheel found. Plug it in; it is picked up within a second.", NULL, NULL);
            return 1;
        }
        if (r == AM_WL_DONE) {
            if (s_guide) learn_next(0);
            else {
                learn_stop();
                if (from >= 0) status(0, "Saved: %s. That input no longer does %s.", WB_NAME[w], WB_NAME[from]);
                else status(0, "Saved: %s.", WB_NAME[w], NULL);
            }
            return 1;
        }
        if ((r == AM_WL_LET_GO) != s_let_go) { s_let_go = !s_let_go; return 1; }
        if (s_guide && r == AM_WL_WAIT && GetTickCount() - s_learn_at > 12000) { learn_next(1); return 1; }
    }
    /* the live bars */
    if (s_page == PAGE_WHEEL) {
        u->now(NULL, 0, &steer);
        h = (unsigned)(int)(steer * 200 + 1000);
    } else if (s_page == PAGE_WBUTTONS)
        for (i = 0; i < AM_WB_SHOWN; i++) {
            AmWheelBind b;
            u->get(i, &b);
            h = h * 31 + (unsigned)(int)(b.value * 50 + 100);
        }
    if (h == seen) return 0;
    seen = h;
    return 1;
}

static void wb_clear(int item)
{
    const AmWheelUi *u = wheel_ui();
    if (!u || item < B_ACTION0 || item >= B_GUIDE || !u->now(NULL, 0, NULL)) return;
    u->clear(item - B_ACTION0);
    status(0, "Cleared.", NULL, NULL);
}

static void wheel_device(int dir)
{
    const AmWheelUi *u = wheel_ui();
    char name[96];
    if (!u) return;
    u->device(dir, name, sizeof name);
    status(0, "Saved.", NULL, NULL);
}

/* The row the way dir points: 1 left, 2 right, 3 up, 4 down. -1: none. */
static int wb_beside(int dir)
{
    const RECT *a = &s_item_r[s_sel];
    int i, best = -1, far_ = 1 << 30, ax = (a->left + a->right) / 2, ay = (a->top + a->bottom) / 2;
    for (i = 0; i < B_COUNT; i++) {
        const RECT *b = &s_item_r[i];
        int dx = (b->left + b->right) / 2 - ax, dy = (b->top + b->bottom) / 2 - ay, d;
        if (i == s_sel) continue;
        if (dir <= 2) {
            if (dir == 1 ? b->right > a->left : b->left < a->right) continue;
            d = abs(dx) + 4 * abs(dy);
        } else {
            if (dir == 3 ? b->bottom > a->top + 2 : b->top < a->bottom - 2) continue;
            if (b->right <= a->left || b->left >= a->right) continue;      /* another column */
            d = 4 * abs(dy) + abs(dx);
        }
        if (d < far_) { far_ = d; best = i; }
    }
    return best;
}

static void bind_text(const AmWheelBind *b, int k, char *out, size_t n)
{
    static const char *const DIR[4] = { "\xE2\x86\x91", "\xE2\x86\x92", "\xE2\x86\x93", "\xE2\x86\x90" };   /* arrows */
    char t[48];
    if (b->other[k] < 0) { snprintf(out, n, "%s", T("unplugged")); return; }
    if (b->kind[k] == AM_WK_AXIS) snprintf(t, sizeof t, "%s %d", T("axis"), b->n[k]);
    else if (b->kind[k] == AM_WK_BUTTON) snprintf(t, sizeof t, "%s %d", T("button"), b->n[k]);
    else if (b->n[k]) snprintf(t, sizeof t, "%s %d %s", T("d-pad"), b->n[k], DIR[b->dir[k] & 3]);
    else snprintf(t, sizeof t, "%s %s", T("d-pad"), DIR[b->dir[k] & 3]);
    snprintf(out, n, "%s%s", b->other[k] ? "USB " : "", t);
}

static void draw_wbuttons(HDC dc, const AmFonts *f, const RECT *s)
{
    const AmWheelUi *u = wheel_ui();
    int gap = am_px(f, 14), xl = s->left + am_px(f, 34), xr = s->right - am_px(f, 34);
    int cw = (xr - xl - 2 * gap) / 3, top = s->top + am_px(f, 46), pitch = am_px(f, 29), rh = am_px(f, 26);
    static const struct { int from, to, col; const char *name; } SEC[4] = {
        { AM_WB_STEER, AM_WB_EBRAKE, 0, "DRIVING" }, { AM_WB_GEAR1, AM_WB_REVERSE, 1, "H SHIFTER" },
        { AM_WB_REAR, AM_WB_START, 2, "CAR & CAMERA" }, { AM_WB_OK, AM_WB_RIGHT, 2, "MENUS" } };
    int y[3], i, k, have;
    char name[96] = "", line[160];
    RECT r;

    for (i = 0; i < B_COUNT; i++) { SetRect(&s_prev_r[i], 0, 0, 0, 0); SetRect(&s_next_r[i], 0, 0, 0, 0); }
    have = u && u->now(name, sizeof name, NULL);
    SetRect(&r, xl, top, xl + 2 * cw + gap, top + rh);
    s_item_r[B_DEVICE] = r;
    if (!u) snprintf(line, sizeof line, "%s", T("off"));
    else {
        char pick[96];
        if (u->device(0, pick, sizeof pick)) snprintf(line, sizeof line, "%s", pick);
        else snprintf(line, sizeof line, "%s", T("automatic"));
    }
    am_ui_row(dc, f, &r, T("wheel"), line, s_sel == B_DEVICE, s_hover == B_DEVICE && s_sel != B_DEVICE, 0, 0,
              &s_prev_r[B_DEVICE], &s_next_r[B_DEVICE]);
    SetRect(&r, xl, top + am_px(f, 28), xl + 2 * cw + gap, top + am_px(f, 46));
    if (!u) snprintf(line, sizeof line, "%s", T("Racing wheels are off. Turn \"racing wheel\" on and start the game again."));
    else if (have) snprintf(line, sizeof line, "%s %s", T("Wheel:"), name);
    else snprintf(line, sizeof line, "%s", T("No wheel found. Plug it in; it is picked up within a second."));
    am_ui_text(dc, f->small, AM_C_NAVY, &r, line, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    y[0] = y[1] = top + am_px(f, 46);
    y[2] = top;
    for (k = 0; k < 4; k++) {
        int c = SEC[k].col, x = xl + c * (cw + gap);
        SetRect(&r, x, y[c], x + cw, y[c] + rh);
        am_ui_section(dc, f, &r, T(SEC[k].name));
        y[c] += pitch;
        for (i = SEC[k].from; i <= SEC[k].to; i++) {
            int it = B_ACTION0 + i, sel = s_sel == it, n, sw = am_px(f, 112);
            AmWheelBind b;
            RECT row, lab, slot, bar;
            char v[96] = "";
            HBRUSH br;
            HPEN pen;
            HGDIOBJ ob, op;
            memset(&b, 0, sizeof b);
            n = have ? u->get(i, &b) : 0;
            SetRect(&row, x, y[c], x + cw, y[c] + rh);
            s_item_r[it] = row;
            br = CreateSolidBrush(sel ? AM_C_NAVY : s_hover == it ? RGB(178, 184, 222) : RGB(160, 166, 206));
            pen = CreatePen(PS_INSIDEFRAME, am_px(f, sel ? 3 : 2), sel ? AM_C_GOLD : RGB(36, 62, 140));
            ob = SelectObject(dc, br); op = SelectObject(dc, pen);
            RoundRect(dc, row.left, row.top, row.right, row.bottom, rh, rh);
            SelectObject(dc, ob); SelectObject(dc, op);
            DeleteObject(br); DeleteObject(pen);
            SetRect(&lab, row.left + am_px(f, 12), row.top, row.right - sw - am_px(f, 8), row.bottom);
            OffsetRect(&lab, 1, 1);
            am_ui_text(dc, f->key, RGB(64, 70, 118), &lab, T(WB_NAME[i]), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            OffsetRect(&lab, -1, -1);
            am_ui_text(dc, f->key, AM_C_WHITE, &lab, T(WB_NAME[i]), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetRect(&slot, row.right - sw - am_px(f, 4), row.top + am_px(f, 3), row.right - am_px(f, 4), row.bottom - am_px(f, 3));
            if (n > 0) {
                bind_text(&b, 0, v, sizeof v);
                if (n > 1 && b.kind[1] == b.kind[0] && b.kind[0] == AM_WK_BUTTON && b.other[0] == b.other[1])
                    snprintf(v + strlen(v), sizeof v - strlen(v), ", %d", b.n[1]);
                else if (n > 1)
                    snprintf(v + strlen(v), sizeof v - strlen(v), " +");
            }
            if (s_learn == i) {
                am_ui_keyslot(dc, f, &slot, NULL, sel, s_let_go ? "OK" : "...", 0);
                y[c] += pitch;
                continue;
            }
            am_ui_keyslot(dc, f, &slot, "", sel, NULL, s_hover == it);
            if (have) {                           /* live: how far it is pressed or turned, behind the text */
                int l = slot.left + am_px(f, 8), w = slot.right - slot.left - am_px(f, 16), at = (int)(b.value * w);
                br = CreateSolidBrush(sel ? RGB(40, 96, 176) : RGB(250, 206, 104));
                if (i == AM_WB_STEER) {
                    int cx = l + w / 2;
                    at /= 2;
                    SetRect(&bar, at < 0 ? cx + at : cx, slot.top + am_px(f, 3), at < 0 ? cx : cx + at, slot.bottom - am_px(f, 3));
                } else
                    SetRect(&bar, l, slot.top + am_px(f, 3), l + at, slot.bottom - am_px(f, 3));
                if (bar.right > bar.left) FillRect(dc, &bar, br);
                DeleteObject(br);
            }
            am_ui_text(dc, f->key, sel ? AM_C_WHITE : v[0] ? AM_C_NAVY : RGB(150, 154, 184), &slot, v[0] ? v : "-",
                       DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            y[c] += pitch;
        }
    }
    for (k = 0; k < 2; k++) {
        int it = k ? B_DEFAULTS : B_GUIDE, x = xl + k * (cw + gap);
        SetRect(&r, x, y[k] + am_px(f, 10), x + cw, y[k] + am_px(f, 10) + rh);
        s_item_r[it] = r;
        if (have) am_ui_button(dc, f, &r, T(k ? "restore defaults" : "set up the wheel"), s_sel == it, s_hover == it && s_sel != it, 0, 0);
        else am_ui_button_off(dc, f, &r, T(k ? "restore defaults" : "set up the wheel"));
    }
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
    if (s_page == PAGE_WHEEL) { nudge(wheel_opt(s_sel), 1); return; }
    if (s_page == PAGE_WBUTTONS) {
        const AmWheelUi *u = wheel_ui();
        if (s_sel == B_DEVICE) wheel_device(1);
        else if (s_sel == B_GUIDE) learn_start(0, 1);
        else if (s_sel == B_DEFAULTS) {
            if (!u || !u->now(NULL, 0, NULL)) return;
            u->defaults();
            status(0, "The wheel's buttons and pedals are back to their defaults.", NULL, NULL);
        } else learn_start(s_sel - B_ACTION0, 0);
        return;
    }
    if (s_page == PAGE_LIVE) { s_host.insignia(); return; }
    if (s_page == PAGE_REPORT) { s_host.report(); return; }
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
    if (controls_opt(s_sel) >= 0) nudge(controls_opt(s_sel), 1);
    else if (s_sel == C_TOUCH) s_host.touch_edit();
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
    s_page = p;
    s_listen = 0;
    s_status[0] = 0;
    if (s_sel >= item_count()) s_sel = item_count() - 1;
}

/* The next page (1) or the last one (-1). */
static void turn_page(int dir)
{
    int i;
    for (i = 0; i < s_pages && s_tab[i] != s_page; i++) ;
    set_page(s_tab[(i + dir + s_pages) % s_pages]);
}

static void move(int dir)
{
    if (s_sel < 0) { if (dir > 0) s_sel = 0; return; }
    s_status[0] = 0;
    if (s_page == PAGE_WBUTTONS) {
        int to = wb_beside(dir < 0 ? 3 : 4);
        if (to >= 0 || dir < 0) s_sel = to;
        return;
    }
    s_sel += dir;
    if (s_sel < 0) s_sel = -1;                    /* up from the first row: the tabs */
    if (s_sel >= item_count()) s_sel = item_count() - 1;
}

static void sideways(int dir)
{
    if (s_sel < 0) { turn_page(dir); return; }
    if (s_page == PAGE_VIDEO) {
        if (s_sel < OPT_VIDEO_COUNT) nudge(s_sel, dir);
    } else if (s_page == PAGE_WHEEL)
        nudge(wheel_opt(s_sel), dir);
    else if (s_page == PAGE_WBUTTONS) {
        int to = s_sel == B_DEVICE ? -1 : wb_beside(dir < 0 ? 1 : 2);
        if (s_sel == B_DEVICE) wheel_device(dir);
        else if (to >= 0) { s_sel = to; s_status[0] = 0; }
    } else if (ONE_BUTTON(s_page))
        return;
    else if (controls_opt(s_sel) >= 0)
        nudge(controls_opt(s_sel), dir);
    else if (s_sel >= C_ACTION0 && s_sel < C_DEFAULTS)
        s_slot = dir > 0 ? 1 : 0;
}

int am_menu_key(int vk)
{
    if (s_learn >= 0) return learn_key(vk);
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
    case VK_PRIOR: turn_page(-1); return 1;
    case VK_NEXT: case VK_TAB: turn_page(1); return 1;
    case VK_RETURN: case VK_SPACE: activate(); return 1;
    case VK_DELETE: case VK_BACK:
        if (s_page == PAGE_CONTROLS && s_sel >= C_ACTION0 && s_sel < C_DEFAULTS) {
            am_keys_clear(&s_map, s_sel - C_ACTION0, s_slot);
            keys_saved();
            status(0, "Cleared.", NULL, NULL);
        }
        if (s_page == PAGE_WBUTTONS) wb_clear(s_sel);
        return 1;
    }
    return 0;
}

void am_menu_pad(WORD pressed, WORD held)
{
    static DWORD repeat_at;
    static int repeat_dir;
    DWORD now = GetTickCount();
    if (s_listen || s_learn >= 0) return;
    if (s_pad_wait) { if (!held) s_pad_wait = 0; return; }
    if (pressed & 0x0001) move(-1);
    if (pressed & 0x0002) move(1);
    if (pressed & 0x0004) sideways(-1);
    if (pressed & 0x0008) sideways(1);
    if (pressed & 0x0300) { turn_page(pressed & 0x0200 ? 1 : -1); return; }      /* the shoulders, a wheel's paddles */
    if (pressed & 0x1000) activate();
    if (pressed & 0x2000) { if (s_host.close) s_host.close(); return; }
    /* left/right repeat on a setting, after a short hold */
    if ((held & 0x000C) && s_sel >= 0 && !ONE_BUTTON(s_page) && s_page != PAGE_WBUTTONS && !(s_page == PAGE_CONTROLS && controls_opt(s_sel) < 0)) {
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
    if (s_learn >= 0) {
        if (msg != WM_LBUTTONDOWN && msg != WM_RBUTTONDOWN) return 0;
        if (s_guide && msg == WM_LBUTTONDOWN) learn_next(1); else learn_stop();
        return 1;
    }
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
            if (s_tab[i] != s_page) { set_page(s_tab[i]); s_sel = 0; }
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
    if (s_page == PAGE_WBUTTONS) {
        if (item == B_DEVICE) wheel_device(msg == WM_RBUTTONDOWN || PtInRect(&s_prev_r[item], p) ? -1 : 1);
        else if (msg == WM_LBUTTONDOWN) activate();
        else wb_clear(item);
        return 1;
    }
    {
        int opt = s_page == PAGE_VIDEO ? (item < OPT_VIDEO_COUNT ? item : -1)
                : s_page == PAGE_WHEEL ? wheel_opt(item)
                : ONE_BUTTON(s_page) ? -1
                : controls_opt(item);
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
    if (s_learn >= 0) { learn_text(out, n); return; }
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
        const AmOption *o = &am_options[wheel_opt(s_sel)];
        snprintf(out, n, "%s%s", T(o->help), o->when == AM_NEXT_START && s_host.in_game ? T(" (Next start.)") : "");
        return;
    }
    if (s_page == PAGE_WBUTTONS) {
        if (s_sel == B_DEVICE)
            snprintf(out, n, "%s", T("Automatic finds the wheel itself. If it picks nothing or the wrong one, pick yours here."));
        else if (s_sel == B_GUIDE)
            snprintf(out, n, "%s", T("Asks for the steering, each pedal and each button in turn, and learns them from your wheel."));
        else if (s_sel == B_DEFAULTS)
            snprintf(out, n, "%s", T("Back to the layout the game knows for this wheel."));
        else
            snprintf(out, n, T("%s. Enter or a click, then use it on the wheel. Right-click or Delete clears it."),
                     T(WB_NAME[s_sel - B_ACTION0]));
        return;
    }
    if (s_page == PAGE_LIVE) {
        snprintf(out, n, "%s", T(s_host.in_game ? "Closes the game and opens Insignia setup. Save your progress first."
                                                : "Closes this window and opens Insignia setup."));
        return;
    }
    if (s_page == PAGE_REPORT) {
        snprintf(out, n, "%s", T("Opens the report page. The game waits."));
        return;
    }
    if (s_page == PAGE_TEXTURES) {
        AmTexInfo t;
        memset(&t, 0, sizeof t);
        s_host.tex_info(&t);
        if (t.state == AM_TEX_BUSY)
            snprintf(out, n, "%s", s_host.in_game ? T("You can play on while it downloads. Stop, or quitting the game, keeps what is downloaded.")
                                                  : T("Closing this window or pressing stop keeps what is downloaded. It goes on from there next time."));
        else if (t.next_start)
            snprintf(out, n, "%s", T("The game uses the new textures from its next start."));
        else if (t.state == AM_TEX_CURRENT)
            snprintf(out, n, "%s", T("The game uses them by itself. \"hi-res textures\" on the video page turns them off and on."));
        else
#ifdef __ANDROID__
            snprintf(out, n, "%s", T("Downloads the pack from the project's GitHub page and checks it. Better on Wi-Fi: mobile data is used up by it."));
#else
            snprintf(out, n, "%s", T("Downloads the pack from the project's GitHub page, checks it and unpacks it into the textures folder."));
#endif
        return;
    }
    if (controls_opt(s_sel) >= 0) snprintf(out, n, "%s", T(am_options[controls_opt(s_sel)].help));
    else if (s_sel == C_TOUCH) snprintf(out, n, "%s", T("Move, resize, remove or add the buttons on the screen."));
    else if (s_sel == C_DEFAULTS) snprintf(out, n, "%s", T("Put every key back the way it came."));
    else
        snprintf(out, n, T("%s. Enter or a click: press the new key. Right-click or Delete clears it."),
                 T(am_actions[s_sel - C_ACTION0].label));
}

static void draw_video(HDC dc, const AmFonts *f, const RECT *s, int rail_l, int rail_r)
{
    int i, x0 = s->left + am_px(f, 74), x1 = x0 + am_px(f, 470);
    int top = s->top + am_px(f, 54), pitch = am_px(f, 24), rh = am_px(f, 23);   /* 14 rows and 2 buttons */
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
    int top = s->top + am_px(f, 90), pitch = am_px(f, 28), rh = am_px(f, 26);
    int opt[OPT_COUNT], n = wheel_rows(opt);
    char line[160];
    RECT st;
    double steer = 0;
    int have = 0;
    if (s_host.wheel_ui) {
        char name[96];
        have = wheel_ui() && wheel_ui()->now(name, sizeof name, &steer);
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
    for (i = 0; i < n; i++) {
        const AmOption *o = &am_options[opt[i]];
        RECT row;
        char v[64];
        int y = top + i * pitch;
        SetRect(&row, x0, y, x1, y + rh);
        s_item_r[i] = row;
        SetRect(&s_prev_r[i], 0, 0, 0, 0);
        SetRect(&s_next_r[i], 0, 0, 0, 0);
        snprintf(v, sizeof v, "%s%s", T(o->text[s_val[opt[i]]]),
                 s_host.in_game && o->when == AM_NEXT_START && s_val[opt[i]] != s_start_val[opt[i]] ? "*" : "");
        am_ui_row(dc, f, &row, T(o->label), v, i == s_sel, i == s_hover && i != s_sel,
                  i == s_sel ? rail_l : 0, rail_r, &s_prev_r[i], &s_next_r[i]);
    }
}

/* XBOX LIVE: what Insignia needs, and the button that opens its setup. */
static void draw_live(HDC dc, const AmFonts *f, const RECT *s, int rail_l, int rail_r)
{
    int x0 = s->left + am_px(f, 74), x1 = s->right - am_px(f, 74), y = s->top + am_px(f, 50);
    RECT r;
    SetRect(&r, x0, y, x1, y + am_px(f, 30));
    am_ui_section(dc, f, &r, T("XBOX LIVE THROUGH INSIGNIA"));
    y += am_px(f, 36);
    SetRect(&r, x0, y, x1, y + am_px(f, 88));
    am_ui_text(dc, f->small, AM_C_NAVY, &r,
               T("Insignia brings the Xbox Live servers back. To sign in you need your own Xbox console's EEPROM, BIOS and "
                 "MCPX boot ROM, and an account from insignia.live. System Link needs none of this."),
               DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    y += am_px(f, 96);
    if (s_host.in_game) {
        SetRect(&r, x0, y, x0 + am_px(f, 420), y + am_px(f, 44));
        am_ui_text(dc, f->small, AM_C_NAVY, &r, T(s_host.insignia_done ? "Your console's identity is set up." : "Not set up yet."),
                   DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    }
    y += am_px(f, 52);
    SetRect(&r, x0, y, x0 + am_px(f, 330), y + am_px(f, 27));
    s_item_r[0] = r;
    SetRect(&s_prev_r[0], 0, 0, 0, 0);
    SetRect(&s_next_r[0], 0, 0, 0, 0);
    am_ui_button(dc, f, &r, T("insignia setup"), s_sel == 0, s_hover == 0 && s_sel != 0, s_sel == 0 ? rail_l : 0, rail_r);
}

/* REPORT (Android, where the logs are out of the player's reach): the button that puts them in one file to send. */
static void draw_report(HDC dc, const AmFonts *f, const RECT *s, int rail_l, int rail_r)
{
    int x0 = s->left + am_px(f, 74), x1 = s->right - am_px(f, 74), y = s->top + am_px(f, 50);
    RECT r;
    SetRect(&r, x0, y, x1, y + am_px(f, 30));
    am_ui_section(dc, f, &r, T("REPORT A PROBLEM"));
    y += am_px(f, 36);
    SetRect(&r, x0, y, x1, y + am_px(f, 110));
    am_ui_text(dc, f->small, AM_C_NAVY, &r,
               T("Did the game crash, hang or look wrong? This puts its logs, your settings and what device this is into one "
                 "file, to share or attach on GitHub. Your saves and Xbox Live identity are not in it, and nothing is sent "
                 "until you send it."),
               DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    y += am_px(f, 148);
    SetRect(&r, x0, y, x0 + am_px(f, 330), y + am_px(f, 27));
    s_item_r[0] = r;
    SetRect(&s_prev_r[0], 0, 0, 0, 0);
    SetRect(&s_next_r[0], 0, 0, 0, 0);
    am_ui_button(dc, f, &r, T("make a report"), s_sel == 0, s_hover == 0 && s_sel != 0, s_sel == 0 ? rail_l : 0, rail_r);
}

/* TEXTURES: what the hi-res pack is, where it stands, a progress bar while it comes, one button. */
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
#ifdef __ANDROID__
               T("The game's textures redrawn at up to four times their size. About 1 GB once unpacked. "
                 "Optional: the game looks as it always did without them."),
#else
               T("The game's textures redrawn at up to four times their size. About 2.1 GB once unpacked, in the "
                 "textures folder beside the game. Optional: the game looks as it always did without them."),
#endif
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
    default: snprintf(line, sizeof line, "%s", T("This copy of the game cannot install the texture pack by itself. Use the texture pack Setup.")); break;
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

/* The controller button shown for an action: the triggers as pedals trade with A and X. */
static const char *pad_button(const AmAction *a)
{
    static const char *const TRADE[4][2] = { { "A", "R" }, { "R", "A" }, { "X", "L" }, { "L", "X" } };
    int i;
    for (i = 0; s_val[OPT_TRIGGERS] && i < 4; i++)
        if (!strcmp(a->button, TRADE[i][0])) return TRADE[i][1];
    return a->button;
}

/* ---- the live test of tilt steering ---- */

#define RAD(d) ((d) / 57.29577951)

/* A line through points, w wide, with round ends. */
static void path(HDC dc, const POINT *p, int n, int w, COLORREF c)
{
    HPEN pen = CreatePen(PS_SOLID, w < 1 ? 1 : w, c);
    HGDIOBJ op = SelectObject(dc, pen);
    int i;
    MoveToEx(dc, p[0].x, p[0].y, NULL);
    for (i = 1; i < n; i++) LineTo(dc, p[i].x, p[i].y);
    SelectObject(dc, op);
    DeleteObject(pen);
}

static void shape(HDC dc, const POINT *p, int n, COLORREF fillc, COLORREF edge)
{
    HBRUSH b = CreateSolidBrush(fillc);
    HPEN pen = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
    Polygon(dc, p, n);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(pen);
}

/* Part of the dial round the wheel, from a to b degrees off the top. */
static void dial(HDC dc, int cx, int cy, int rad, double a, double b, int w, COLORREF c)
{
    POINT p[41];
    int i;
    for (i = 0; i <= 40; i++) {
        double t = RAD(a + (b - a) * i / 40);
        p[i].x = cx + (int)floor(rad * sin(t) + 0.5);
        p[i].y = cy - (int)floor(rad * cos(t) + 0.5);
    }
    path(dc, p, 41, w, c);
}

/* A box in turned axes: from (x0,y0) to (x1,y1) about cx,cy, turned a degrees clockwise. */
static void turned_box(HDC dc, int cx, int cy, double a, double x0, double y0, double x1, double y1, COLORREF c, COLORREF edge)
{
    double x[4] = { x0, x1, x1, x0 }, y[4] = { y0, y0, y1, y1 }, k = cos(RAD(a)), s = sin(RAD(a));
    POINT p[4];
    int i;
    for (i = 0; i < 4; i++) {
        p[i].x = cx + (int)floor(x[i] * k - y[i] * s + 0.5);
        p[i].y = cy + (int)floor(x[i] * s + y[i] * k + 0.5);
    }
    shape(dc, p, 4, c, edge);
}

/* The wheel turns with the hand. The dial round it is the settings: dark the dead zone, gold up to full lock, so
 * it closes in as the sensitivity goes up. Below, the steering that comes out and where the car would go. */
static void draw_gyro(HDC dc, const AmFonts *f, int x0, int x1, int y0, int y1)
{
    const COLORREF RED = RGB(168, 48, 56), PALE = RGB(196, 202, 230), GOLD = AM_C_GOLD, NAVY = AM_C_NAVY;
    double deg = 0, steer = 0, full = am_gyro_full[s_val[OPT_GYRO_SENS]], dead = s_val[OPT_GYRO_DEAD], show;
    int live = s_host.gyro_now(&deg, &steer), on = s_val[OPT_GYRO] != 0;
    int cx = (x0 + x1) / 2, cy, R = am_px(f, 66), D = am_px(f, 88), dw = am_px(f, 11), i, y;
    char t[96];
    RECT r;
    POINT p[25];

    SetRect(&r, x0, y0, x1, y0 + am_px(f, 29));
    am_ui_section(dc, f, &r, T("GYRO TEST"));
    {   /* a clean ground: the page's emblem is behind */
        HBRUSH b = CreateSolidBrush(RGB(244, 245, 251));
        HPEN pen = CreatePen(PS_INSIDEFRAME, am_px(f, 2), RGB(36, 62, 140));
        HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
        RoundRect(dc, x0, y0 + am_px(f, 30), x1, y1, am_px(f, 20), am_px(f, 20));
        SelectObject(dc, ob); SelectObject(dc, op);
        DeleteObject(b); DeleteObject(pen);
    }
    cy = y0 + am_px(f, 146);
    if (dead > full - 1) dead = full - 1;

    dial(dc, cx, cy, D, -80, 80, dw, PALE);
    dial(dc, cx, cy, D, -full, full, dw, on ? GOLD : RGB(160, 166, 206));
    if (dead > 0) dial(dc, cx, cy, D, -dead, dead, dw, NAVY);
    show = deg < -80 ? -80 : deg > 80 ? 80 : deg;

    {   /* the wheel */
        HBRUSH none = CreateSolidBrush(RGB(244, 245, 251));
        HPEN rim = CreatePen(PS_SOLID, am_px(f, 13), live ? RED : RGB(150, 154, 190));
        HGDIOBJ ob = SelectObject(dc, none), op = SelectObject(dc, rim);
        COLORREF c = live ? RED : RGB(150, 154, 190);
        Ellipse(dc, cx - R, cy - R, cx + R, cy + R);
        SelectObject(dc, ob); SelectObject(dc, op);
        DeleteObject(none); DeleteObject(rim);
        turned_box(dc, cx, cy, deg, -R, -am_px(f, 6), R, am_px(f, 6), c, c);
        turned_box(dc, cx, cy, deg, -am_px(f, 6), 0, am_px(f, 6), R, c, c);
        turned_box(dc, cx, cy, deg, -am_px(f, 15), -am_px(f, 13), am_px(f, 15), am_px(f, 13), c, c);
        turned_box(dc, cx, cy, deg, -am_px(f, 5), -R - am_px(f, 7), am_px(f, 5), -R + am_px(f, 7), RGB(255, 255, 255), NAVY);
    }
    if (live) {   /* where on the dial the hand is */
        double a = RAD(show);
        for (i = 0; i < 3; i++) {
            double w = i == 0 ? 0 : i == 1 ? -7.0 : 7.0, d = D + am_px(f, i ? 19 : 3);
            p[i].x = cx + (int)(d * sin(a) + am_px(f, 1) * w * cos(a));
            p[i].y = cy - (int)(d * cos(a) - am_px(f, 1) * w * sin(a));
        }
        shape(dc, p, 3, RED, NAVY);
    }

    y = cy + R + am_px(f, 14);
    SetRect(&r, x0, y, x1, y + am_px(f, 22));
    if (live) {
        int d = (int)(fabs(deg) + 0.5), pc = (int)(fabs(steer) * 100 + 0.5);
        snprintf(t, sizeof t, "%s %d\xC2\xB0    %s %d%%", T("tilt"), d, T("steering"), pc);
    } else
        snprintf(t, sizeof t, "%s", T(on ? "No motion sensors found." : "Turn gyro steering on to test it."));
    am_ui_text(dc, f->key, NAVY, &r, t, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    {   /* the steering, full lock at the ends */
        int bx0 = x0 + am_px(f, 40), bx1 = x1 - am_px(f, 40), w = (int)(steer * (bx1 - bx0) / 2);
        HBRUSH bg = CreateSolidBrush(RGB(160, 166, 206)), fg = CreateSolidBrush(GOLD), mk = CreateSolidBrush(NAVY);
        y += am_px(f, 25);
        SetRect(&r, bx0, y, bx1, y + am_px(f, 9));
        FillRect(dc, &r, bg);
        SetRect(&r, w < 0 ? cx + w : cx, y, w < 0 ? cx : cx + w, y + am_px(f, 9));
        FillRect(dc, &r, fg);
        SetRect(&r, cx - 1, y - am_px(f, 2), cx + 1, y + am_px(f, 11));
        FillRect(dc, &r, mk);
        DeleteObject(bg); DeleteObject(fg); DeleteObject(mk);
        y += am_px(f, 15);
    }
    {   /* the car from above, and its way ahead */
        int cb = y1 - am_px(f, 27), side;
        double len = cb - am_px(f, 22) - y, bend = steer * 1.35;
        for (side = -1; side <= 1; side += 2) {
            for (i = 0; i <= 24; i++) {
                double l = len * i / 24, a = bend * i / 24, k = fabs(bend) < 0.01 ? 0 : bend / len;
                double px = k == 0 ? 0 : (1 - cos(a)) / k, py = k == 0 ? l : sin(a) / k;
                p[i].x = cx + (int)floor(px + side * am_px(f, 14) * cos(a) + 0.5);
                p[i].y = cb - am_px(f, 20) - (int)floor(py - side * am_px(f, 14) * sin(a) + 0.5);
            }
            path(dc, p, 25, am_px(f, 3), live ? GOLD : PALE);
        }
        for (side = -1; side <= 1; side += 2) {
            turned_box(dc, cx + side * am_px(f, 13), cb - am_px(f, 11), steer * 34, -am_px(f, 4), -am_px(f, 7), am_px(f, 4), am_px(f, 7), NAVY, NAVY);
            turned_box(dc, cx + side * am_px(f, 13), cb + am_px(f, 13), 0, -am_px(f, 4), -am_px(f, 7), am_px(f, 4), am_px(f, 7), NAVY, NAVY);
        }
        turned_box(dc, cx, cb, 0, -am_px(f, 12), -am_px(f, 22), am_px(f, 12), am_px(f, 21), RED, NAVY);
        turned_box(dc, cx, cb, 0, -am_px(f, 8), -am_px(f, 7), am_px(f, 8), am_px(f, 11), RGB(48, 56, 110), NAVY);
    }
}

static void draw_controls(HDC dc, const AmFonts *f, const RECT *s)
{
    int gap = am_px(f, 26), xl = s->left + am_px(f, 46), xr = s->right - am_px(f, 46);
    int cw = (xr - xl - gap) / 2, top = s->top + am_px(f, 48), pitch = am_px(f, 29), rh = am_px(f, 26);
    int col, y[2], sec_done[3] = { 0, 0, 0 };
    static const char *const SEC[3] = { "DRIVING", "CAR & CAMERA", "MENUS" };
    int i;
    y[0] = y[1] = top;

    am_ui_prompts(s_host.prompts ? s_host.prompts(1) : AM_P_ORIGINAL, s_val[OPT_SWAP]);   /* a controller's, beside the keys */

    /* the settings head the left column */
    for (i = C_KEYBOARD; i <= C_GYRO_DEAD; i++) {
        const AmOption *o = &am_options[controls_opt(i)];
        RECT row;
        char v[64];
        SetRect(&row, xl, y[0], xl + cw, y[0] + rh);
        s_item_r[i] = row;
        snprintf(v, sizeof v, "%s", T(o->text[s_val[controls_opt(i)]]));
        am_ui_row(dc, f, &row, T(o->label), v, s_sel == i, s_hover == i && s_sel != i, 0, 0, &s_prev_r[i], &s_next_r[i]);
        y[0] += pitch;
    }
    y[0] += am_px(f, 4);
    for (i = 0; i < am_action_count; i++) {
        const AmAction *a = &am_actions[i];
        int it = C_ACTION0 + i, k, sel = s_sel == it, x;
        RECT row, lab;
        if (a->section != AM_SEC_CAR && gyro_page()) {      /* the live test is there now */
            SetRect(&s_item_r[it], 0, 0, 0, 0);
            for (k = 0; k < AM_KEY_SLOTS; k++) SetRect(&s_slot_r[it][k], 0, 0, 0, 0);
            continue;
        }
        col = a->section == AM_SEC_CAR ? 0 : 1;     /* under the settings; the rest on the right */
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
        am_ui_glyph(dc, f, row.left + am_px(f, 8), (row.top + row.bottom) / 2, rh - am_px(f, 6), pad_button(a));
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
            am_ui_keyslot(dc, f, &sr, vk ? am_key_name(vk) : NULL, sel && s_slot == k, sel && s_slot == k && s_listen ? T("press a key") : NULL,
                          s_hover == it && s_hover_slot == k);
        }
        y[col] += pitch;
    }
    {
        RECT b;
        int x = xl + cw + gap;
        if (gyro_page()) {
            y[1] = top + 13 * pitch;
            draw_gyro(dc, f, x, x + cw, top, y[1]);
        }
        y[1] += am_px(f, 4);
        SetRect(&b, x + cw / 4, y[1], x + cw - cw / 4, y[1] + rh);
        if (s_host.touch_edit) SetRect(&b, x + cw / 2 + am_px(f, 4), y[1], x + cw, y[1] + rh);
        s_item_r[C_DEFAULTS] = b;
        am_ui_button(dc, f, &b, T("restore defaults"), s_sel == C_DEFAULTS, s_hover == C_DEFAULTS && s_sel != C_DEFAULTS, 0, 0);
        if (s_host.touch_edit) {                  /* beside it */
            SetRect(&b, x, y[1], x + cw / 2 - am_px(f, 4), y[1] + rh);
            s_item_r[C_TOUCH] = b;
            am_ui_button(dc, f, &b, T("edit touch controls"), s_sel == C_TOUCH, s_hover == C_TOUCH && s_sel != C_TOUCH, 0, 0);
        }
    }
}

void am_menu_draw(HDC dc, int w, int h)
{
    AmFonts f;
    RECT all, s, info;
    float sc = (float)w / 960.0f;
    int below, legend_y;
    int i, x;
    char help[260];

    if ((float)h / 640.0f < sc) sc = (float)h / 640.0f;
    am_fonts_make(&f, sc);
    SetRect(&all, 0, 0, w, h);
    am_ui_backdrop_ex(dc, &f, &all, &s, s_page != PAGE_WBUTTONS);   /* three columns: no room for the emblem */

    /* the page tags across the top edge of the screen, the game's way */
    x = s.left + am_px(&f, 30);
    am_ui_tags_tight(&f, 0);
    am_ui_prompts(s_host.prompts ? s_host.prompts(0) : AM_P_ORIGINAL, s_host.swapped ? s_host.swapped() : 0);
    below = 0;
    {                                             /* they leave room for "ok" and "back" at the end */
        int w = 0, room = s.right - am_px(&f, 64) - am_ui_legend_width(dc, &f, T("ok"), s_host.in_game ? T("back") : NULL) - x;
        for (i = 0; i < s_pages; i++) w += am_ui_tag_width(dc, &f, T(TAB_NAME[s_tab[i]]), s_tab[i] == s_page) + am_px(&f, 6);
        if (w > room) {
            x -= am_px(&f, 14);
            i = (w - room - am_px(&f, 14)) / s_pages + 1;
            am_ui_tags_tight(&f, i);
            below = i > am_px(&f, 22);            /* as narrow as they go and still too wide: "ok" and "back" under them */
        }
    }
    for (i = 0; i < s_pages; i++) {
        int big = s_tab[i] == s_page;
        int y = s.top - am_px(&f, big ? 30 : 12);
        x += am_ui_tag(dc, &f, x, y, T(TAB_NAME[s_tab[i]]), big, big, 0, &s_tab_r[i]) + am_px(&f, 6);
    }
    am_ui_tags_tight(&f, 0);
    legend_y = !below ? s.top + am_px(&f, 12) : s_page != PAGE_WBUTTONS ? s.top + am_px(&f, 32)
             : s.bottom - am_px(&f, 114);     /* the third column starts there: above the help box */
    am_ui_legend(dc, &f, below ? s.right : x + am_px(&f, 4), s.right - am_px(&f, 60), legend_y, T("ok"), s_host.in_game ? T("back") : NULL);
    if (s_host.music_now) {                       /* the song playing, above the panel's right end */
        char now[64], line[96];
        const char *m = s_host.music_now(now, sizeof now);
        RECT mr;
        if (m) {
            snprintf(line, sizeof line, "%s %s", T("Music:"), m);
            if (below) SetRect(&mr, s.left, h - am_px(&f, 22), s.right - am_px(&f, 4), h - am_px(&f, 2));   /* no room beside the tags */
            else SetRect(&mr, x, s.top - am_px(&f, 30), s.right - am_px(&f, 30), s.top - am_px(&f, 4));
            am_ui_text(dc, f.small, AM_C_WHITE, &mr, line, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }

    if (s_page == PAGE_VIDEO) draw_video(dc, &f, &s, all.left, all.right);
    else if (s_page == PAGE_WHEEL) draw_wheel(dc, &f, &s, all.left, all.right);
    else if (s_page == PAGE_WBUTTONS) draw_wbuttons(dc, &f, &s);
    else if (s_page == PAGE_TEXTURES) draw_textures(dc, &f, &s, all.left, all.right);
    else if (s_page == PAGE_LIVE) draw_live(dc, &f, &s, all.left, all.right);
    else if (s_page == PAGE_REPORT) draw_report(dc, &f, &s, all.left, all.right);
    else draw_controls(dc, &f, &s);

    SetRect(&info, s.left + am_px(&f, 60), s.bottom - am_px(&f, 82), s.right - am_px(&f, 60), s.bottom - am_px(&f, 16));
    help_for(help, sizeof help);
    am_ui_infobox(dc, &f, &info, help, s_status[0] && s_status_warn);
    am_fonts_free(&f);
}
