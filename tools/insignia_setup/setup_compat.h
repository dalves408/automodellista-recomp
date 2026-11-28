/*
 * setup_compat.h -- what Insignia Setup (adapted from Halo2-Insig) needs from
 * its old project, for Auto Modellista: where the install keeps its data and
 * game files, and a small GDI look (deep blue, chamfered panels).
 *
 * Layout, as the game reads it (src/main.c), all beside the exe:
 *   <install>\automodellista_recomp.exe, Setup Insignia.exe
 *   <install>\SaveData\             saves, Identity\, DiskConfig.bin
 *                                    ([game] saves= in automodellista.ini moves it)
 *   the game files                   [game] dir= in automodellista.ini, else
 *                                    <install>\game\, else a development
 *                                    checkout's game_files\ above build\Release
 */
#ifndef AM_SETUP_COMPAT_H
#define AM_SETUP_COMPAT_H
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int am_exists(const char *p) { return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES; }

/* The data folder's name relative to the install (or absolute, from the ini). */
static const char *h2_data_name(void)
{
    static char name[MAX_PATH];
    if (!name[0]) {
        char ini[MAX_PATH], *sl;
        strcpy_s(name, sizeof name, "SaveData");
        if (GetModuleFileNameA(NULL, ini, sizeof ini) && (sl = strrchr(ini, '\\')) != NULL) {
            strcpy_s(sl + 1, ini + sizeof ini - (sl + 1), "automodellista.ini");
            GetPrivateProfileStringA("game", "saves", "SaveData", name, sizeof name, ini);
        }
    }
    return name;
}

static void h2_data_path(const char *root, const char *rel, char *out, size_t n)
{
    const char *d = h2_data_name();
    int abs = (d[0] && d[1] == ':') || d[0] == '\\';
    if (abs) {
        if (rel && *rel) snprintf(out, n, "%s\\%s", d, rel); else snprintf(out, n, "%s", d);
    } else {
        if (rel && *rel) snprintf(out, n, "%s\\%s\\%s", root, d, rel); else snprintf(out, n, "%s\\%s", root, d);
    }
}

static void h2_bin_path(const char *root, const char *program, char *out, size_t n)
{
    snprintf(out, n, "%s\\%s", root, program);
}

/* The game's default.xbe, as the game finds its folder (src/main.c). */
static void am_xbe_path(const char *root, char *out, size_t n)
{
    char ini[MAX_PATH], dir[MAX_PATH];
    int up;
    snprintf(ini, sizeof ini, "%s\\automodellista.ini", root);
    GetPrivateProfileStringA("game", "dir", "", dir, sizeof dir, ini);
    if (dir[0]) { snprintf(out, n, "%s\\default.xbe", dir); if (am_exists(out)) return; }
    snprintf(out, n, "%s\\game\\default.xbe", root);
    if (am_exists(out)) return;
    /* A development checkout: <repo>\build\Release\ -> <repo>\game_files\ */
    strcpy_s(dir, sizeof dir, root);
    for (up = 0; up < 3; up++) {
        char *sl = strrchr(dir, '\\');
        if (!sl) break;
        *sl = 0;
        snprintf(out, n, "%s\\game_files\\default.xbe", dir);
        if (am_exists(out)) return;
    }
    snprintf(out, n, "%s\\game\\default.xbe", root);
}

#endif
