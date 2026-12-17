/*
 * insignia_setup_linux.c -- Setup Insignia for Linux: puts a player's own
 * Xbox console identity and Xbox Live (Insignia) account into this Auto
 * Modellista install. The same tool as insignia_setup.c (read its header:
 * what is verified against the player's own BIOS and MCPX ROM, which files
 * are written, what is never shown), with the same checks, files and
 * messages; only the window is different:
 *
 *   - an SDL3 window drawn with the game's menu look (src/am_ui.c through
 *     src/linux/am_gdi.c, as src/linux/config_linux.c), laid out as the
 *     Windows window (960x800) and scaled to the window's pixels;
 *   - the edit boxes, buttons, message boxes and the recover dialog are drawn
 *     here (no native controls); keyboard (Tab, arrows, Enter, Esc, Ctrl+V),
 *     mouse and gamepad (d-pad moves, A presses, B goes back);
 *   - files are chosen with SDL's file dialog (the desktop portal or zenity),
 *     or typed / pasted into the path boxes (Enter loads the path); where no
 *     dialog can open, a path box asks for the file in the window;
 *   - paths use '/'. Data folder as the Linux game finds it (main_linux.c):
 *     [game] saves= in automodellista.ini, else AM_SAVE_DIR, else SaveData
 *     beside the program when writable, else $XDG_DATA_HOME/automodellista-recomp;
 *   - Recover starts ./automodellista_recomp (fork/exec) with the same
 *     environment as the Windows tool, its output in the data folder's logs,
 *     the gamertag and number on a pipe (AM_ACCT_INPUT: the read end's file
 *     descriptor), and waits for it (5 minutes at most).
 *
 * This program never opens a network connection. With arguments it works
 * without a window (see run_args), as the Windows one.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <windows.h>                      /* the Linux shim: GDI for am_ui.c, ini files */
#undef fopen
#include <SDL3/SDL.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "am_ui.h"
#include "insignia_crypto.h"
#include "linux/am_deck_keys.h"
#include "linux/am_icon.h"

extern char **environ;

/* Paths are joined with snprintf, which cuts an over-long one short (then not found): fine here. */
#pragma GCC diagnostic ignored "-Wformat-truncation"

#define APP_TITLE "Auto Modellista - Setup Insignia"
#define GAME_BIN  "automodellista_recomp"

enum { ID_EE_EDIT = 100, ID_EE_BROWSE, ID_EE_STATUS, ID_BIOS, ID_BIOS_STATUS, ID_KEY_EDIT, ID_KEY_SHOW,
       ID_KEY_FILE, ID_KEY_STATUS, ID_ACC_EDIT, ID_ACC_BROWSE, ID_ACC_STATUS, ID_RECOVER, ID_SAVE,
       ID_CLOSE, ID_STATUS, ID_IMPORT };
enum { ID_REC_TAG = 300, ID_REC_NUM, ID_REC_OK, ID_REC_CANCEL };
enum { ID_MSG_OK = 400, ID_ASK_EDIT, ID_ASK_OK, ID_ASK_CANCEL };
enum { T_INFO, T_WARN, T_ERROR };            /* MB_ICONINFORMATION, MB_ICONWARNING, MB_ICONERROR */

static void wipe(void *p, size_t n) { explicit_bzero(p, n); }

/* ---- the window's pieces: text lines, edit boxes, buttons ------------------------------------- */
typedef struct { char t[512]; } Text;                       /* a line the checks write (say()) */
typedef struct {
    char t[1024];
    int limit, password, digits, ascii, caret, scroll;
} Edit;

#define SK_MAX 40
enum { LB_TEXT, LB_STATUS, LB_INFO, LB_LABEL };
enum { DC_SECTION, DC_INSET, DC_TAG, DC_CAPTION };
enum { IT_BUTTON, IT_EDIT };
typedef struct { Text *t; RECT r; int kind; } SkLabel;
typedef struct { RECT r; const char *text; int kind; Edit *edit; } SkDeco;
typedef struct { int kind, id, enabled; RECT r; const char *text; Edit *edit; } Item;
typedef struct Screen {
    int w, h;                                   /* layout units (1 = a Windows pixel) */
    SkLabel lb[SK_MAX]; int nlb;
    SkDeco deco[SK_MAX]; int ndeco;
    Item it[SK_MAX]; int nit;
    Text pool[SK_MAX]; int npool;
    int focus, hover, pressed;
    int enter_id, esc_id;                       /* Enter / Esc anywhere: these (0: the focused item) */
    void (*command)(struct Screen *s, int id);
    int done;                                   /* a modal screen's answer */
    int px, py;                                 /* where it was drawn, in window pixels */
    const char *tag;
} Screen;

static Screen s_scr_main, s_scr_rec, s_scr_msg, s_scr_ask;
static Screen *s_stack[4];
static int s_depth;
static SDL_Window *s_win;
static SDL_Renderer *s_ren;
static SDL_Texture *s_tex;
static int s_tw, s_th, s_dirty = 1, s_quit, s_busy, s_blink = 1;
static Uint64 s_blink_t;
static float s_scale = 1.0f, s_font_scale;
static AmFonts s_f, s_fb;                      /* the menus' fonts; s_fb is smaller, for the buttons */
static HFONT s_body, s_bold;
static int s_show_key;

/* What the Windows tool keeps in its controls. */
static Edit s_ee, s_key, s_acc, s_rec_tag, s_rec_num, s_ask_edit;
static Text *s_ee_st, *s_bios_st, *s_key_st, *s_acc_st, *s_status;
static Item *s_btn_save, *s_btn_recover, *s_btn_show;

static char s_root[PATH_MAX];                  /* the install folder */
static uint8_t s_eeprom[256];
static int s_ee_ok;
static int s_unlocked;                         /* the BIOS's EEPROM key opened this EEPROM */
static uint8_t s_eekey[16], s_hd[16];          /* that key, and the hard-drive key sealed in the EEPROM */
static uint8_t s_titlekeys[16 + 16 + 256];
static int s_have_titlekeys;
#define ACCOUNT_SECTORS 11                     /* 9 machine account, 10, 11 user directory, 12-19 user slots */
static uint8_t s_sectors[ACCOUNT_SECTORS][512];
static int s_acc_ok;
static char s_gamertags[256];
static int s_cli;

static void present(void);
static int run_modal(Screen *s);
static void sync_text_input(void);

static void say(Text *w, const char *t) { snprintf(w->t, sizeof w->t, "%s", t); s_dirty = 1; }

static void edit_set(Edit *e, const char *t)
{
    snprintf(e->t, sizeof e->t, "%s", t);
    e->caret = (int)strlen(e->t);
    e->scroll = 0;
    s_dirty = 1;
}

static void edit_clear(Edit *e) { wipe(e->t, sizeof e->t); e->caret = 0; e->scroll = 0; }

/* ---- where things are (setup_compat.h, the Linux way) ----------------------------------------- */
static int am_exists(const char *p) { return access(p, F_OK) == 0; }

static void ini_path(char *out, size_t n) { snprintf(out, n, "%s/automodellista.ini", s_root); }

/* The data folder, as the Linux game finds it (main_linux.c resolve_save_dir). */
static const char *data_dir(void)
{
    static char dir[PATH_MAX];
    if (!dir[0]) {
        char ini[PATH_MAX], v[PATH_MAX];
        const char *e;
        ini_path(ini, sizeof ini);
        v[0] = 0;
        if (am_exists(ini)) GetPrivateProfileStringA("game", "saves", "", v, sizeof v, ini);
        if (v[0]) {
            if (v[0] == '/') snprintf(dir, sizeof dir, "%s", v);
            else snprintf(dir, sizeof dir, "%s/%s", s_root, v);
        } else if ((e = getenv("AM_SAVE_DIR")) && *e) {
            snprintf(dir, sizeof dir, "%s", e);
        } else if (access(s_root, W_OK) == 0) {
            snprintf(dir, sizeof dir, "%s/SaveData", s_root);
        } else {
            const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
            if (x && *x) snprintf(dir, sizeof dir, "%s/automodellista-recomp", x);
            else snprintf(dir, sizeof dir, "%s/.local/share/automodellista-recomp", h ? h : ".");
        }
    }
    return dir;
}

static void path_data(const char *rel, char *out, size_t n)
{
    if (rel && *rel) snprintf(out, n, "%s/%s", data_dir(), rel); else snprintf(out, n, "%s", data_dir());
}

static void mkdirs(const char *path)
{
    char p[PATH_MAX], *c;
    snprintf(p, sizeof p, "%s", path);
    for (c = p + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    mkdir(p, 0755);
}

/* The game's default.xbe, as the game finds its folder (main_linux.c resolve_game_dir). */
static void am_xbe_path(char *out, size_t n)
{
    char ini[PATH_MAX], dir[PATH_MAX];
    int up;
    ini_path(ini, sizeof ini);
    dir[0] = 0;
    if (am_exists(ini)) GetPrivateProfileStringA("game", "dir", "", dir, sizeof dir, ini);
    if (dir[0]) { snprintf(out, n, "%s/default.xbe", dir); if (am_exists(out)) return; }
    snprintf(out, n, "%s/game/default.xbe", s_root);
    if (am_exists(out)) return;
    /* A development checkout: <repo>/build/... -> <repo>/game_files/ */
    snprintf(dir, sizeof dir, "%s", s_root);
    for (up = 0; up < 3; up++) {
        char *sl = strrchr(dir, '/');
        if (!sl || sl == dir) break;
        *sl = 0;
        snprintf(out, n, "%s/game_files/default.xbe", dir);
        if (am_exists(out)) return;
    }
#ifdef AM_GAME_DIR
    snprintf(out, n, "%s/default.xbe", AM_GAME_DIR);
    if (am_exists(out)) return;
#endif
    snprintf(out, n, "%s/game/default.xbe", s_root);
}

/* ---- crypto ----------------------------------------------------------------------------------- */
static int hmac_sha1(const uint8_t *key, unsigned kl, const uint8_t *d, unsigned n, uint8_t out[20])
{ return ic_hmac_sha1(key, kl, d, n, out); }
static int sha1(const uint8_t *d, unsigned n, uint8_t out[20]) { return ic_sha1(d, n, out); }
static int des3_cbc_decrypt(const uint8_t key[24], const uint8_t iv[8], uint8_t *d, unsigned n)
{ return ic_des3_cbc_decrypt(key, iv, d, n); }

static void rc4(const uint8_t *key, unsigned kl, uint8_t *d, unsigned n)
{
    uint8_t s[256], t;
    unsigned i, j = 0, k;
    for (i = 0; i < 256; i++) s[i] = (uint8_t)i;
    for (i = 0; i < 256; i++) { j = (j + s[i] + key[i % kl]) & 255; t = s[i]; s[i] = s[j]; s[j] = t; }
    i = j = 0;
    for (k = 0; k < n; k++) {
        i = (i + 1) & 255; j = (j + s[i]) & 255;
        t = s[i]; s[i] = s[j]; s[j] = t;
        d[k] ^= s[(s[i] + s[j]) & 255];
    }
    wipe(s, sizeof s);
}

/* ---- files ------------------------------------------------------------------------------------ */
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static uint8_t *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    long sz;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 64 * 1024 * 1024 || !(b = (uint8_t *)malloc((size_t)sz))) { fclose(f); return NULL; }
    *n = fread(b, 1, (size_t)sz, f);
    fclose(f);
    return b;
}

static int write_file(const char *path, const void *d, size_t n)
{
    FILE *f = fopen(path, "wb");
    int ok;
    if (!f) return 0;
    ok = fwrite(d, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static int hex_key(const char *s, uint8_t out[16])
{
    int n = 0;
    for (; *s && n < 32; s++) {
        int v;
        if (*s == ' ' || *s == ':' || *s == '-') continue;
        if (*s >= '0' && *s <= '9') v = *s - '0';
        else if (*s >= 'a' && *s <= 'f') v = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'F') v = *s - 'A' + 10;
        else return 0;
        if (n & 1) out[n / 2] |= (uint8_t)v; else out[n / 2] = (uint8_t)(v << 4);
        n++;
    }
    while (*s == ' ' || *s == '\r' || *s == '\n') s++;
    return n == 32 && !*s;
}

/* The game's default.xbe (game/default.xbe; game_files/ in a development tree), or NULL. */
static uint8_t *read_xbe(size_t *n)
{
    char path[PATH_MAX];
    uint8_t *x;
    am_xbe_path(path, sizeof path);
    if (!(x = read_file(path, n)) || *n < 0x200 || memcmp(x, "XBEH", 4)) { free(x); return NULL; }
    return x;
}

/* 16 bytes at virtual address va of the XBE. */
static int xbe_va(const uint8_t *x, size_t n, uint32_t va, uint8_t out[16])
{
    uint32_t base = rd32(x + 0x104), nsec = rd32(x + 0x11C), sec = rd32(x + 0x120) - base, i;
    for (i = 0; i < nsec && sec + (i + 1) * 0x38 <= n; i++) {
        const uint8_t *h = x + sec + i * 0x38;
        uint32_t v = rd32(h + 4), raw = rd32(h + 12), rs = rd32(h + 16);
        if (va >= v && va + 16 <= v + rs && raw + (va - v) + 16 <= n) {
            memcpy(out, x + raw + (va - v), 16);
            return 1;
        }
    }
    return 0;
}

/* ---- 1. the EEPROM ---------------------------------------------------------------------------- */
static uint32_t ee_sum(const uint8_t *p, unsigned n)
{
    uint32_t hi = 0, lo = 0;
    unsigned i;
    for (i = 0; i + 4 <= n; i += 4) {
        uint64_t s = ((uint64_t)hi << 32 | lo) + rd32(p + i);
        hi = (uint32_t)(s >> 32); lo = (uint32_t)s;
    }
    return ~(hi + lo);
}

static void update_state(void);

static void check_eeprom(const char *path)
{
    FILE *f = fopen(path, "rb");
    size_t n = 0;
    char msg[160];
    s_ee_ok = 0;
    s_unlocked = 0;                          /* a new EEPROM needs the BIOS check again */
    wipe(s_hd, sizeof s_hd); wipe(s_eekey, sizeof s_eekey);
    s_have_titlekeys = 0;
    say(s_bios_st, "Needed: your console's BIOS and MCPX boot ROM, to prove the EEPROM is a real console's.");
    if (f) { n = fread(s_eeprom, 1, sizeof s_eeprom, f); fclose(f); }
    if (n != 256) { say(s_ee_st, "Not an Xbox EEPROM (it must be a 256-byte eeprom.bin)."); update_state(); return; }
    if (ee_sum(s_eeprom + 0x34, 0x2C) != rd32(s_eeprom + 0x30) || ee_sum(s_eeprom + 0x64, 0x5C) != rd32(s_eeprom + 0x60)) {
        say(s_ee_st, "This EEPROM's checksums are wrong: it is damaged or not an Xbox EEPROM.");
        update_state();
        return;
    }
    s_ee_ok = 1;
    snprintf(msg, sizeof msg, "Read: console serial number ending ...%.4s, network address %02X:%02X:%02X:.. "
             "(not verified yet)", (const char *)s_eeprom + 0x34 + 8, s_eeprom[0x40], s_eeprom[0x41], s_eeprom[0x42]);
    say(s_ee_st, msg);
    update_state();
}

/* ---- 2. the console's BIOS: proof the EEPROM is real, and its keys ----------------------------- */
/* See insignia_setup.c: the EEPROM key is whichever 16 bytes of the 2BL (decrypted with the MCPX
 * ROM's key) reproduce the EEPROM's own HMAC; the CERT key follows it. Player-supplied files only. */
static int try_eeprom_key(const uint8_t *k, uint8_t hd[16])
{
    uint8_t rk[20], sec[28], check[20];
    if (!hmac_sha1(k, 16, s_eeprom, 20, rk)) return 0;
    memcpy(sec, s_eeprom + 0x14, sizeof sec);
    rc4(rk, 20, sec, sizeof sec);
    if (!hmac_sha1(k, 16, sec, sizeof sec, check) || memcmp(check, s_eeprom, 20)) { wipe(sec, sizeof sec); return 0; }
    memcpy(hd, sec + 8, 16);
    wipe(sec, sizeof sec); wipe(rk, sizeof rk);
    return 1;
}

static unsigned search_2bl(const uint8_t *dec, unsigned n, uint8_t hd[16])
{
    unsigned p;
    for (p = 0; p + 32 <= n; p++)
        if (try_eeprom_key(dec + p, hd)) return p + 1;
    return 0;
}

/* Auto Modellista's title keys from the CERT key and the XBE's certificate, as the
 * kernel makes them when the game starts: HMAC-SHA1(CERT key, key)[0..15]. */
static int title_keys(const uint8_t cert_key[16])
{
    size_t n = 0;
    uint8_t *x = read_xbe(&n), d[20];
    uint32_t c;
    int i, ok = 0;
    if (!x) return 0;
    c = rd32(x + 0x118) - rd32(x + 0x104);
    if (c + 0x1D0 <= n) {
        ok = hmac_sha1(cert_key, 16, x + c + 0xB0, 16, d);
        memcpy(s_titlekeys, d, 16);
        ok = ok && hmac_sha1(cert_key, 16, x + c + 0xC0, 16, d);
        memcpy(s_titlekeys + 16, d, 16);
        for (i = 0; ok && i < 16; i++) {
            ok = hmac_sha1(cert_key, 16, x + c + 0xD0 + 16 * i, 16, d);
            memcpy(s_titlekeys + 32 + 16 * i, d, 16);
        }
    }
    wipe(d, sizeof d);
    free(x);
    return ok;
}

/* 0 unlocked; 1 files unreadable or the wrong size; 2 they do not unlock this EEPROM. */
static int unlock_with_bios(const char *bios_path, const char *mcpx_path, const char **rev)
{
    size_t bn = 0, mn = 0;
    uint8_t *bios = read_file(bios_path, &bn), *mcpx = read_file(mcpx_path, &mn);
    const uint8_t *im;
    uint8_t *dec = NULL, hd[16];
    int r = 1;
    unsigned at = 0, len = 0;
    if (!bios || !mcpx || bn < 0x40000 || mn != 512) goto out;
    im = bios + bn - 0x40000;                    /* flash is mirrored up to the top of memory */
    if (!(dec = (uint8_t *)malloc(0x6000))) goto out;
    r = 2;
    {   /* MCPX 1.1 */
        uint8_t blk[48], rk[20];
        int i;
        memcpy(blk, mcpx + 0x19C, 16);
        memcpy(blk + 16, im + 0x3FDF0, 16);
        for (i = 0; i < 16; i++) blk[32 + i] = (uint8_t)(mcpx[0x19C + i] ^ 0x5C);
        if (sha1(blk, sizeof blk, rk)) {
            memcpy(dec, im + 0x39E00, 0x3600);
            rc4(rk, 20, dec, 0x3600);
            if ((at = search_2bl(dec, 0x3600, hd)) != 0) { *rev = "1.1"; len = 0x3600; }
        }
        wipe(blk, sizeof blk); wipe(rk, sizeof rk);
    }
    if (!at) {  /* MCPX 1.0 */
        memcpy(dec, im + 0x39E00, 0x6000);
        rc4(mcpx + 0x1A5, 16, dec, 0x6000);
        if ((at = search_2bl(dec, 0x6000, hd)) != 0) { *rev = "1.0"; len = 0x6000; }
    }
    if (at && at - 1 + 32 <= len) {
        memcpy(s_eekey, dec + at - 1, 16);
        memcpy(s_hd, hd, 16);
        s_unlocked = 1;
        s_have_titlekeys = title_keys(dec + at - 1 + 16);
        r = 0;
    }
out:
    wipe(hd, sizeof hd);
    if (dec) { wipe(dec, 0x6000); free(dec); }
    if (bios) { wipe(bios, bn); free(bios); }
    if (mcpx) { wipe(mcpx, mn); free(mcpx); }
    return r;
}

/* A saved eepromkey.bin opens the EEPROM again: verified without the BIOS.
 * From another install's Identity folder (import_install). */
static void unlock_with_key_file(const char *path)
{
    size_t n = 0;
    uint8_t *k;
    if (!s_ee_ok || !(k = read_file(path, &n))) return;
    if (n == 16 && try_eeprom_key(k, s_hd)) {
        memcpy(s_eekey, k, 16);
        s_unlocked = 1;
    }
    wipe(k, n);
    free(k);
}

static void unlock_with_saved_key(void)
{
    char path[PATH_MAX];
    size_t n = 0;
    uint8_t *k;
    path_data("Identity/eepromkey.bin", path, sizeof path);
    if (!s_ee_ok || !(k = read_file(path, &n))) return;
    if (n == 16 && try_eeprom_key(k, s_hd)) {
        memcpy(s_eekey, k, 16);
        s_unlocked = 1;
        path_data("Identity/titlekeys.bin", path, sizeof path);
        {
            size_t tn = 0;
            uint8_t *t = read_file(path, &tn);
            if (t && tn == sizeof s_titlekeys) { memcpy(s_titlekeys, t, tn); s_have_titlekeys = 1; }
            if (t) { wipe(t, tn); free(t); }
        }
    }
    wipe(k, n);
    free(k);
}

/* ---- 3. the hard-drive key -------------------------------------------------------------------- */
/* 1 verified (the key is the one sealed in this real console's EEPROM);
 * 0 not this EEPROM's key; -1 not checked yet (no BIOS); -2 not a key. */
static int key_state(void)
{
    uint8_t k[16];
    int r;
    if (!hex_key(s_key.t, k)) return -2;
    r = !s_unlocked ? -1 : memcmp(k, s_hd, 16) == 0;
    wipe(k, sizeof k);
    return r;
}

/* The game's keys (s_have_titlekeys, from the BIOS) are optional here: they
 * only give lankey.bin, for system link with xemu and real Xboxes. Xbox Live
 * needs the verified EEPROM and hard-drive key. */
static int verified(void) { return s_ee_ok && s_unlocked && key_state() == 1; }

static void update_state(void)
{
    int v;
    if (!s_key.t[0]) say(s_key_st, "Needed: your console's hard-drive key (32 hex digits), or let your BIOS fill it in.");
    else switch (key_state()) {
    case -2: say(s_key_st, "Not a hard-drive key: it must be 32 hex digits (0-9, A-F)."); break;
    case -1: say(s_key_st, "Not checked yet: add your console's BIOS and MCPX ROM in step 2."); break;
    case 0:  say(s_key_st, "This is NOT the hard-drive key sealed in this EEPROM: it is another console's, or mistyped."); break;
    case 1:  say(s_key_st, "OK: verified. It is the hard-drive key sealed in your console's EEPROM."); break;
    }
    v = verified();
    s_btn_save->enabled = v;
    s_btn_recover->enabled = v;
    if (!v) {
        say(s_status, "Locked: nothing is saved or sent until steps 1-3 are verified.");
    } else if (!s_status->t[0] || strncmp(s_status->t, "Locked", 6) == 0) {
        say(s_status, "Verified against your console's hardware. Save, then add your account.");
    }
    s_dirty = 1;
}

static void bios_step(const char *bios_path, const char *mcpx_path)
{
    const char *rev = "";
    char msg[220];
    int i, r;
    if (!s_ee_ok) { say(s_bios_st, "Choose your console's EEPROM in step 1 first: the BIOS is checked against it."); return; }
    say(s_bios_st, "Checking...");
    if (!s_cli) present();
    r = unlock_with_bios(bios_path, mcpx_path, &rev);
    if (r == 1) { say(s_bios_st, "Those are not a BIOS image (256 KB-1 MB) and an MCPX boot ROM (512 bytes)."); update_state(); return; }
    if (r == 2) {
        say(s_bios_st, "That BIOS and MCPX ROM do not unlock this EEPROM: it is not this console's BIOS, or the "
                       "EEPROM is not a real console's. Use MCPX 1.0 for an Xbox 1.0, MCPX 1.1 for 1.1-1.6.");
        update_state();
        return;
    }
    snprintf(msg, sizeof msg, "OK: your BIOS (MCPX %s) unlocked this EEPROM: it was made by a real console.%s", rev,
             s_have_titlekeys ? " The game's keys are ready."
                              : " (The system link key needs the game's default.xbe, which was not found.)");
    say(s_bios_st, msg);
    if (!s_key.t[0]) {                            /* no key typed: the sealed one, masked */
        char hex[33];
        for (i = 0; i < 16; i++) sprintf(hex + 2 * i, "%02X", s_hd[i]);
        edit_set(&s_key, hex);
        wipe(hex, sizeof hex);
    }
    update_state();
}

/* EvoX/UnleashX hddinfo.txt: the "XboxHDKey" line (not "HDD Key", the drive's lock password). */
static void key_from_hddinfo(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[512], out[40];
    int n = 0;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *p = strstr(line, "XboxHDKey");
        if (!p) continue;
        for (p += 9; *p && n < 32; p++)
            if ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')) out[n++] = *p;
        break;
    }
    fclose(f);
    out[n] = 0;
    if (n == 32) edit_set(&s_key, out);
    else say(s_key_st, "No XboxHDKey line in that file.");
    wipe(out, sizeof out);
    wipe(line, sizeof line);
    update_state();
}

/* ---- 4. an account from a drive: raw, or xemu's qcow2 ------------------------------------------ */
static uint64_t be64(const uint8_t *p) { uint64_t v = 0; int i; for (i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int read_at(int fd, uint64_t off, void *buf, size_t n)
{
    return pread(fd, buf, n, (off_t)off) == (ssize_t)n;
}

static int read_sector(int f, uint64_t lba, uint8_t out[512])
{
    uint8_t h[48];
    if (!read_at(f, 0, h, sizeof h)) return 0;
    if (memcmp(h, "QFI\xfb", 4) == 0) {
        uint32_t cbits = be32(h + 20), l2bits = cbits - 3;
        uint64_t off = lba * 512, l1off = be64(h + 40), l1e, l2e, cl;
        uint32_t l1size = be32(h + 36);
        uint64_t l1i, l2i;
        uint8_t e[8];
        if (be32(h + 32) != 0 || cbits < 9 || cbits > 21) return 0;
        l1i = off >> (cbits + l2bits); l2i = (off >> cbits) & ((1ull << l2bits) - 1);
        if (l1i >= l1size) return 0;
        if (!read_at(f, l1off + l1i * 8, e, 8)) return 0;
        l1e = be64(e) & 0x00FFFFFFFFFFFE00ull;
        if (!l1e) { memset(out, 0, 512); return 1; }
        if (!read_at(f, l1e + l2i * 8, e, 8)) return 0;
        l2e = be64(e);
        if (l2e & (1ull << 62)) return 0;
        cl = l2e & 0x00FFFFFFFFFFFE00ull;
        if (!cl) { memset(out, 0, 512); return 1; }
        return read_at(f, cl + (off & ((1ull << cbits) - 1)), out, 512);
    }
    return read_at(f, lba * 512, out, 512);
}

static int config_sector_ok(const uint8_t *s)
{
    uint8_t t[512];
    uint64_t sum = 0;
    uint32_t v;
    int i;
    if (rd32(s) != 0x79132568u || rd32(s + 0x1FC) != 0xAA550000u) return 0;
    memcpy(t, s, 512);
    memset(t + 0x1F8, 0, 4);
    for (i = 0; i < 512; i += 4) sum += rd32(t + i);
    v = (uint32_t)sum + (uint32_t)(sum >> 32);
    if (v < (uint32_t)sum) v++;
    return (~v) == rd32(s + 0x1F8);
}

/* XOnline signs each account record with the hard-drive key (see insignia_setup.c).
 * 1 the key signed an account on the drive, 0 none, -1 nothing to check. */
#define XO_K1_VA   0x00973E84u   /* Auto Modellista's default.xbe: the XOnline account signer's K1 */
#define XO_K2_VA   0x00973E70u   /* ... and K2 (the XDK library constants, found by their bytes) */
#define REC_SIZE   0x6C
#define SECTOR_HDR 0x0C

static int key_matches_accounts(const uint8_t hd[16])
{
    uint8_t k1[16], k2[16], h1[20], h2[20], dk[24], rec[REC_SIZE], sig[20];
    const uint8_t *dir;
    size_t n = 0;
    uint8_t *x = read_xbe(&n);
    int i, tried = 0, match = 0, ok;
    ok = x && xbe_va(x, n, XO_K1_VA, k1) && xbe_va(x, n, XO_K2_VA, k2);
    free(x);
    if (!s_acc_ok || !ok || !hmac_sha1(k1, 16, hd, 16, h1) || !hmac_sha1(k2, 16, hd, 16, h2)) return -1;
    memcpy(dk, h1, 4); memcpy(dk + 4, h2, 20);
    dir = s_sectors[11 - 9] + SECTOR_HDR;
    for (i = 0; i < 8 && !match; i++) {
        const uint8_t *e = dir + 12 * i;
        if (!rd32(e)) continue;
        memcpy(rec, s_sectors[12 + i - 9] + SECTOR_HDR, REC_SIZE);
        tried = 1;
        if (des3_cbc_decrypt(dk, e + 4, rec + 0x50, 16) && hmac_sha1(hd, 16, rec, 0x64, sig) && !memcmp(sig, rec + 0x64, 8))
            match = 1;
    }
    wipe(dk, sizeof dk); wipe(h1, sizeof h1); wipe(h2, sizeof h2);
    wipe(rec, sizeof rec); wipe(k1, sizeof k1); wipe(k2, sizeof k2);
    return tried ? match : -1;
}

static void validate_accounts(void);

static void check_accounts(const char *path)
{
    int f = open(path, O_RDONLY | O_CLOEXEC);
    int i;
    s_acc_ok = 0;
    s_gamertags[0] = 0;
    if (f < 0) { say(s_acc_st, "That file could not be opened."); return; }
    for (i = 0; i < ACCOUNT_SECTORS; i++)
        if (!read_sector(f, 9 + (uint64_t)i, s_sectors[i])) { close(f); say(s_acc_st, "That file is too short, or a drive image this program cannot read."); return; }
    close(f);
    validate_accounts();
}

/* Another port's DiskConfig.bin: the drive's sectors 8-23, so sector 9 is at 512. */
static void accounts_from_config(const char *path)
{
    size_t n = 0;
    uint8_t *d = read_file(path, &n);
    int i;
    s_acc_ok = 0;
    s_gamertags[0] = 0;
    if (!d || n < (size_t)(1 + ACCOUNT_SECTORS) * 512) {
        free(d);
        say(s_acc_st, "No accounts there (DiskConfig.bin missing or too short).");
        return;
    }
    for (i = 0; i < ACCOUNT_SECTORS; i++)
        memcpy(s_sectors[i], d + (size_t)(1 + i) * 512, 512);
    wipe(d, n);
    free(d);
    validate_accounts();
}

static void validate_accounts(void)
{
    int i, valid = 0, users = 0;
    char msg[400];
    for (i = 0; i < ACCOUNT_SECTORS; i++) {
        const uint8_t *s = s_sectors[i];
        int k, empty = 1;
        for (k = 0; k < 512; k++) if (s[k]) { empty = 0; break; }
        if (empty) continue;
        if (!config_sector_ok(s)) { say(s_acc_st, "Those sectors are not an Xbox drive's account area (wrong file?)."); return; }
        valid++;
        if (i >= 3 && s[24] && memcmp(s + 24, "SN.", 3) != 0) {
            char tag[17];
            memcpy(tag, s + 24, 16); tag[16] = 0;
            for (k = 0; tag[k]; k++) if (tag[k] < 32 || tag[k] > 126) { tag[k] = 0; break; }
            if (tag[0]) {
                if (users++) strncat(s_gamertags, ", ", sizeof s_gamertags - strlen(s_gamertags) - 1);
                strncat(s_gamertags, tag, sizeof s_gamertags - strlen(s_gamertags) - 1);
            }
        }
    }
    if (!valid) { say(s_acc_st, "No Xbox Live accounts in that file (sectors 9-19 are empty)."); return; }
    s_acc_ok = 1;
    snprintf(msg, sizeof msg, users ? "Found account(s) %s; they are added when you Save." : "Found the machine account but no player accounts.",
             s_gamertags);
    say(s_acc_st, msg);
}

static int write_accounts(void)
{
    char path[PATH_MAX], bak[PATH_MAX + 32];
    uint8_t cfg[16 * 512];
    FILE *f;
    int i;
    path_data("DiskConfig.bin", path, sizeof path);
    memset(cfg, 0, sizeof cfg);
    if ((f = fopen(path, "rb")) != NULL) {
        size_t got = fread(cfg, 1, sizeof cfg, f);
        (void)got;
        fclose(f);
        snprintf(bak, sizeof bak, "%s.before-insignia-setup", path);
        if (!am_exists(bak)) CopyFileA(path, bak, TRUE);
    }
    for (i = 0; i < ACCOUNT_SECTORS; i++)
        memcpy(cfg + (1 + i) * 512, s_sectors[i], 512);
    return write_file(path, cfg, sizeof cfg);
}

/* ---- messages ---------------------------------------------------------------------------------- */
static void tell(const char *text, int icon);

/* ---- saving ----------------------------------------------------------------------------------- */
static int save_identity(void)
{
    char path[PATH_MAX], line[64];
    uint8_t k[16];
    int i, ok;
    if (!verified()) {
        tell("Not saved: the EEPROM and hard-drive key are not verified against your console's BIOS yet.\n\n"
             "Nothing is saved or sent to Insignia until they are.", T_WARN);
        return 0;
    }
    hex_key(s_key.t, k);
    path_data("", path, sizeof path); mkdirs(path);
    path_data("Identity", path, sizeof path); mkdir(path, 0700);
    strcpy(line, "XboxHDKey: ");
    for (i = 0; i < 16; i++) sprintf(line + 11 + 2 * i, "%02X", k[i]);
    strcat(line, "\r\n");
    wipe(k, sizeof k);
    path_data("Identity/eeprom.bin", path, sizeof path);
    ok = write_file(path, s_eeprom, 256);
    path_data("Identity/hddinfo.txt", path, sizeof path);
    ok = ok && write_file(path, line, strlen(line));
    wipe(line, sizeof line);
    path_data("Identity/eepromkey.bin", path, sizeof path);
    ok = ok && write_file(path, s_eekey, 16);
    if (s_have_titlekeys) {
        path_data("Identity/titlekeys.bin", path, sizeof path);
        ok = ok && write_file(path, s_titlekeys, sizeof s_titlekeys);
        path_data("Identity/lankey.bin", path, sizeof path);     /* the XboxLANKey: system link with xemu, real Xboxes */
        ok = ok && write_file(path, s_titlekeys, 16);
    }
    if (!ok) { tell("Your identity could not be saved to the data folder (Identity).", T_ERROR); return 0; }
    return 1;
}

static void save(void)
{
    uint8_t k[16];
    if (!save_identity()) return;
    if (!s_have_titlekeys)
        tell("Saved without the game's own keys (they come from your console's BIOS and MCPX ROM in step 2).\n\n"
             "Insignia refused Halo 2's sign-in without its keys (KDC_ERR_POLICY). If Auto Modellista's sign-in "
             "is refused, add your BIOS and MCPX ROM here once and Save again.", T_WARN);
    if (s_acc_ok) {
        int m;
        hex_key(s_key.t, k);
        m = key_matches_accounts(k);
        wipe(k, sizeof k);
        if (m != 1) {
            tell(m == 0 ? "Your identity is saved, but the accounts on that drive were made on another console "
                          "(this hard-drive key did not sign them), so they were not added."
                        : "Your identity is saved, but the accounts on that drive could not be checked "
                          "(the game's default.xbe was not found), so they were not added.", T_WARN);
            say(s_status, "Identity saved. Accounts not added.");
            return;
        }
        if (!write_accounts()) { tell("The accounts could not be written to DiskConfig.bin in the data folder.", T_ERROR); return; }
    }
    say(s_status, s_acc_ok ? "Saved. Start Auto Modellista and sign in to Xbox Live."
                           : "Saved. Now add your account: recover from insignia.");
    tell(s_acc_ok ? "Your console identity and Xbox Live account are set up.\n\nStart Auto Modellista and sign in to Xbox Live."
                  : "Your console identity is set up.\n\nTo add your Xbox Live account, use \"recover from insignia\" "
                    "with your gamertag and the 16-digit number from your insignia.live Web Dashboard.",
         T_INFO);
}

/* ---- the look: Auto Modellista's own menus (am_ui.c), as the Windows tool ----------------------- */
#define SK_EDIT  RGB(6, 12, 62)              /* the info box's navy, inside the insets */
#define SK_INK   RGB(20, 24, 72)              /* body text on the white screen */
#define SK_BACK  RGB(40, 26, 82)              /* round the layout when the window's shape differs */
#define LAYOUT_W 960
#define LAYOUT_H 800

static int X(int v) { return (int)(v * s_scale + (v >= 0 ? 0.5f : -0.5f)); }
static RECT SR(const RECT *r) { RECT o; SetRect(&o, X(r->left), X(r->top), X(r->right), X(r->bottom)); return o; }

static void fonts_for(float scale)
{
    if (s_font_scale > 0 && scale > s_font_scale - 0.001f && scale < s_font_scale + 0.001f) return;
    if (s_font_scale > 0) {
        am_fonts_free(&s_f); am_fonts_free(&s_fb);
        DeleteObject(s_body); DeleteObject(s_bold);
    }
    am_fonts_make(&s_f, scale);
    am_fonts_make(&s_fb, 0.8f * scale);
    s_body = CreateFontA(-(int)(15 * scale + 0.5f), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0,
                         CLEARTYPE_QUALITY, 0, "Segoe UI");
    s_bold = CreateFontA(-(int)(15 * scale + 0.5f), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, 0,
                         CLEARTYPE_QUALITY, 0, "Segoe UI");
    s_font_scale = scale;
}

/* A status line: green once its step passed, red when something is wrong, amber while needed. */
static COLORREF skin_status_color(const char *t, int on_navy)
{
    if (!strncmp(t, "OK", 2) || !strncmp(t, "Verified", 8) || !strncmp(t, "Saved", 5) ||
        !strncmp(t, "Identity saved", 14) || !strncmp(t, "Recovered", 9) || !strncmp(t, "Account Recovery Successful", 27))
        return on_navy ? RGB(120, 222, 150) : RGB(16, 128, 52);
    if (!strncmp(t, "This is NOT", 11) || !strncmp(t, "Not a", 5) || !strncmp(t, "That ", 5) ||
        !strncmp(t, "No ", 3) || !strncmp(t, "The account was not", 19) ||
        strstr(t, "failed") || strstr(t, "Failed") || strstr(t, "wrong"))
        return on_navy ? RGB(255, 120, 110) : AM_C_RED;
    return on_navy ? AM_C_GOLD : RGB(178, 104, 0);
}

/* Word-wrapped text in r (am_gdi's DrawText is single-line): returns the height used. */
static int wrap_text(HDC dc, HFONT font, COLORREF c, const RECT *r, const char *s, int draw)
{
    HGDIOBJ o = SelectObject(dc, font);
    TEXTMETRICA tm;
    int y = r->top, maxw = r->right - r->left, lh;
    const char *p = s;
    GetTextMetricsA(dc, &tm);
    lh = tm.tmHeight > 0 && tm.tmHeight < X(19) ? tm.tmHeight : X(19);   /* Segoe UI's pitch: the layout is made for it */
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    while (*p) {
        int len = (int)strcspn(p, "\n"), cut = len, i;
        SIZE sz;
        GetTextExtentPoint32A(dc, p, len, &sz);
        if (sz.cx > maxw) {
            cut = 0;
            for (i = 1; i <= len; i++)
                if (i == len || p[i] == ' ') {
                    GetTextExtentPoint32A(dc, p, i, &sz);
                    if (sz.cx <= maxw) cut = i; else break;
                }
            if (!cut) {                                  /* one long word (a path): where it fills */
                for (i = 1; i <= len; i++) {
                    if ((p[i] & 0xC0) == 0x80) continue;
                    GetTextExtentPoint32A(dc, p, i, &sz);
                    if (sz.cx > maxw) break;
                    cut = i;
                }
                if (!cut) cut = 1;
            }
        }
        if (draw && cut) {
            RECT lr;
            SetRect(&lr, r->left, y, r->right + X(4), y + lh);
            DrawTextA(dc, p, cut, &lr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
        }
        y += lh;
        p += cut;
        while (*p == ' ') p++;
        if (*p == '\n' && cut == len) p++;
    }
    SelectObject(dc, o);
    return y - r->top;
}

static void fill_rect(HDC dc, const RECT *r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, r, b);
    DeleteObject(b);
}

static Item *focused(Screen *s) { return s->focus >= 0 && s->focus < s->nit ? &s->it[s->focus] : NULL; }

static void draw_edit(HDC dc, Item *it, int has_focus)
{
    Edit *e = it->edit;
    RECT a, tr;
    char disp[sizeof e->t];
    int n = (int)strlen(e->t), i, aw;
    SIZE sz;
    HRGN rg;
    HGDIOBJ o;
    SetRect(&a, X(it->r.left + 16), X(it->r.top + 7), X(it->r.right - 16), X(it->r.bottom - 7));
    aw = a.right - a.left;
    if (e->password) { for (i = 0; i < n; i++) disp[i] = '*'; disp[n] = 0; }
    else memcpy(disp, e->t, (size_t)n + 1);
    o = SelectObject(dc, s_f.info);
    if (e->caret > n) e->caret = n;
    GetTextExtentPoint32A(dc, disp, e->caret, &sz);
    if (sz.cx - e->scroll > aw - X(3)) e->scroll = sz.cx - aw + X(3);
    if (sz.cx < e->scroll) e->scroll = sz.cx;
    if (e->scroll < 0) e->scroll = 0;
    rg = CreateRectRgn(a.left, a.top, a.right, a.bottom);
    SelectClipRgn(dc, rg);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, AM_C_WHITE);
    SetRect(&tr, a.left - e->scroll, a.top, a.right + 8000, a.bottom);
    DrawTextA(dc, disp, n, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
    if (has_focus && s_blink) {
        RECT c;
        int x = a.left + sz.cx - e->scroll;
        SetRect(&c, x, a.top + X(2), x + (X(2) > 1 ? X(2) : 1), a.bottom - X(2));
        fill_rect(dc, &c, AM_C_GOLD);
    }
    SelectClipRgn(dc, NULL);
    DeleteObject(rg);
    SelectObject(dc, o);
    wipe(disp, sizeof disp);
}

static void compose(Screen *s, HDC dc, int top)
{
    RECT cr, rr;
    int i;
    Item *fi = top ? focused(s) : NULL;
    SetRect(&cr, 0, 0, X(s->w), X(s->h));
    am_ui_backdrop_ex(dc, &s_f, &cr, NULL, 0);
    for (i = 0; i < s->ndeco; i++) {
        const SkDeco *d = &s->deco[i];
        rr = SR(&d->r);
        switch (d->kind) {
        case DC_SECTION: am_ui_section(dc, &s_f, &rr, d->text); break;
        case DC_INSET:   am_ui_inset(dc, &s_f, &rr, fi && fi->kind == IT_EDIT && fi->edit == d->edit); break;
        case DC_TAG:     am_ui_tag(dc, &s_f, rr.left, rr.top, d->text, d->r.bottom > d->r.top, 1, 0, NULL); break;
        case DC_CAPTION: am_ui_text(dc, s_bold, AM_C_WHITE, &rr, d->text, DT_RIGHT | DT_VCENTER | DT_SINGLELINE); break;
        }
    }
    for (i = 0; i < s->nlb; i++) {
        const SkLabel *l = &s->lb[i];
        const char *t = l->t->t;
        rr = SR(&l->r);
        if (l->kind == LB_INFO) {
            if (t[0]) am_ui_infobox(dc, &s_f, &rr, t, skin_status_color(t, 1) != RGB(120, 222, 150));
            else am_ui_infobox(dc, &s_f, &rr, "", 0);
        } else
            wrap_text(dc, l->kind == LB_TEXT ? s_body : s_bold,
                      l->kind == LB_STATUS ? skin_status_color(t, 0) : l->kind == LB_LABEL ? AM_C_INDIGO : SK_INK,
                      &rr, t, 1);
    }
    for (i = 0; i < s->nit; i++) {
        Item *it = &s->it[i];
        rr = SR(&it->r);
        if (it->kind == IT_EDIT) draw_edit(dc, it, top && it == fi);
        else if (!it->enabled) am_ui_button_off(dc, &s_fb, &rr, it->text);
        else am_ui_button(dc, &s_fb, &rr, it->text, top && it == fi, top && (s->hover == i || s->pressed == i), 0, 0);
    }
}

static HDC make_dc(int w, int h, HBITMAP *bm, HGDIOBJ *old)
{
    BITMAPINFO bi;
    void *bits = NULL;
    HDC dc;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(NULL);
    *bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!*bm) { DeleteDC(dc); return NULL; }
    *old = SelectObject(dc, *bm);
    return dc;
}

static void free_dc(HDC dc, HBITMAP bm, HGDIOBJ old) { SelectObject(dc, old); DeleteObject(bm); DeleteDC(dc); }

/* Every open screen (the main one, then the dialogs over it, the ones below dimmed) onto the window. */
static void present(void)
{
    int pw = 0, ph = 0, i, bw, bh;
    HDC full;
    HBITMAP fbm;
    HGDIOBJ fold;
    RECT all;
    uint32_t *px;
    if (!s_win || !s_ren) return;
    SDL_GetWindowSizeInPixels(s_win, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    s_scale = (float)pw / LAYOUT_W < (float)ph / LAYOUT_H ? (float)pw / LAYOUT_W : (float)ph / LAYOUT_H;
    if (s_scale < 0.3f) s_scale = 0.3f;
    fonts_for(s_scale);
    if (!(full = make_dc(pw, ph, &fbm, &fold))) return;
    SetRect(&all, 0, 0, pw, ph);
    fill_rect(full, &all, SK_BACK);
    for (i = 0; i < s_depth; i++) {
        Screen *s = s_stack[i];
        int sw = X(s->w), sh = X(s->h), x, y;
        HDC dc;
        HBITMAP bm;
        HGDIOBJ old;
        if (i > 0 && (px = am_gdi_bits(full, &bw, &bh)) != NULL) {     /* the screens below, dimmed */
            size_t k, cnt = (size_t)bw * bh;
            for (k = 0; k < cnt; k++) px[k] = (px[k] >> 1 & 0x7F7F7F) | 0xFF000000u;
        }
        x = (pw - sw) / 2; y = (ph - sh) / 2;
        s->px = x; s->py = y;
        if (!(dc = make_dc(sw, sh, &bm, &old))) continue;
        compose(s, dc, i == s_depth - 1);
        BitBlt(full, x, y, sw, sh, dc, 0, 0, SRCCOPY);
        free_dc(dc, bm, old);
    }
    px = am_gdi_bits(full, &bw, &bh);
    if (!s_tex || s_tw != pw || s_th != ph) {
        if (s_tex) SDL_DestroyTexture(s_tex);
        s_tex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, pw, ph);
        s_tw = pw; s_th = ph;
    }
    if (s_tex && px) SDL_UpdateTexture(s_tex, NULL, px, bw * 4);
    free_dc(full, fbm, fold);
    SDL_RenderClear(s_ren);
    if (s_tex) SDL_RenderTexture(s_ren, s_tex, NULL, NULL);
    SDL_RenderPresent(s_ren);
    s_dirty = 0;
}

/* ---- building screens (as the Windows tool's skin_* helpers) ----------------------------------- */
static void skin_reset(Screen *s, int w, int h)
{
    s->nlb = s->ndeco = s->nit = s->npool = 0;
    s->w = w; s->h = h;
    s->focus = -1; s->hover = -1; s->pressed = -1;
    s->enter_id = s->esc_id = 0;
    s->done = 0;
}

static void skin_deco(Screen *s, int kind, int l, int t, int r, int b, const char *text, Edit *edit)
{
    if (s->ndeco >= SK_MAX) return;
    SetRect(&s->deco[s->ndeco].r, l, t, r, b);
    s->deco[s->ndeco].text = text;
    s->deco[s->ndeco].kind = kind;
    s->deco[s->ndeco].edit = edit;
    s->ndeco++;
}

/* A line of text (LB_TEXT), a step's status (LB_STATUS), a label or the info box (LB_INFO). */
static Text *sk_text(Screen *s, int kind, const char *text, int l, int t, int r, int b)
{
    Text *x = &s->pool[s->npool < SK_MAX - 1 ? s->npool++ : SK_MAX - 1];
    snprintf(x->t, sizeof x->t, "%s", text);
    if (s->nlb < SK_MAX) { s->lb[s->nlb].t = x; SetRect(&s->lb[s->nlb].r, l, t, r, b); s->lb[s->nlb].kind = kind; s->nlb++; }
    return x;
}

static Item *sk_item(Screen *s, int kind, const char *text, int l, int t, int r, int b, int id, Edit *e)
{
    Item *it;
    if (s->nit >= SK_MAX) return &s->it[SK_MAX - 1];
    it = &s->it[s->nit++];
    it->kind = kind; it->id = id; it->enabled = 1; it->text = text; it->edit = e;
    SetRect(&it->r, l, t, r, b);
    return it;
}

static Item *sk_button(Screen *s, const char *text, int l, int t, int r, int b, int id)
{ return sk_item(s, IT_BUTTON, text, l, t, r, b, id, NULL); }

/* An edit box in a navy inset l..r, t..b. */
static Item *sk_edit(Screen *s, Edit *e, int l, int t, int r, int b, int id)
{
    skin_deco(s, DC_INSET, l, t, r, b, NULL, e);
    return sk_item(s, IT_EDIT, NULL, l, t, r, b, id, e);
}

static int item_index(Screen *s, const Item *it) { return (int)(it - s->it); }

/* ---- input: focus, edit boxes, keys, mouse, gamepad -------------------------------------------- */
static Screen *top_screen(void) { return s_depth ? s_stack[s_depth - 1] : NULL; }

static void sync_text_input(void)
{
    Screen *s = top_screen();
    Item *f = s ? focused(s) : NULL;
    if (!s_win) return;
    if (f && f->kind == IT_EDIT && !s_busy) {
        if (!SDL_TextInputActive(s_win)) {
            SDL_PropertiesID p = SDL_CreateProperties();
            SDL_SetNumberProperty(p, SDL_PROP_TEXTINPUT_TYPE_NUMBER,
                                  f->edit->digits ? SDL_TEXTINPUT_TYPE_NUMBER_PASSWORD_HIDDEN
                                  : f->edit->password ? SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN
                                  : SDL_TEXTINPUT_TYPE_TEXT);
            SDL_SetBooleanProperty(p, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN, false);
            SDL_StartTextInputWithProperties(s_win, p);
            SDL_DestroyProperties(p);
        }
    } else if (SDL_TextInputActive(s_win))
        SDL_StopTextInput(s_win);
}

static void set_focus(Screen *s, int i)
{
    if (i == s->focus) return;
    if (SDL_TextInputActive(s_win)) SDL_StopTextInput(s_win);    /* restarted with this box's kind */
    s->focus = i;
    if (i >= 0 && s->it[i].kind == IT_EDIT) s->it[i].edit->caret = (int)strlen(s->it[i].edit->t);
    s_blink = 1; s_blink_t = SDL_GetTicks();
    sync_text_input();
    s_dirty = 1;
}

static void focus_step(Screen *s, int d)
{
    int i, k;
    for (k = 1; k <= s->nit; k++) {
        i = ((s->focus < 0 ? (d > 0 ? -1 : 0) : s->focus) + d * k + s->nit * 4) % s->nit;
        if (s->it[i].enabled) { set_focus(s, i); return; }
    }
}

/* The d-pad and arrow keys: the nearest item that way (the nearest row first). */
static void focus_move(Screen *s, int dx, int dy)
{
    Item *f = focused(s);
    int i, best = -1;
    long bp = 0, bs = 0;
    int cx, cy;
    if (!f) { focus_step(s, 1); return; }
    cx = (f->r.left + f->r.right) / 2; cy = (f->r.top + f->r.bottom) / 2;
    for (i = 0; i < s->nit; i++) {
        const Item *c = &s->it[i];
        int ccx = (c->r.left + c->r.right) / 2, ccy = (c->r.top + c->r.bottom) / 2;
        long prim, sec;
        if (c == f || !c->enabled) continue;
        if (dy) {
            prim = (ccy - cy) * dy;
            if (prim <= 8) continue;
            sec = labs((long)ccx - cx);
            if (ccx >= f->r.left && ccx <= f->r.right) sec = 0;
            if (cx >= c->r.left && cx <= c->r.right) sec = 0;
        } else {
            prim = (ccx - cx) * dx;
            if (prim <= 8 || c->r.bottom <= f->r.top || c->r.top >= f->r.bottom) continue;    /* the same row */
            sec = labs((long)ccy - cy);
        }
        if (best < 0 || (dy ? (prim < bp - 20 || (prim <= bp + 20 && sec < bs)) : (prim < bp || (prim == bp && sec < bs)))) {
            best = i; bp = prim; bs = sec;
        }
    }
    if (best >= 0) set_focus(s, best);
}

static void on_change(Edit *e);

static int edit_insert(Edit *e, const char *txt)
{
    int n = (int)strlen(e->t), lim = e->limit > 0 && e->limit < (int)sizeof e->t ? e->limit : (int)sizeof e->t - 1, changed = 0;
    for (; *txt; txt++) {
        unsigned char c = (unsigned char)*txt;
        if (c < 32 || c == 127) continue;
        if (e->ascii && c > 126) continue;
        if (n >= lim) break;
        memmove(e->t + e->caret + 1, e->t + e->caret, (size_t)(n - e->caret) + 1);
        e->t[e->caret++] = (char)c;
        n++;
        changed = 1;
    }
    if (changed) on_change(e);
    return changed;
}

static void edit_key(Edit *e, SDL_Keycode k)
{
    int n = (int)strlen(e->t), a, b;
    switch (k) {
    case SDLK_LEFT:  while (e->caret > 0 && ((unsigned char)e->t[--e->caret] & 0xC0) == 0x80) {} break;
    case SDLK_RIGHT: if (e->caret < n) { e->caret++; while (e->caret < n && ((unsigned char)e->t[e->caret] & 0xC0) == 0x80) e->caret++; } break;
    case SDLK_HOME:  e->caret = 0; break;
    case SDLK_END:   e->caret = n; break;
    case SDLK_BACKSPACE:
        if (e->caret <= 0) return;
        b = e->caret; a = b - 1;
        while (a > 0 && ((unsigned char)e->t[a] & 0xC0) == 0x80) a--;
        memmove(e->t + a, e->t + b, (size_t)(n - b) + 1);
        e->caret = a;
        on_change(e);
        break;
    case SDLK_DELETE:
        if (e->caret >= n) return;
        a = e->caret; b = a + 1;
        while (b < n && ((unsigned char)e->t[b] & 0xC0) == 0x80) b++;
        memmove(e->t + a, e->t + b, (size_t)(n - b) + 1);
        on_change(e);
        break;
    }
    s_blink = 1; s_blink_t = SDL_GetTicks();
}

static void paste(Edit *e)
{
    char *c = SDL_GetClipboardText();
    if (c) { edit_insert(e, c); wipe(c, strlen(c)); SDL_free(c); }
}

static void activate(Screen *s, int i)
{
    Item *it;
    if (i < 0 || i >= s->nit) return;
    it = &s->it[i];
    if (!it->enabled) return;
    s_dirty = 1;
    s->command(s, it->id);
}

static void key_down(Screen *s, SDL_Keycode k, SDL_Keymod mod)
{
    Item *f = focused(s);
    Edit *e = f && f->kind == IT_EDIT ? f->edit : NULL;
    s_dirty = 1;
    switch (k) {
    case SDLK_TAB: focus_step(s, (mod & SDL_KMOD_SHIFT) ? -1 : 1); return;
    case SDLK_RETURN: case SDLK_KP_ENTER:
        if (s->enter_id) s->command(s, s->enter_id);
        else if (f) activate(s, s->focus);
        return;
    case SDLK_ESCAPE: if (s->esc_id) s->command(s, s->esc_id); return;
    case SDLK_SPACE: if (f && !e) activate(s, s->focus); return;
    case SDLK_UP: focus_move(s, 0, -1); return;
    case SDLK_DOWN: focus_move(s, 0, 1); return;
    case SDLK_LEFT: case SDLK_RIGHT:
        if (e) edit_key(e, k); else focus_move(s, k == SDLK_LEFT ? -1 : 1, 0);
        return;
    case SDLK_HOME: case SDLK_END: case SDLK_BACKSPACE: case SDLK_DELETE:
        if (e) edit_key(e, k);
        return;
    case SDLK_V: if (e && (mod & SDL_KMOD_CTRL)) paste(e); return;
    case SDLK_INSERT: if (e && (mod & SDL_KMOD_SHIFT)) paste(e); return;
    }
}

static int item_at(Screen *s, int x, int y)
{
    int i;
    POINT p;
    p.x = x; p.y = y;
    for (i = 0; i < s->nit; i++) if (s->it[i].enabled && PtInRect(&s->it[i].r, p)) return i;
    return -1;
}

/* Window points -> the screen's layout units. */
static void to_layout(Screen *s, float wx, float wy, int *x, int *y)
{
    float d = SDL_GetWindowPixelDensity(s_win);
    if (d <= 0) d = 1;
    *x = (int)((wx * d - s->px) / s_scale);
    *y = (int)((wy * d - s->py) / s_scale);
}

static void click_caret(Item *it, int lx)
{
    Edit *e = it->edit;
    HBITMAP bm;
    HGDIOBJ old, of;
    HDC dc = make_dc(4, 4, &bm, &old);
    int n = (int)strlen(e->t), i, want = X(lx) - X(it->r.left + 16) + e->scroll, best = n;
    char disp[sizeof e->t];
    if (!dc) return;
    if (e->password) { for (i = 0; i < n; i++) disp[i] = '*'; disp[n] = 0; } else memcpy(disp, e->t, (size_t)n + 1);
    of = SelectObject(dc, s_f.info);
    for (i = 0; i <= n; i++) {
        SIZE sz, nx;
        if (i < n && ((unsigned char)disp[i] & 0xC0) == 0x80) continue;
        GetTextExtentPoint32A(dc, disp, i, &sz);
        if (i == n) { best = n; break; }
        GetTextExtentPoint32A(dc, disp, i + 1, &nx);
        if (want < (sz.cx + nx.cx) / 2) { best = i; break; }
    }
    SelectObject(dc, of);
    free_dc(dc, bm, old);
    wipe(disp, sizeof disp);
    e->caret = best;
}

static void handle(SDL_Event *ev)
{
    Screen *s = top_screen();
    int x, y, i;
    switch (ev->type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (!s_busy) s_quit = 1;                /* busy: the game or a file dialog is open (Windows: disabled) */
        return;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_RESIZED:
        s_dirty = 1;
        return;
    case SDL_EVENT_GAMEPAD_ADDED:
        SDL_OpenGamepad(ev->gdevice.which);
        return;
    }
    if (s_busy || !s) return;
    switch (ev->type) {
    case SDL_EVENT_KEY_DOWN:
        key_down(s, ev->key.key, ev->key.mod);
        break;
    case SDL_EVENT_TEXT_INPUT: {
        Item *f = focused(s);
        if (f && f->kind == IT_EDIT) { edit_insert(f->edit, ev->text.text); s_blink = 1; s_blink_t = SDL_GetTicks(); s_dirty = 1; }
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
        to_layout(s, ev->motion.x, ev->motion.y, &x, &y);
        i = item_at(s, x, y);
        if (i != s->hover) { s->hover = i; s_dirty = 1; }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (ev->button.button != SDL_BUTTON_LEFT) break;
        to_layout(s, ev->button.x, ev->button.y, &x, &y);
        i = item_at(s, x, y);
        if (i >= 0) {
            set_focus(s, i);
            if (s->it[i].kind == IT_EDIT) click_caret(&s->it[i], x);
            else s->pressed = i;
            s_dirty = 1;
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (ev->button.button != SDL_BUTTON_LEFT) break;
        to_layout(s, ev->button.x, ev->button.y, &x, &y);
        i = s->pressed;
        s->pressed = -1;
        s_dirty = 1;
        if (i >= 0 && item_at(s, x, y) == i) activate(s, i);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        s_dirty = 1;
        switch (ev->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: focus_move(s, 0, -1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: focus_move(s, 0, 1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: focus_move(s, -1, 0); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: focus_move(s, 1, 0); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: {             /* A: press; on a text box, its keyboard */
            Item *f = focused(s);
            if (!f) focus_step(s, 1);
            else if (f->kind == IT_EDIT) { if (SDL_TextInputActive(s_win)) SDL_StopTextInput(s_win); sync_text_input(); }
            else activate(s, s->focus);
            break;
        }
        case SDL_GAMEPAD_BUTTON_EAST:               /* B: back */
            if (s->esc_id) s->command(s, s->esc_id);
            break;
        case SDL_GAMEPAD_BUTTON_START: {             /* Start: a dialog's OK */
            if (s->enter_id) s->command(s, s->enter_id);
            break;
        }
        }
        break;
    }
}

static void deck_deliver(const SDL_Event *ev, void *ctx)
{
    SDL_Event e = *ev;
    (void)ctx;
    handle(&e);
}

/* Waits up to ms for events, handles them, redraws when something changed. */
static void pump(int ms)
{
    SDL_Event ev;
    Uint64 now;
    if (s_dirty) present();
    if (SDL_WaitEventTimeout(&ev, am_deck_wait_ms(ms))) {
        if (!am_deck_filter(&ev)) handle(&ev);
        while (SDL_PollEvent(&ev)) if (!am_deck_filter(&ev)) handle(&ev);
    }
    am_deck_flush(deck_deliver, NULL);      /* Steam Deck: keys that were not Steam's copies */
    now = SDL_GetTicks();
    if (now - s_blink_t >= 530) {
        Screen *s = top_screen();
        Item *f = s ? focused(s) : NULL;
        s_blink = !s_blink; s_blink_t = now;
        if (f && f->kind == IT_EDIT) s_dirty = 1;
    }
    if (s_dirty) present();
}

static void push_screen(Screen *s)
{
    if (s_depth < 4) s_stack[s_depth++] = s;
    sync_text_input();
    s_dirty = 1;
}

static void pop_screen(void)
{
    if (s_depth > 1) s_depth--;
    if (SDL_TextInputActive(s_win)) SDL_StopTextInput(s_win);
    sync_text_input();
    s_dirty = 1;
}

/* A dialog over the window until it answers (s->done); 0 when the window is closed. */
static int run_modal(Screen *s)
{
    push_screen(s);
    while (!s->done && !s_quit) pump(250);
    pop_screen();
    present();
    return s_quit ? 0 : s->done;
}

/* ---- message boxes (MessageBoxA) --------------------------------------------------------------- */
static void msg_command(Screen *s, int id) { if (id == ID_MSG_OK) s->done = 1; }

static int text_height(const char *text, int width)
{
    HBITMAP bm;
    HGDIOBJ old;
    HDC dc;
    RECT r;
    int h;
    fonts_for(s_scale);
    if (!(dc = make_dc(4, 4, &bm, &old))) return 100;
    SetRect(&r, 0, 0, X(width), 100000);
    h = wrap_text(dc, s_body, SK_INK, &r, text, 0);
    free_dc(dc, bm, old);
    return (int)(h / s_scale + 0.999f);
}

static void tell(const char *text, int icon)
{
    Screen *s = &s_scr_msg;
    int th, y;
    if (s_cli || !s_win) { fprintf(stderr, "%s\n", text); return; }
    th = text_height(text, 520);
    y = 64 + th + 22;
    skin_reset(s, 640, y + 34 + 70);
    skin_deco(s, DC_TAG, 66, 6, 66, 6, icon == T_ERROR ? "error" : icon == T_WARN ? "warning" : "setup insignia", NULL);
    sk_text(s, LB_TEXT, text, 60, 64, 580, 64 + th);
    sk_button(s, "ok", 470, y, 580, y + 34, ID_MSG_OK);
    s->enter_id = ID_MSG_OK; s->esc_id = ID_MSG_OK;
    s->command = msg_command;
    s->focus = 0;
    run_modal(s);
}

/* A path typed in the window, where no file dialog could open. */
static void ask_command(Screen *s, int id)
{
    if (id == ID_ASK_OK || id == ID_ASK_EDIT) s->done = 1;
    if (id == ID_ASK_CANCEL) s->done = -1;
}

static int ask_path(const char *what, char *path, size_t n)
{
    Screen *s = &s_scr_ask;
    char msg[400];
    int r;
    snprintf(msg, sizeof msg, "No file dialog could be opened here. Type or paste the path of %s:", what);
    skin_reset(s, 640, 300);
    skin_deco(s, DC_TAG, 66, 6, 66, 6, "choose a file", NULL);
    sk_text(s, LB_TEXT, msg, 60, 64, 580, 112);
    edit_clear(&s_ask_edit);
    s_ask_edit.limit = 0;
    sk_edit(s, &s_ask_edit, 60, 120, 580, 152, ID_ASK_EDIT);
    sk_button(s, "ok", 350, 170, 460, 204, ID_ASK_OK);
    sk_button(s, "cancel", 472, 170, 580, 204, ID_ASK_CANCEL);
    s->enter_id = ID_ASK_OK; s->esc_id = ID_ASK_CANCEL;
    s->command = ask_command;
    s->focus = 0;
    r = run_modal(s);
    path[0] = 0;
    if (r == 1 && s_ask_edit.t[0]) snprintf(path, n, "%s", s_ask_edit.t);
    return path[0] != 0;
}

/* ---- choosing files (GetOpenFileNameA, SHBrowseForFolderA) ------------------------------------- */
typedef struct { SDL_AtomicInt done; int failed; char path[PATH_MAX]; } DlgWait;

static void SDLCALL dlg_done(void *u, const char *const *list, int filter)
{
    DlgWait *w = (DlgWait *)u;
    (void)filter;
    if (!list) w->failed = 1;
    else if (list[0]) snprintf(w->path, sizeof w->path, "%s", list[0]);
    SDL_SetAtomicInt(&w->done, 1);
}

static char s_last_dir[PATH_MAX];

/* folder: a folder, not a file. Returns 1 with path set. */
static int browse(const char *title, const char *what, const SDL_DialogFileFilter *flt, int nflt, int folder,
                  char *path, size_t n)
{
    DlgWait w;
    SDL_PropertiesID p;
    memset(&w, 0, sizeof w);
    path[0] = 0;
    p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, s_win);
    SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_TITLE_STRING, title);
    if (s_last_dir[0]) SDL_SetStringProperty(p, SDL_PROP_FILE_DIALOG_LOCATION_STRING, s_last_dir);
    if (flt) {
        SDL_SetPointerProperty(p, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, (void *)flt);
        SDL_SetNumberProperty(p, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, nflt);
    }
    if (SDL_TextInputActive(s_win)) SDL_StopTextInput(s_win);
    s_busy++;
    SDL_ShowFileDialogWithProperties(folder ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE, dlg_done, &w, p);
    while (!SDL_GetAtomicInt(&w.done)) pump(100);
    s_busy--;
    SDL_DestroyProperties(p);
    sync_text_input();
    if (w.failed) {
        fprintf(stderr, "Setup Insignia: no file dialog (%s)\n", SDL_GetError());
        return ask_path(what, path, n);
    }
    if (!w.path[0]) return 0;
    snprintf(path, n, "%s", w.path);
    {   /* the next dialog opens where this one ended */
        char *sl;
        snprintf(s_last_dir, sizeof s_last_dir, "%s", w.path);
        if (!folder && (sl = strrchr(s_last_dir, '/')) != NULL) sl[1] = 0;
        else if (folder) strncat(s_last_dir, "/", sizeof s_last_dir - strlen(s_last_dir) - 1);
    }
    return 1;
}

static const SDL_DialogFileFilter F_EEPROM[] = { { "EEPROM (*.bin)", "bin" }, { "All files", "*" } };
static const SDL_DialogFileFilter F_BIOS[] = { { "BIOS image (*.bin)", "bin" }, { "All files", "*" } };
static const SDL_DialogFileFilter F_MCPX[] = { { "MCPX boot ROM (*.bin)", "bin" }, { "All files", "*" } };
static const SDL_DialogFileFilter F_HDDINFO[] = { { "hddinfo.txt", "txt" }, { "All files", "*" } };
static const SDL_DialogFileFilter F_DRIVE[] = { { "Drive dump or image (*.bin;*.img;*.qcow2;*.raw)", "bin;img;qcow2;raw" },
                                                { "All files", "*" } };

/* ---- Recover from Insignia ---------------------------------------------------------------------- */
static void rec_digits_only(Edit *e)
{
    char d[17];
    int i, n = 0;
    for (i = 0; e->t[i] && n < 16; i++) if (e->t[i] >= '0' && e->t[i] <= '9') d[n++] = e->t[i];
    d[n] = 0;
    if (strcmp(e->t, d)) {
        wipe(e->t, sizeof e->t);
        memcpy(e->t, d, (size_t)n + 1);
        e->caret = n;
    }
    wipe(d, sizeof d);
}

static void on_change(Edit *e)
{
    if (e == &s_key) update_state();
    else if (e == &s_rec_num) rec_digits_only(e);
    s_dirty = 1;
}

static void rec_command(Screen *s, int id)
{
    if (id == ID_REC_OK) s->done = 1;
    else if (id == ID_REC_CANCEL) s->done = -1;
}

static int ask_recover(char *tag, unsigned tagn, char *num, unsigned numn)
{
    Screen *s = &s_scr_rec;
    int r;
    skin_reset(s, 640, 440);
    skin_deco(s, DC_TAG, 66, 6, 66, 6, "recover account", NULL);               /* a smaller tag */
    sk_text(s, LB_TEXT, "Sign in to your Web Dashboard at insignia.live and press Reveal to see your account's "
            "16-digit number. Don't share it: it lets anyone recover your account.", 84, 58, 560, 116);
    sk_text(s, LB_LABEL, "gamertag", 84, 131, 226, 156);
    edit_clear(&s_rec_tag); s_rec_tag.limit = 15; s_rec_tag.ascii = 1;
    sk_edit(s, &s_rec_tag, 230, 124, 560, 156, ID_REC_TAG);
    sk_text(s, LB_LABEL, "16-digit number", 84, 173, 226, 198);
    edit_clear(&s_rec_num); s_rec_num.limit = 32; s_rec_num.password = 1; s_rec_num.digits = 1;
    sk_edit(s, &s_rec_num, 230, 166, 560, 198, ID_REC_NUM);
    sk_text(s, LB_TEXT, "Paste it as shown (0000-0000-0000-0000): the dashes are dropped.", 232, 204, 560, 244);
    sk_text(s, LB_TEXT, "Recover starts Auto Modellista in its window. About a minute later it signs this console in to "
            "Insignia, fetches your account and closes by itself.", 84, 248, 560, 312);
    sk_button(s, "recover", 330, 318, 440, 352, ID_REC_OK);
    sk_button(s, "cancel", 452, 318, 560, 352, ID_REC_CANCEL);
    s->enter_id = ID_REC_OK; s->esc_id = ID_REC_CANCEL;
    s->command = rec_command;
    s->focus = 0;
    r = run_modal(s);
    snprintf(tag, tagn, "%s", s_rec_tag.t);
    snprintf(num, numn, "%s", s_rec_num.t);
    edit_clear(&s_rec_num);
    return r == 1;
}

static const char *recover_result(int code)
{
    switch (code) {
    case 0:  return NULL;
    case 10: return "The game did not receive the gamertag and number.";
    case 11: return "This console could not sign in to Insignia. Check that the console is registered with "
                    "Insignia and your internet connection.";
    case 12: return "Insignia did not answer in time. Check your internet connection and try again.";
    case 13: return "Insignia did not accept that gamertag and number. Check both on your insignia.live "
                    "Web Dashboard (the number changes if you reveal a new one).";
    case 14: return "The account could not be saved to DiskConfig.bin in the data folder.";
    case 15: return "All eight account slots on this console are in use.";
    default: return "The recovery did not finish. recovery_*.log in the data folder's logs says why.";
    }
}

/* The environment the game gets: this one, with the recovery's variables set (the Windows
 * tool sets them for the child only, too). */
static char **child_env(const char *const *set, int nset)
{
    int n = 0, i, k;
    char **env;
    while (environ[n]) n++;
    if (!(env = (char **)calloc((size_t)n + (size_t)nset + 1, sizeof *env))) return NULL;
    for (i = 0, k = 0; i < n; i++) {
        int j, skip = 0;
        for (j = 0; j < nset && !skip; j++) {
            size_t l = strcspn(set[j], "=");
            if (!strncmp(environ[i], set[j], l) && environ[i][l] == '=') skip = 1;
        }
        if (!skip) env[k++] = environ[i];
    }
    for (i = 0; i < nset; i++) env[k++] = (char *)set[i];
    env[k] = NULL;
    return env;
}

/* Runs the game to recover the account. Only reached with a verified identity
 * that is saved: the game re-checks it with eepromkey.bin before its router
 * lets anything out. */
static void recover(void)
{
    char tag[32], num[40], exe[PATH_MAX], line[96], logs[PATH_MAX], out_log[PATH_MAX + 64], err_log[PATH_MAX + 64];
    char hex[33], stamp[32];
    char v_acct[] = "AM_ACCT=recover", v_input[48], v_ee[PATH_MAX + 32], v_hd[64], v_eek[PATH_MAX + 40],
         v_tk[PATH_MAX + 40], v_net[] = "RECOMP_NET=1", v_fb[] = "RECOMP_FB_WINDOW=1", v_kb[] = "RECOMP_KEYBOARD=1",
         v_gpu[] = "RECOMP_GPU=d3d11", path[PATH_MAX];
    const char *vars[10];
    unsigned i, digits = 0;
    uint8_t k[16];
    int fds[2], code = 19, status = 0;
    pid_t pid;
    char **env;
    time_t now;
    struct tm tmv;
    const char *why;

    if (!verified()) { tell("Recover is locked until your identity is verified (steps 1-3).", T_WARN); return; }
    if (!save_identity()) return;
    {   /* the game beside this program (in the AppImage it is not in the install folder) */
        char self[PATH_MAX], *sl;
        ssize_t sn = readlink("/proc/self/exe", self, sizeof self - 1);
        if (sn > 0) { self[sn] = 0; if ((sl = strrchr(self, '/')) != NULL) *sl = 0; }
        else snprintf(self, sizeof self, "%s", s_root);
        snprintf(exe, sizeof exe, "%s/%s", self, GAME_BIN);
    }
    if (access(exe, X_OK) != 0) { tell(GAME_BIN " was not found beside Setup Insignia.", T_ERROR); return; }
    if (!ask_recover(tag, sizeof tag, num, sizeof num)) { wipe(num, sizeof num); return; }
    for (i = 0; num[i]; i++) if (num[i] >= '0' && num[i] <= '9') digits++;
    if (!tag[0] || digits != 16) {
        wipe(num, sizeof num);
        tell("Enter your gamertag and the full 16-digit number from your insignia.live Web Dashboard.", T_WARN);
        return;
    }
    now = time(NULL);
    localtime_r(&now, &tmv);
    strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", &tmv);
    {   /* a copy of the drive's account area before the game writes it */
        char cfg[PATH_MAX], bak[PATH_MAX + 64];
        path_data("DiskConfig.bin", cfg, sizeof cfg);
        snprintf(bak, sizeof bak, "%s/DiskConfig.before-recovery-%s.bin", data_dir(), stamp);
        if (am_exists(cfg)) CopyFileA(cfg, bak, TRUE);
    }
    path_data("logs", logs, sizeof logs);
    mkdirs(logs);
    if (pipe(fds) != 0) { wipe(num, sizeof num); tell("Could not start the recovery.", T_ERROR); return; }
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);          /* only the read end goes to the game */

    /* The identity, as the launcher gives it. */
    hex_key(s_key.t, k);
    for (i = 0; i < 16; i++) sprintf(hex + 2 * i, "%02X", k[i]);
    wipe(k, sizeof k);
    snprintf(v_input, sizeof v_input, "AM_ACCT_INPUT=%d", fds[0]);
    path_data("Identity/eeprom.bin", path, sizeof path);    snprintf(v_ee, sizeof v_ee, "RECOMP_XBOX_EEPROM=%s", path);
    snprintf(v_hd, sizeof v_hd, "RECOMP_XBOX_HDKEY=%s", hex);
    wipe(hex, sizeof hex);
    path_data("Identity/eepromkey.bin", path, sizeof path); snprintf(v_eek, sizeof v_eek, "RECOMP_XBOX_EEPROM_KEY_FILE=%s", path);
    path_data("Identity/titlekeys.bin", path, sizeof path); snprintf(v_tk, sizeof v_tk, "RECOMP_XBOX_TITLE_KEYS=%s", path);
    vars[0] = v_acct; vars[1] = v_input; vars[2] = v_ee; vars[3] = v_hd; vars[4] = v_eek; vars[5] = v_tk;
    vars[6] = v_net; vars[7] = v_fb; vars[8] = v_kb;
    vars[9] = v_gpu;                                          /* a controller, or the game waits on a screen: RECOMP_KEYBOARD */
    env = child_env(vars, 10);
    snprintf(out_log, sizeof out_log, "%s/recovery_%s_stdout.log", logs, stamp);
    snprintf(err_log, sizeof err_log, "%s/recovery_%s.log", logs, stamp);

    /* Started like the launcher: in the install folder, its output in files, the pipe's read end inherited. */
    pid = env ? fork() : -1;
    if (pid == 0) {
        int o = open(out_log, O_WRONLY | O_CREAT | O_TRUNC, 0644), e = open(err_log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (chdir(s_root) != 0) _exit(19);
        if (o >= 0) { dup2(o, 1); close(o); }
        if (e >= 0) { dup2(e, 2); close(e); }
        execve(exe, (char *const[]){ exe, NULL }, env);
        _exit(19);
    }
    wipe(v_hd, sizeof v_hd);
    free(env);
    close(fds[0]);
    if (pid < 0) {
        close(fds[1]); wipe(num, sizeof num);
        tell("Could not start Auto Modellista.", T_ERROR);
        return;
    }
    snprintf(line, sizeof line, "%s\n%s\n", tag, num);
    if (write(fds[1], line, strlen(line)) < 0) { /* the game says so (code 10) */ }
    close(fds[1]);
    wipe(line, sizeof line);
    wipe(num, sizeof num);
    say(s_status, "Auto Modellista is fetching your account (it closes by itself)...");
    s_busy++;
    if (SDL_TextInputActive(s_win)) SDL_StopTextInput(s_win);
    {
        Uint64 start = SDL_GetTicks();
        pid_t r;
        present();
        while ((r = waitpid(pid, &status, WNOHANG)) == 0) {
            pump(500);
            if (SDL_GetTicks() - start > 300000) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                status = -1;
                break;
            }
        }
        if (r < 0) status = -1;
    }
    s_busy--;
    sync_text_input();
    code = status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 19;
    if (s_win) SDL_RaiseWindow(s_win);
    why = recover_result(code);
    if (why) { say(s_status, "The account was not recovered."); tell(why, T_ERROR); return; }
    snprintf(line, sizeof line, "OK: %s recovered from Insignia", tag);
    say(s_acc_st, line);
    say(s_status, "Account Recovery Successful");
    tell("Account Recovery Successful", T_INFO);
}

/* ---- import from another port ------------------------------------------------------------------ */
/* A profile another recompiled port already set up (see insignia_setup.c): its Identity folder and the
 * DiskConfig.bin beside it, with the same checks as by hand. Returns 1 when the identity verified. */
static int import_install(const char *dir)
{
    static const char *const sub[] = { "Identity", "SaveData/Identity", "data/Identity" };
    char id[PATH_MAX], p[PATH_MAX + 64], msg[400];
    size_t i;
    id[0] = 0;
    for (i = 0; i < sizeof sub / sizeof sub[0]; i++) {
        snprintf(p, sizeof p, "%s/%s/eeprom.bin", dir, sub[i]);
        if (am_exists(p)) { snprintf(id, sizeof id, "%s/%s", dir, sub[i]); break; }
    }
    if (!id[0]) {
        snprintf(p, sizeof p, "%s/eeprom.bin", dir);              /* the Identity folder itself */
        if (am_exists(p)) snprintf(id, sizeof id, "%s", dir);
    }
    if (!id[0]) {
        tell("No profile there: choose the folder of an install that has Identity/eeprom.bin "
             "(for example another port's SaveData folder).", T_WARN);
        return 0;
    }
    snprintf(p, sizeof p, "%s/eeprom.bin", id);
    edit_set(&s_ee, p);
    check_eeprom(p);
    if (!s_ee_ok) return 0;
    snprintf(p, sizeof p, "%s/eepromkey.bin", id);
    unlock_with_key_file(p);
    if (s_unlocked)
        say(s_bios_st, "OK: verified with the EEPROM key that install saved from your console's BIOS.");
    else
        say(s_bios_st, "That install has no EEPROM key that opens this EEPROM: add your BIOS and MCPX ROM here.");
    snprintf(p, sizeof p, "%s/hddinfo.txt", id);
    if (am_exists(p)) key_from_hddinfo(p);
    {   /* DiskConfig.bin beside the Identity folder (or inside the chosen one) */
        char parent[PATH_MAX], *sl;
        snprintf(parent, sizeof parent, "%s", id);
        if ((sl = strrchr(parent, '/')) != NULL) *sl = 0;
        snprintf(p, sizeof p, "%s/DiskConfig.bin", parent);
        if (!am_exists(p)) snprintf(p, sizeof p, "%s/DiskConfig.bin", id);
        if (am_exists(p)) {
            edit_set(&s_acc, p);
            accounts_from_config(p);
        }
    }
    update_state();
    snprintf(msg, sizeof msg, "%s", !verified() ? "Imported, but not verified yet: see the steps above."
                              : s_have_titlekeys ? "Imported and verified. Save to put it in this install."
                              : "Imported and verified. Add your BIOS + MCPX ROM (step 2) for the game's keys, then Save.");
    say(s_status, msg);
    return verified();
}

/* ---- startup ---------------------------------------------------------------------------------- */
static void load_current(void)
{
    char path[PATH_MAX];
    path_data("Identity/eeprom.bin", path, sizeof path);
    if (!am_exists(path)) { update_state(); return; }
    edit_set(&s_ee, path);
    check_eeprom(path);
    unlock_with_saved_key();
    if (s_unlocked)
        say(s_bios_st, s_have_titlekeys ? "OK: verified earlier against your console's BIOS (eepromkey.bin)."
                                        : "Verified earlier, but titlekeys.bin is missing: add your BIOS again.");
    path_data("Identity/hddinfo.txt", path, sizeof path);
    if (am_exists(path)) key_from_hddinfo(path);
    update_state();
}

/* The install folder: the one holding this program (AM_ROOT or --root: another). */
static void find_root(void)
{
    char *sl;
    const char *e = getenv("AM_ROOT");
    ssize_t n;
    if (e && *e) { snprintf(s_root, sizeof s_root, "%s", e); return; }
    n = readlink("/proc/self/exe", s_root, sizeof s_root - 1);
    if (n <= 0) { strcpy(s_root, "."); return; }
    s_root[n] = 0;
    if ((sl = strrchr(s_root, '/')) != NULL) *sl = 0;
}

/* ---- the main screen -------------------------------------------------------------------------- */
/* One step: the guide's heading at y; returns the y its controls start at. */
static int step(const char *title, int y)
{
    skin_deco(&s_scr_main, DC_SECTION, 110, y, 850, y + 26, title, NULL);
    return y + 34;
}

static void main_command(Screen *s, int id);

static void make_ui(void)
{
    Screen *s = &s_scr_main;
    int y;
    skin_reset(s, LAYOUT_W, LAYOUT_H);
    s->command = main_command;
    skin_deco(s, DC_TAG, 96, 14, 96, 15, "insignia setup", NULL);              /* the page's big tag */
    skin_deco(s, DC_CAPTION, 520, 10, 880, 40, "AUTO MODELLISTA  \xC2\xB7  XBOX LIVE (INSIGNIA)", NULL);
    sk_text(s, LB_TEXT, "Play on Xbox Live through Insignia with your own Insignia-registered console and account. "
            "Nothing is sent anywhere until steps 1-3 are verified against your console's own BIOS.", 110, 86, 850, 138);

    y = step("1.  YOUR CONSOLE'S EEPROM  (EEPROM.BIN)", 140);
    sk_edit(s, &s_ee, 110, y, 700, y + 32, ID_EE_EDIT);
    sk_button(s, "browse", 712, y, 850, y + 32, ID_EE_BROWSE);
    s_ee_st = sk_text(s, LB_STATUS, "Needed: the EEPROM backed up from your console.", 110, y + 38, 850, y + 74);

    y = step("2.  YOUR CONSOLE'S BIOS AND MCPX BOOT ROM  (PROOF IT IS REAL HARDWARE)", y + 76);
    sk_button(s, "choose bios + mcpx rom", 110, y, 370, y + 32, ID_BIOS);
    sk_text(s, LB_TEXT, "Read only to check the EEPROM and make the game's keys; the BIOS itself is not kept.",
            386, y - 1, 850, y + 38);
    s_bios_st = sk_text(s, LB_STATUS, "Needed: your console's BIOS and MCPX boot ROM, to prove the EEPROM is a real console's.",
                        110, y + 38, 850, y + 74);

    y = step("3.  YOUR CONSOLE'S HARD-DRIVE KEY", y + 76);
    s_key.password = !s_show_key;
    sk_edit(s, &s_key, 110, y, 480, y + 32, ID_KEY_EDIT);
    s_btn_show = sk_button(s, s_show_key ? "hide" : "show", 492, y, 580, y + 32, ID_KEY_SHOW);
    sk_button(s, "from hddinfo.txt", 592, y, 780, y + 32, ID_KEY_FILE);
    s_key_st = sk_text(s, LB_STATUS, "", 110, y + 38, 850, y + 74);

    y = step("4.  YOUR XBOX LIVE ACCOUNT", y + 76);
    sk_text(s, LB_TEXT, "Recover it from Insignia (your gamertag and the 16-digit number on your insignia.live Web "
            "Dashboard), or load it from a drive dump, a raw drive image or an xemu drive (.qcow2).",
            110, y - 2, 850, y + 38);
    y += 42;
    sk_edit(s, &s_acc, 110, y, 700, y + 32, ID_ACC_EDIT);
    sk_button(s, "browse", 712, y, 850, y + 32, ID_ACC_BROWSE);
    s_acc_st = sk_text(s, LB_STATUS, "Optional: an account from a drive, or recover one from Insignia.",
                       110, y + 40, 600, y + 76);
    s_btn_recover = sk_button(s, "recover from insignia", 612, y + 40, 850, y + 72, ID_RECOVER);

    y += 84;                                                                   /* the info box and the buttons */
    s_status = sk_text(s, LB_INFO, "", 110, y, 470, y + 66);
    sk_button(s, "import install", 482, y + 16, 652, y + 50, ID_IMPORT);
    s_btn_save = sk_button(s, "save", 664, y + 16, 752, y + 50, ID_SAVE);
    sk_button(s, "close", 764, y + 16, 850, y + 50, ID_CLOSE);
    s->focus = item_index(s, &s->it[1]);                                       /* the first browse button */
}

static void main_command(Screen *s, int id)
{
    char path[PATH_MAX];
    (void)s;
    switch (id) {
    case ID_EE_BROWSE:
        if (browse("Choose your console's EEPROM (eeprom.bin)", "your console's EEPROM (eeprom.bin)", F_EEPROM, 2, 0,
                   path, sizeof path)) { edit_set(&s_ee, path); check_eeprom(path); }
        break;
    case ID_EE_EDIT:                                       /* Enter in the path box: that file */
        if (s_ee.t[0]) check_eeprom(s_ee.t);
        break;
    case ID_BIOS: {
        char mcpx[PATH_MAX];
        tell("Choose your console's BIOS image first, then its MCPX boot ROM:\n\n"
             "MCPX 1.0 for an Xbox 1.0 (kernels 3944, 4034, 4036, 4627)\n"
             "MCPX 1.1 for an Xbox 1.1-1.6 (kernels 4817 to 5838)\n\n"
             "They prove the EEPROM came from a real console and make the game's keys. "
             "The BIOS and ROM are not copied or kept.", T_INFO);
        if (s_quit) break;
        if (browse("Choose your console's BIOS image", "your console's BIOS image", F_BIOS, 2, 0, path, sizeof path) &&
            browse("Choose your console's MCPX boot ROM (512 bytes)", "your console's MCPX boot ROM", F_MCPX, 2, 0,
                   mcpx, sizeof mcpx))
            bios_step(path, mcpx);
        break;
    }
    case ID_KEY_FILE:
        if (browse("Choose hddinfo.txt", "hddinfo.txt", F_HDDINFO, 2, 0, path, sizeof path)) key_from_hddinfo(path);
        break;
    case ID_KEY_SHOW:
        s_show_key = !s_show_key;
        s_key.password = !s_show_key;
        s_btn_show->text = s_show_key ? "hide" : "show";
        break;
    case ID_ACC_BROWSE:
        if (browse("Choose a drive dump or image", "a drive dump or image (.bin, .img, .qcow2, .raw)", F_DRIVE, 2, 0,
                   path, sizeof path)) {
            edit_set(&s_acc, path);
            check_accounts(path);
        }
        break;
    case ID_ACC_EDIT:
        if (s_acc.t[0]) check_accounts(s_acc.t);
        break;
    case ID_RECOVER: recover(); break;
    case ID_IMPORT:
        if (browse("Choose the other install's data folder (the one holding Identity/ and DiskConfig.bin)",
                   "the other install's data folder (the one holding Identity/ and DiskConfig.bin)", NULL, 0, 1,
                   path, sizeof path))
            import_install(path);
        break;
    case ID_SAVE: save(); break;
    case ID_CLOSE: s_quit = 1; break;
    }
    s_dirty = 1;
}

/* setup_insignia --eeprom FILE --bios FILE --mcpx FILE [--hdd-key HEX | --hddinfo FILE]
 *                [--drive FILE] [--root DIR] [--check]   (or --from DIR [--bios FILE --mcpx FILE])
 * does what the window does, without it. --check verifies and saves nothing.
 * Exit 0 verified (and saved unless --check); 3 EEPROM; 4 BIOS/MCPX; 5 key;
 * 6 save failed; 2 usage. Never touches the network. */
static int run_args(int argc, char **argv)
{
    const char *ee = NULL, *key = NULL, *info = NULL, *drive = NULL, *bios = NULL, *mcpx = NULL, *from = NULL;
    int i, check = 0;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--check")) { check = 1; continue; }
        if (!v) return 2;
        if (!strcmp(a, "--eeprom")) ee = v;
        else if (!strcmp(a, "--hdd-key")) key = v;
        else if (!strcmp(a, "--hddinfo")) info = v;
        else if (!strcmp(a, "--drive")) drive = v;
        else if (!strcmp(a, "--bios")) bios = v;
        else if (!strcmp(a, "--mcpx")) mcpx = v;
        else if (!strcmp(a, "--root")) { /* taken before the window's state was read */ }
        else if (!strcmp(a, "--from")) from = v;
        else return 2;
        i++;
    }
    s_cli = 1;
    if (from) {   /* --from DIR: a profile another port set up (import_install) */
        import_install(from);
        if (bios && mcpx && s_ee_ok)     /* --bios/--mcpx too: this game's keys (step 2) */
            bios_step(bios, mcpx);
        fprintf(stderr, "EEPROM: %s\n", s_ee_st->t);
        fprintf(stderr, "Verify: %s\n", s_bios_st->t);
        fprintf(stderr, "Hard-drive key: %s\n", s_key_st->t);
        fprintf(stderr, "Accounts: %s\n", s_acc_st->t);
        if (!verified()) return 5;
        if (check) { fprintf(stderr, "Verified. Nothing saved (--check).\n"); return 0; }
        save();
        fprintf(stderr, "%s\n", s_status->t);
        return strncmp(s_status->t, "Saved", 5) == 0 || strncmp(s_status->t, "Identity saved", 14) == 0 ? 0 : 6;
    }
    if (!ee || !bios || !mcpx) {
        fprintf(stderr, "usage: setup_insignia --eeprom FILE --bios FILE --mcpx FILE "
                        "[--hdd-key HEX | --hddinfo FILE] [--drive FILE] [--root DIR] [--check]\n");
        return 2;
    }
    check_eeprom(ee);
    fprintf(stderr, "EEPROM: %s\n", s_ee_st->t);
    if (!s_ee_ok) return 3;
    if (key) edit_set(&s_key, key);
    else if (info) key_from_hddinfo(info);
    bios_step(bios, mcpx);
    fprintf(stderr, "BIOS: %s\n", s_bios_st->t);
    if (!s_unlocked || !s_have_titlekeys) return 4;
    update_state();
    fprintf(stderr, "Hard-drive key: %s\n", s_key_st->t);
    if (!verified()) return 5;
    if (drive) { check_accounts(drive); fprintf(stderr, "Drive: %s\n", s_acc_st->t); }
    if (check) { fprintf(stderr, "Verified. Nothing saved (--check).\n"); return 0; }
    save();
    fprintf(stderr, "%s\n", s_status->t);
    return strncmp(s_status->t, "Saved", 5) == 0 || strncmp(s_status->t, "Identity saved", 14) == 0 ? 0 : 6;
}

int main(int argc, char **argv)
{
    int i, rc = 0;
    signal(SIGPIPE, SIG_IGN);                 /* the game gone before it read the pipe: its exit code says so */
    find_root();
    for (i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--root")) snprintf(s_root, sizeof s_root, "%s", argv[i + 1]);
    make_ui();                                /* the screen exists without a window, so the checks are the same code */
    s_stack[0] = &s_scr_main;
    s_depth = 1;
    if (argc > 1) {
        s_cli = 1;                            /* (load_current says nothing in a box) */
        load_current();
        return run_args(argc, argv);
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "Setup Insignia: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    s_win = SDL_CreateWindow(APP_TITLE, LAYOUT_W, LAYOUT_H, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!s_win || !(s_ren = SDL_CreateRenderer(s_win, NULL))) {
        fprintf(stderr, "Setup Insignia: no window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    am_set_window_icon(s_win);
    SDL_SetWindowMinimumSize(s_win, 480, 400);
    SDL_SetRenderVSync(s_ren, 1);
    load_current();
    sync_text_input();
    s_blink_t = SDL_GetTicks();
    present();
    while (!s_quit) pump(250);
    if (SDL_TextInputActive(s_win)) SDL_StopTextInput(s_win);
    wipe(s_key.t, sizeof s_key.t);
    wipe(s_hd, sizeof s_hd); wipe(s_eekey, sizeof s_eekey); wipe(s_titlekeys, sizeof s_titlekeys);
    if (s_tex) SDL_DestroyTexture(s_tex);
    SDL_DestroyRenderer(s_ren);
    SDL_DestroyWindow(s_win);
    SDL_Quit();
    return rc;
}
