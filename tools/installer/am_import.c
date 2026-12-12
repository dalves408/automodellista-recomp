/* am_import: copies Auto Modellista's game files out of the player's own copy of the disc (after Halo 2 Recomp's
 * halo2_import, without its title update and second disc: this game has neither).
 *
 *   am_import <source> <dest_dir>                 (Setup: "PROGRESS done total" lines)
 *   am_import --prepare <source> <dest_dir>       (RecompLauncher's setup step: "progress <0..1> <text>" lines)
 *   am_import --first-run                         (the game, finding no game files: asks for the disc, in windows)
 *   am_import                                     (started on its own, as other launchers do: starts the game)
 *
 * <source> is an Xbox disc image (.iso / .xiso: a plain XISO, or a full Redump image with the game partition further
 * in) or a folder holding the disc's files (the one with default.xbe, or its parent). Every file in manifest.h is
 * written to <dest_dir> and checked against its pinned size and SHA-256 as it is copied; nothing else is. Files
 * already in <dest_dir> and right are kept (a repair reads them instead of copying them again).
 *
 * --prepare never opens a window or asks anything. The files go to a staging folder beside <dest_dir> that is swapped
 * in at the end, so a failed run never leaves a half-written game folder. A folder that already holds every file is
 * kept with no copy: a stamp (<dest_dir>\.am-prepared, written last) with every file unchanged says "Already built"
 * at once; without one, every file is read and checked.
 *
 * Exit codes: 0 ok, 2 source not found, 3 not an Xbox disc image, 4 not the supported Auto Modellista disc (USA),
 * 5 files missing or damaged, 6 cannot write. The last line printed before a failure says why, in words. */
#define COBJMACROS
#include <windows.h>
#include <bcrypt.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "manifest.h"

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")

#define SECTOR 2048ull
#define STAMP L".am-prepared"
static const unsigned long long XDVDFS_OFFSETS[] = { 0, 0x18300000ull, 0x0FD90000ull, 0x02080000ull };

typedef struct { unsigned long long sector, size; int found; } DiscFile;

static unsigned long long g_done, g_total;
static int g_have[MANIFEST_COUNT];
static DiscFile g_disc[MANIFEST_COUNT];
static WCHAR g_dest[MAX_PATH];
static HANDLE g_img = INVALID_HANDLE_VALUE;
static unsigned long long g_base;
static int g_sdk;
static const char *g_text = "Copying game files";
/* --first-run: Windows' own progress window. C's IProgressDialogVtbl leaves out IUnknown's three slots, so the
 * table is spelled out here in COM's order. */
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(void *);
    ULONG (STDMETHODCALLTYPE *Release)(void *);
    HRESULT (STDMETHODCALLTYPE *StartProgressDialog)(void *, HWND, IUnknown *, DWORD, LPCVOID);
    HRESULT (STDMETHODCALLTYPE *StopProgressDialog)(void *);
    HRESULT (STDMETHODCALLTYPE *SetTitle)(void *, PCWSTR);
    HRESULT (STDMETHODCALLTYPE *SetAnimation)(void *, HINSTANCE, UINT);
    BOOL (STDMETHODCALLTYPE *HasUserCancelled)(void *);
    HRESULT (STDMETHODCALLTYPE *SetProgress)(void *, DWORD, DWORD);
    HRESULT (STDMETHODCALLTYPE *SetProgress64)(void *, ULONGLONG, ULONGLONG);
    HRESULT (STDMETHODCALLTYPE *SetLine)(void *, DWORD, PCWSTR, BOOL, LPCVOID);
} ProgressVtbl;
typedef struct { const ProgressVtbl *lpVtbl; } Progress;
static Progress *g_dlg;
static char g_why[512];             /* the last failure, in words (--first-run shows it) */

static void progress(void)
{
    if (g_dlg) {
        WCHAR line[160];
        MultiByteToWideChar(CP_UTF8, 0, g_text, -1, line, 160);
        g_dlg->lpVtbl->SetLine(g_dlg, 1, line, FALSE, NULL);
        g_dlg->lpVtbl->SetProgress64(g_dlg, g_done, g_total ? g_total : 1);
    }
    if (g_sdk)
        printf("progress %.4f %s\n", 0.05 + 0.9 * (double)g_done / (double)(g_total ? g_total : 1), g_text);
    else
        printf("PROGRESS %llu %llu\n", g_done, g_total);
    fflush(stdout);
}

static int manifest_find(const char *rel)
{
    int i;
    for (i = 0; i < MANIFEST_COUNT; i++)
        if (_stricmp(MANIFEST[i].path, rel) == 0) return i;
    return -1;
}

static int manifest_xbe(void) { return manifest_find("default.xbe"); }

static void rel_w(const char *rel, WCHAR *out)
{
    WCHAR *p;
    MultiByteToWideChar(CP_UTF8, 0, rel, -1, out, MAX_PATH);
    for (p = out; *p; p++) if (*p == L'/') *p = L'\\';
}

static void entry_path(const WCHAR *dir, int i, WCHAR *out)
{
    WCHAR rel[MAX_PATH];
    rel_w(MANIFEST[i].path, rel);
    swprintf_s(out, MAX_PATH, L"%s\\%s", dir, rel);
}

static int make_dirs_for(const WCHAR *file)
{
    WCHAR dir[MAX_PATH], *sl;
    wcscpy_s(dir, MAX_PATH, file);
    if (!(sl = wcsrchr(dir, L'\\'))) return 1;
    *sl = 0;
    return SHCreateDirectoryExW(NULL, dir, NULL) == ERROR_SUCCESS || GetFileAttributesW(dir) != INVALID_FILE_ATTRIBUTES;
}

/* ---- SHA-256 while copying -------------------------------------------------------------------------------------- */
typedef struct { BCRYPT_ALG_HANDLE alg; BCRYPT_HASH_HANDLE h; } Sha;
static int sha_begin(Sha *s)
{
    if (BCryptOpenAlgorithmProvider(&s->alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)) return 0;
    if (BCryptCreateHash(s->alg, &s->h, NULL, 0, NULL, 0, 0)) { BCryptCloseAlgorithmProvider(s->alg, 0); return 0; }
    return 1;
}
static void sha_end(Sha *s, unsigned char out[32])
{
    BCryptFinishHash(s->h, out, 32, 0);
    BCryptDestroyHash(s->h);
    BCryptCloseAlgorithmProvider(s->alg, 0);
}

/* The disc's three XBEs as manifest.h has them carry extract-xiso's "media patch": one byte, a jge (0x7D) after a
 * media check turned into a jmp (0xEB). The manifest was made from such a copy, and the game was recompiled and
 * tested from it, so a clean dump of the disc (Redump d5b510ed, default.xbe SHA-1 4094e271...) gets that byte set
 * as it is copied, only where the 8 bytes around it are the disc's: the files end up the same as the manifest's,
 * and an image that already has the patch is left as it is (issue 12). */
static const struct { const char *path; unsigned long long at; } k_media[] = {
    { "default.xbe", 0x16B91A }, { "update.xbe", 0x8E8C }, { "dashupdate.xbe", 0xC64E },
};
static const unsigned char k_media_clean[8] = { 0xE8, 0xCA, 0xFD, 0xFF, 0xFF, 0x85, 0xC0, 0x7D };
static int g_media_fixed;           /* the last copy_checked set the media patch's byte */

static void media_patch(int i, unsigned long long pos, unsigned char *buf, DWORD n)
{
    int k;
    for (k = 0; k < (int)(sizeof k_media / sizeof k_media[0]); k++) {
        unsigned long long at = k_media[k].at;
        if (_stricmp(MANIFEST[i].path, k_media[k].path) || at < pos || at + 8 > pos + n) continue;
        if (!memcmp(buf + (at - pos), k_media_clean, 8)) { buf[at - pos + 7] = 0xEB; g_media_fixed = 1; }
    }
}

/* len bytes from `in` (positioned) to entry i in g_dest, or only hashed (write 0). 1 ok and the hash matches, 0 the
 * hash or size is wrong, -1 cannot write. A clean XBE gets the media patch's byte (above). */
static int copy_checked(HANDLE in, unsigned long long len, int i, int write, int count)
{
    static unsigned char buf[1 << 20];
    unsigned char got[32];
    WCHAR dst[MAX_PATH];
    HANDLE out = INVALID_HANDLE_VALUE;
    unsigned long long left = len;
    DWORD n, w;
    Sha s;
    g_media_fixed = 0;
    if (!sha_begin(&s)) return -1;
    if (write) {
        entry_path(g_dest, i, dst);
        if (!make_dirs_for(dst)) { sha_end(&s, got); return -1; }
        out = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (out == INVALID_HANDLE_VALUE) { sha_end(&s, got); return -1; }
    }
    while (left) {
        DWORD want = left > sizeof buf ? (DWORD)sizeof buf : (DWORD)left;
        if (!ReadFile(in, buf, want, &n, NULL) || n == 0) break;
        media_patch(i, len - left, buf, n);
        BCryptHashData(s.h, buf, n, 0);
        if (out != INVALID_HANDLE_VALUE && (!WriteFile(out, buf, n, &w, NULL) || w != n)) {
            CloseHandle(out); DeleteFileW(dst); sha_end(&s, got); return -1;
        }
        left -= n;
        if (count) { g_done += n; if ((g_done >> 20) != ((g_done - n) >> 20)) progress(); }
    }
    sha_end(&s, got);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (left || memcmp(got, MANIFEST[i].sha256, 32)) { if (write) DeleteFileW(dst); return 0; }
    return 1;
}

/* Why the disc's default.xbe is not the supported one, for the error line (Setup and RecompLauncher show it): its
 * size and SHA-1 beside the retail disc's, so a report says what the player has. */
#define RETAIL_DISC "Auto Modellista (USA, Japan), Redump CRC d5b510ed"
#define RETAIL_XBE_SHA1 "4094e271290350248b06af87826896ffa84f2554"   /* as on the disc; with extract-xiso's media patch c462d414... */
static char g_xbe_why[512];

static void xbe_differs(HANDLE in, unsigned long long size)
{
    static unsigned char buf[1 << 16];
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE h;
    unsigned char d[20];
    char hex[41] = "unknown";
    unsigned long long left = size;
    DWORD n;
    int k;
    if (!BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, NULL, 0)) {
        if (!BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0)) {
            while (left && ReadFile(in, buf, left > sizeof buf ? (DWORD)sizeof buf : (DWORD)left, &n, NULL) && n) {
                BCryptHashData(h, buf, n, 0);
                left -= n;
            }
            BCryptFinishHash(h, d, 20, 0);
            BCryptDestroyHash(h);
            if (!left) for (k = 0; k < 20; k++) sprintf_s(hex + 2 * k, 3, "%02x", d[k]);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    sprintf_s(g_xbe_why, sizeof g_xbe_why,
              "This disc's default.xbe is not the retail one: it is %llu bytes, SHA-1 %s (the supported disc, "
              RETAIL_DISC ", has %llu bytes, SHA-1 " RETAIL_XBE_SHA1 "; extract-xiso's media patch is fine). "
              "A copy with any other patch, or with a title update, will not install: use a clean dump of the disc.",
              size, hex, MANIFEST[manifest_xbe()].size);
}

static void xbe_missing(void)
{
    sprintf_s(g_xbe_why, sizeof g_xbe_why,
              "No default.xbe was found: this is not the Auto Modellista game disc (the supported one is "
              RETAIL_DISC ").");
}

/* strict: the file must be right as it is (a game folder kept without copying); else a clean XBE is right too (a
 * source folder: it gets the media patch as it is copied). */
static int file_ok(const WCHAR *path, int i, int count, int strict)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    LARGE_INTEGER sz;
    int ok = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (GetFileSizeEx(f, &sz) && (unsigned long long)sz.QuadPart == MANIFEST[i].size)
        ok = copy_checked(f, MANIFEST[i].size, i, 0, count) == 1 && !(strict && g_media_fixed);
    CloseHandle(f);
    return ok;
}

/* Files already in `dir` and right: kept, not copied again (a repair, or a staging run beside an old folder). */
static void reuse_existing(const WCHAR *dir)
{
    int i;
    WCHAR p[MAX_PATH], q[MAX_PATH];
    for (i = 0; i < MANIFEST_COUNT; i++) {
        entry_path(dir, i, p);
        if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES || !file_ok(p, i, 1, 1)) continue;
        if (_wcsicmp(dir, g_dest)) {                 /* from the old folder into the staging one */
            entry_path(g_dest, i, q);
            if (!make_dirs_for(q) || !CopyFileW(p, q, FALSE)) continue;
        }
        g_have[i] = 1;
    }
}

/* ---- disc image (XDVDFS) ----------------------------------------------------------------------------------------- */
static int img_read(unsigned long long off, void *buf, DWORD n)
{
    LARGE_INTEGER p;
    DWORD got;
    p.QuadPart = (LONGLONG)off;
    return SetFilePointerEx(g_img, p, NULL, FILE_BEGIN) && ReadFile(g_img, buf, n, &got, NULL) && got == n;
}

static int walk(unsigned long long dir_sector, unsigned dir_size, const char *prefix, int depth)
{
    unsigned char *d;
    unsigned stack[1024], sp = 1;
    if (!dir_size || depth > 16) return 1;
    if (!(d = (unsigned char *)malloc(dir_size)) || !img_read(g_base + dir_sector * SECTOR, d, dir_size)) {
        free(d);
        return 0;
    }
    stack[0] = 0;
    while (sp) {
        unsigned pos = stack[--sp], left, right, sector, size, nl;
        unsigned char *e = d + pos;
        char name[256], rel[600];
        if (pos + 14 > dir_size) continue;
        left = e[0] | (e[1] << 8);
        right = e[2] | (e[3] << 8);
        if (left == 0xFFFF) continue;
        if (left && sp < 1024) stack[sp++] = left * 4;
        if (right && sp < 1024) stack[sp++] = right * 4;
        sector = e[4] | (e[5] << 8) | (e[6] << 16) | ((unsigned)e[7] << 24);
        size = e[8] | (e[9] << 8) | (e[10] << 16) | ((unsigned)e[11] << 24);
        nl = e[13];
        if (pos + 14 + nl > dir_size) continue;
        memcpy(name, e + 14, nl);
        name[nl] = 0;
        snprintf(rel, sizeof rel, "%s%s", prefix, name);
        if (e[12] & 0x10) {
            char sub[600];
            snprintf(sub, sizeof sub, "%s/", rel);
            if (!walk(sector, size, sub, depth + 1)) { free(d); return 0; }
        } else {
            int mi = manifest_find(rel);
            if (mi >= 0) { g_disc[mi].sector = sector; g_disc[mi].size = size; g_disc[mi].found = 1; }
        }
    }
    free(d);
    return 1;
}

static int find_xdvdfs(unsigned long long *root_sector, unsigned *root_size)
{
    unsigned char v[28];
    size_t i;
    for (i = 0; i < sizeof XDVDFS_OFFSETS / sizeof *XDVDFS_OFFSETS; i++)
        if (img_read(XDVDFS_OFFSETS[i] + 32 * SECTOR, v, 28) && memcmp(v, "MICROSOFT*XBOX*MEDIA", 20) == 0) {
            g_base = XDVDFS_OFFSETS[i];
            *root_sector = v[20] | (v[21] << 8) | (v[22] << 16) | ((unsigned)v[23] << 24);
            *root_size = v[24] | (v[25] << 8) | (v[26] << 16) | ((unsigned)v[27] << 24);
            return 1;
        }
    return 0;
}

static int seek_disc(int i)
{
    LARGE_INTEGER p;
    p.QuadPart = (LONGLONG)(g_base + g_disc[i].sector * SECTOR);
    return SetFilePointerEx(g_img, p, NULL, FILE_BEGIN);
}

static int import_image(const WCHAR *source)
{
    unsigned long long rs;
    unsigned rsz;
    int i, missing = 0, x = manifest_xbe();
    g_img = CreateFileW(source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (g_img == INVALID_HANDLE_VALUE) { printf("ERROR The disc image could not be opened.\n"); return 2; }
    if (!find_xdvdfs(&rs, &rsz)) { printf("ERROR This is not an Xbox disc image.\n"); return 3; }
    if (!walk(rs, rsz, "", 0)) { printf("ERROR The disc image is damaged or incomplete.\n"); return 5; }
    if (x < 0 || !g_disc[x].found) {
        xbe_missing();
        printf("ERROR %s\n", g_xbe_why);
        return 4;
    }
    if (g_disc[x].size != MANIFEST[x].size || !seek_disc(x) || copy_checked(g_img, MANIFEST[x].size, x, 0, 0) != 1) {
        seek_disc(x);
        xbe_differs(g_img, g_disc[x].size);
        printf("ERROR %s\n", g_xbe_why);
        return 4;
    }
    for (i = 0; i < MANIFEST_COUNT; i++) {
        int r;
        if (g_have[i]) continue;
        if (!g_disc[i].found || g_disc[i].size != MANIFEST[i].size) {
            if (missing++ < 5) printf("MISSING %s\n", MANIFEST[i].path);
            continue;
        }
        seek_disc(i);
        r = copy_checked(g_img, MANIFEST[i].size, i, 1, 1);
        if (r < 0) { printf("ERROR Could not write to the install folder.\n"); return 6; }
        if (!r) { if (missing++ < 5) printf("DAMAGED %s\n", MANIFEST[i].path); continue; }
        g_have[i] = 1;
    }
    CloseHandle(g_img);
    g_img = INVALID_HANDLE_VALUE;
    if (missing) { printf("ERROR %d game files are missing or damaged (a bad or incomplete dump).\n", missing); return 5; }
    return 0;
}

/* ---- folders ------------------------------------------------------------------------------------------------------ */
static int find_root(const WCHAR *dir, WCHAR *root)
{
    WCHAR pat[MAX_PATH], t[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    swprintf_s(t, MAX_PATH, L"%s\\default.xbe", dir);
    if (GetFileAttributesW(t) != INVALID_FILE_ATTRIBUTES) { wcscpy_s(root, MAX_PATH, dir); return 1; }
    swprintf_s(pat, MAX_PATH, L"%s\\*", dir);
    if ((h = FindFirstFileW(pat, &fd)) == INVALID_HANDLE_VALUE) return 0;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') {
            swprintf_s(t, MAX_PATH, L"%s\\%s\\default.xbe", dir, fd.cFileName);
            if (GetFileAttributesW(t) != INVALID_FILE_ATTRIBUTES) {
                swprintf_s(root, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
                FindClose(h);
                return 1;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return 0;
}

static int import_folder(const WCHAR *source)
{
    WCHAR root[MAX_PATH], t[MAX_PATH];
    int i, missing = 0, x = manifest_xbe();
    if (!find_root(source, root)) { xbe_missing(); printf("ERROR %s\n", g_xbe_why); return 4; }
    entry_path(root, x, t);
    if (!file_ok(t, x, 0, 0)) {
        HANDLE f = CreateFileW(t, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        LARGE_INTEGER sz;
        if (f != INVALID_HANDLE_VALUE && GetFileSizeEx(f, &sz)) xbe_differs(f, (unsigned long long)sz.QuadPart);
        else xbe_missing();
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        printf("ERROR %s\n", g_xbe_why);
        return 4;
    }
    for (i = 0; i < MANIFEST_COUNT; i++) {
        HANDLE in;
        LARGE_INTEGER sz;
        int r = 0;
        if (g_have[i]) continue;
        entry_path(root, i, t);
        in = CreateFileW(t, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (in != INVALID_HANDLE_VALUE) {
            if (GetFileSizeEx(in, &sz) && (unsigned long long)sz.QuadPart == MANIFEST[i].size)
                r = copy_checked(in, MANIFEST[i].size, i, 1, 1);
            CloseHandle(in);
        }
        if (r < 0) { printf("ERROR Could not write to the install folder.\n"); return 6; }
        if (r) { g_have[i] = 1; continue; }
        if (missing++ < 5) printf("MISSING %s\n", MANIFEST[i].path);
    }
    if (missing) { printf("ERROR %d game files are missing or damaged (a bad or incomplete dump).\n", missing); return 5; }
    return 0;
}

static int run_import(const WCHAR *source, const WCHAR *dest, const WCHAR *reuse)
{
    DWORD a;
    int i;
    GetFullPathNameW(dest, MAX_PATH, g_dest, NULL);
    if (SHCreateDirectoryExW(NULL, g_dest, NULL) != ERROR_SUCCESS && GetFileAttributesW(g_dest) == INVALID_FILE_ATTRIBUTES) {
        printf("ERROR Could not create the game folder.\n");
        return 6;
    }
    g_done = 0;
    g_total = 0;
    for (i = 0; i < MANIFEST_COUNT; i++) g_total += MANIFEST[i].size;
    progress();
    if (reuse) reuse_existing(reuse);
    a = GetFileAttributesW(source);
    if (a == INVALID_FILE_ATTRIBUTES) { printf("ERROR The disc image or folder was not found.\n"); return 2; }
    i = (a & FILE_ATTRIBUTE_DIRECTORY) ? import_folder(source) : import_image(source);
    if (!i) { g_done = g_total; progress(); }
    return i;
}

/* ---- the stamp: a complete folder ---------------------------------------------------------------------------------
 * "AMPREP1 <manifest id>", then each file's size and last-write time once the folder was complete. A later check is
 * one lookup per file; a file missing, of another size or written since fails it, and every file is read again. */
static void manifest_id(char out[65])
{
    unsigned char h[32];
    Sha s;
    int i;
    out[0] = 0;
    if (!sha_begin(&s)) return;
    for (i = 0; i < MANIFEST_COUNT; i++) {
        BCryptHashData(s.h, (PUCHAR)MANIFEST[i].path, (ULONG)strlen(MANIFEST[i].path) + 1, 0);
        BCryptHashData(s.h, (PUCHAR)&MANIFEST[i].size, sizeof MANIFEST[i].size, 0);
        BCryptHashData(s.h, (PUCHAR)MANIFEST[i].sha256, 32, 0);
    }
    sha_end(&s, h);
    for (i = 0; i < 32; i++) sprintf_s(out + i * 2, 3, "%02x", h[i]);
}

static int file_stat(const WCHAR *path, unsigned long long *size, unsigned long long *mtime)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    *size = ((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    *mtime = ((unsigned long long)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    return 1;
}

static int stamp_matches(const WCHAR *dir, const char *id)
{
    WCHAR path[MAX_PATH];
    char line[160];
    FILE *f;
    int i, ok = 1;
    swprintf_s(path, MAX_PATH, L"%s\\%s", dir, STAMP);
    if (_wfopen_s(&f, path, L"rb") || !f) return 0;
    if (!fgets(line, sizeof line, f) || strncmp(line, "AMPREP1 ", 8) || strncmp(line + 8, id, 64)) ok = 0;
    for (i = 0; ok && i < MANIFEST_COUNT; i++) {
        unsigned long long ws, wt, sz, t;
        entry_path(dir, i, path);
        if (!fgets(line, sizeof line, f) || sscanf_s(line, "%llu %llu", &ws, &wt) != 2 ||
            !file_stat(path, &sz, &t) || sz != ws || sz != MANIFEST[i].size || t != wt)
            ok = 0;
    }
    fclose(f);
    return ok;
}

static void stamp_write(const WCHAR *dir, const char *id)
{
    WCHAR path[MAX_PATH], tmp[MAX_PATH];
    FILE *f;
    int i, ok = 1;
    swprintf_s(path, MAX_PATH, L"%s\\%s", dir, STAMP);
    swprintf_s(tmp, MAX_PATH, L"%s.tmp", path);
    if (_wfopen_s(&f, tmp, L"wb") || !f) return;
    fprintf(f, "AMPREP1 %.64s\n", id);
    for (i = 0; i < MANIFEST_COUNT; i++) {
        unsigned long long size, t;
        WCHAR file[MAX_PATH];
        entry_path(dir, i, file);
        if (!file_stat(file, &size, &t)) { ok = 0; break; }
        fprintf(f, "%llu %llu\n", size, t);
    }
    if (fclose(f)) ok = 0;
    if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp);
}

static void remove_tree(const WCHAR *dir)
{
    WCHAR from[MAX_PATH + 2];
    SHFILEOPSTRUCTW op;
    if (GetFileAttributesW(dir) == INVALID_FILE_ATTRIBUTES) return;
    memset(from, 0, sizeof from);
    wcscpy_s(from, MAX_PATH, dir);
    memset(&op, 0, sizeof op);
    op.wFunc = FO_DELETE;
    op.pFrom = from;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    SHFileOperationW(&op);
}

/* ---- RecompLauncher's setup step --------------------------------------------------------------------------------- */
static int sdk_prepare(const WCHAR *source, const WCHAR *destination)
{
    WCHAR dest[MAX_PATH], stage[MAX_PATH], backup[MAX_PATH], parent[MAX_PATH], *sl;
    DWORD n = GetFullPathNameW(destination, MAX_PATH, dest, NULL), attr;
    char id[65];
    int r, had_old = 0, i;

    g_sdk = 1;
    while (n > 3 && (dest[n - 1] == L'\\' || dest[n - 1] == L'/')) dest[--n] = 0;
    if (!n || n >= MAX_PATH - 64) { printf("The game folder's path is too long. Use a shorter library folder.\n"); return 6; }
    swprintf_s(stage, MAX_PATH, L"%s.stage-%lu", dest, (unsigned long)GetCurrentProcessId());
    swprintf_s(backup, MAX_PATH, L"%s.old-%lu", dest, (unsigned long)GetCurrentProcessId());
    wcscpy_s(parent, MAX_PATH, dest);
    if ((sl = wcsrchr(parent, L'\\')) != NULL) { *sl = 0; SHCreateDirectoryExW(NULL, parent, NULL); }
    attr = GetFileAttributesW(dest);
    manifest_id(id);
    if (id[0] && attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        int all = 1;
        if (stamp_matches(dest, id)) { printf("progress 1 Already built\n"); fflush(stdout); return 0; }
        g_text = "Checking the game files you already have";
        g_done = 0;
        g_total = MANIFEST_BYTES;
        for (i = 0; i < MANIFEST_COUNT && all; i++) {
            WCHAR p[MAX_PATH];
            entry_path(dest, i, p);
            all = file_ok(p, i, 1, 1);
        }
        g_text = "Copying game files";
        if (all) {
            stamp_write(dest, id);
            printf("progress 1 Game files are ready (already in place)\n");
            fflush(stdout);
            return 0;
        }
    }
    puts("progress 0.02 Checking your Auto Modellista disc");
    fflush(stdout);
    remove_tree(stage);
    memset(g_have, 0, sizeof g_have);
    r = run_import(source, stage, attr != INVALID_FILE_ATTRIBUTES ? dest : NULL);
    if (r) {
        remove_tree(stage);
        switch (r) {   /* the reason, last, in words a player can act on */
        case 2: strcpy_s(g_why, sizeof g_why, "Your disc image or folder could not be found. Pick it again."); break;
        case 3: strcpy_s(g_why, sizeof g_why, "That file is not an Xbox disc image. Pick your Auto Modellista disc image (.iso)."); break;
        case 4: strcpy_s(g_why, sizeof g_why, g_xbe_why[0] ? g_xbe_why : "That is not the supported Auto Modellista disc: "
                                                 "this recomp needs the retail " RETAIL_DISC " disc."); break;
        case 5: strcpy_s(g_why, sizeof g_why, "Your disc image is damaged or incomplete. Dump the disc again."); break;
        default: strcpy_s(g_why, sizeof g_why, "The game files could not be written. Check the drive has 2 GB free."); break;
        }
        puts(g_why);
        return r;
    }
    if (attr != INVALID_FILE_ATTRIBUTES) {
        if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            puts("The game folder is not a plain folder."); remove_tree(stage); return 6;
        }
        if (!MoveFileW(dest, backup)) { puts("Could not replace the old game files: close the game first."); remove_tree(stage); return 6; }
        had_old = 1;
    }
    if (!MoveFileW(stage, dest)) {
        puts("Could not put the game files in place.");
        if (had_old) MoveFileW(backup, dest);
        remove_tree(stage);
        return 6;
    }
    if (had_old) remove_tree(backup);
    if (id[0]) stamp_write(dest, id);
    puts("progress 1 Game files are ready");
    fflush(stdout);
    return 0;
}

/* ---- without a launcher's setup step ---------------------------------------------------------------------------
 * Launchers that unpack the portable ZIP and start a program from it (Decomp Buddy, say) skip RecompLauncher's
 * prepare step. The game, finding no game files, runs "am_import --first-run": it asks for the disc and prepares the
 * "game" folder beside the exe, as --prepare would. A launcher that starts am_import itself gets the game. */
static void exe_dir(WCHAR *out)
{
    WCHAR *sl;
    GetModuleFileNameW(NULL, out, MAX_PATH);
    if ((sl = wcsrchr(out, L'\\')) != NULL) *sl = 0;
}

static int pick_image(WCHAR *out)
{
    OPENFILENAMEW o;
    out[0] = 0;
    memset(&o, 0, sizeof o);
    o.lStructSize = sizeof o;
    o.lpstrFilter = L"Xbox disc image (*.iso, *.xiso)\0*.iso;*.xiso\0All files\0*.*\0";
    o.lpstrFile = out;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = L"Your Auto Modellista disc image";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    return GetOpenFileNameW(&o) != 0;
}

static int pick_folder(WCHAR *out)
{
    BROWSEINFOW b;
    PIDLIST_ABSOLUTE id;
    int ok;
    memset(&b, 0, sizeof b);
    b.lpszTitle = L"The folder with your Auto Modellista disc's files (the one that holds default.xbe).";
    b.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    if ((id = SHBrowseForFolderW(&b)) == NULL) return 0;
    ok = SHGetPathFromIDListW(id, out);
    CoTaskMemFree(id);
    return ok;
}

static int first_run(void)
{
    WCHAR dir[MAX_PATH], dest[MAX_PATH], source[MAX_PATH], msg[1024];
    int r;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    exe_dir(dir);
    swprintf_s(dest, MAX_PATH, L"%s\\game", dir);
    for (;;) {
        int b = MessageBoxW(NULL,
            L"Auto Modellista Recomp runs from your own copy of the game: the retail Auto Modellista (USA, Japan) "
            L"Xbox disc. Its files are copied into the \"game\" folder beside the program, each checked against "
            L"the retail disc (about 2 GB).\n\n"
            L"Yes: pick your disc image (.iso, .xiso).\n"
            L"No: pick a folder with the disc's files.",
            L"Auto Modellista Recomp: your game disc", MB_YESNOCANCEL | MB_ICONINFORMATION | MB_SETFOREGROUND);
        if (b == IDCANCEL) return 1;
        if (!(b == IDYES ? pick_image(source) : pick_folder(source))) continue;
        g_why[0] = 0;
        g_xbe_why[0] = 0;
        if (SUCCEEDED(CoCreateInstance(&CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IProgressDialog,
                                       (void **)&g_dlg))) {
            g_dlg->lpVtbl->SetTitle(g_dlg, L"Auto Modellista Recomp");
            g_dlg->lpVtbl->StartProgressDialog(g_dlg, NULL, NULL, PROGDLG_NOCANCEL | PROGDLG_AUTOTIME, NULL);
            g_dlg->lpVtbl->SetLine(g_dlg, 1, L"Checking your Auto Modellista disc", FALSE, NULL);
        }
        r = sdk_prepare(source, dest);
        if (g_dlg) {
            g_dlg->lpVtbl->StopProgressDialog(g_dlg);
            g_dlg->lpVtbl->Release(g_dlg);
            g_dlg = NULL;
        }
        if (!r) return 0;
        swprintf_s(msg, 1024, L"The game files could not be prepared:\n\n%hs\n\nPick your disc again?",
                   g_why[0] ? g_why : "an unknown error.");
        if (MessageBoxW(NULL, msg, L"Auto Modellista Recomp", MB_RETRYCANCEL | MB_ICONWARNING | MB_SETFOREGROUND) != IDRETRY)
            return r;
    }
}

/* Started on its own: the game, waited for, its exit code passed on (a launcher times play by this process). */
static int start_game(void)
{
    WCHAR dir[MAX_PATH], exe[MAX_PATH], cmd[MAX_PATH + 2];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD code = 1, list[2];
    if (GetConsoleProcessList(list, 2) == 1) ShowWindow(GetConsoleWindow(), SW_HIDE);   /* a console of our own */
    exe_dir(dir);
    swprintf_s(exe, MAX_PATH, L"%s\\automodellista_recomp.exe", dir);
    swprintf_s(cmd, MAX_PATH + 2, L"\"%s\"", exe);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        MessageBoxW(NULL, L"automodellista_recomp.exe was not found beside am_import.exe.", L"Auto Modellista Recomp",
                    MB_ICONERROR);
        return 2;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc == 4 && !wcscmp(argv[1], L"--prepare")) return sdk_prepare(argv[2], argv[3]);
    if (argc == 2 && !wcscmp(argv[1], L"--first-run")) return first_run();
    if (argc == 1) return start_game();
    if (argc == 3) {
        int r;
        WCHAR dest[MAX_PATH];
        GetFullPathNameW(argv[2], MAX_PATH, dest, NULL);
        r = run_import(argv[1], dest, dest);
        if (!r) { char id[65]; manifest_id(id); if (id[0]) stamp_write(g_dest, id); }
        return r;
    }
    printf("usage: am_import <disc image or folder> <game folder>\n"
           "       am_import --prepare <disc image or folder> <game folder>   (RecompLauncher)\n");
    return 2;
}
