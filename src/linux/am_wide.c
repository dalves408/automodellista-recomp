/*
 * am_wide.c -- see src/linux/include/am_wide.h.
 */
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "am_wide.h"

#undef MultiByteToWideChar
#undef FindClose
#undef WideCharToMultiByte

int am_wWideCharToMultiByte(UINT cp, DWORD flags, const wchar_t *s, int n, char *out, int cap,
                            const char *def, BOOL *used)
{
    int i, k = 0;
    (void)cp; (void)flags; (void)def;
    if (used) *used = FALSE;
    if (n < 0) n = (int)wcslen(s) + 1;
    for (i = 0; i < n; i++) {
        unsigned c = (unsigned)s[i];
        char b[4];
        int m, j;
        if (c < 0x80) { b[0] = (char)c; m = 1; }
        else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); m = 2; }
        else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | ((c >> 6) & 63)); b[2] = (char)(0x80 | (c & 63)); m = 3; }
        else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | ((c >> 12) & 63)); b[2] = (char)(0x80 | ((c >> 6) & 63)); b[3] = (char)(0x80 | (c & 63)); m = 4; }
        if (cap > 0) {
            if (k + m > cap) return 0;
            for (j = 0; j < m; j++) out[k + j] = b[j];
        }
        k += m;
    }
    return k;
}

int am_wMultiByteToWideChar(UINT cp, DWORD flags, const char *s, int n, wchar_t *out, int cap)
{
    int i = 0, k = 0;
    (void)cp; (void)flags;
    if (n < 0) n = (int)strlen(s) + 1;
    while (i < n) {
        unsigned c = (unsigned char)s[i];
        unsigned v = c;
        int m = 1;
        if (c >= 0xF0 && i + 3 < n + 1) { v = (c & 7) << 18 | (s[i + 1] & 63) << 12 | (s[i + 2] & 63) << 6 | (s[i + 3] & 63); m = 4; }
        else if (c >= 0xE0 && i + 2 < n + 1) { v = (c & 15) << 12 | (s[i + 1] & 63) << 6 | (s[i + 2] & 63); m = 3; }
        else if (c >= 0xC0 && i + 1 < n) { v = (c & 31) << 6 | (s[i + 1] & 63); m = 2; }
        if (cap > 0) {
            if (k >= cap) return 0;
            out[k] = (wchar_t)v;
        }
        k++; i += m;
    }
    return k;
}

/* A wide path as the UTF-8 one the file system has ('\\' to '/'). */
static void to_path(const wchar_t *w, char *out, size_t n)
{
    char *p;
    if (am_wWideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL) <= 0) out[0] = 0;
    for (p = out; *p; p++) if (*p == '\\') *p = '/';
}

static void to_wide(const char *s, wchar_t *out, size_t n)
{
    if (am_wMultiByteToWideChar(CP_UTF8, 0, s, -1, out, (int)n) <= 0) out[0] = 0;
}

HANDLE am_wCreateFile(const wchar_t *name, DWORD access, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE t)
{
    char p[4096];
    to_path(name, p, sizeof p);
    return CreateFileA(p, access, share, (LPSECURITY_ATTRIBUTES)sa, disp, flags, t);
}

static void fill_times(const char *path, AM_FIND_DATAW *fd)
{
    struct stat st;
    if (!stat(path, &st)) {
        uint64_t t = ((uint64_t)st.st_mtim.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)st.st_mtim.tv_nsec / 100;
        fd->ftLastWriteTime.dwLowDateTime = (DWORD)t;
        fd->ftLastWriteTime.dwHighDateTime = (DWORD)(t >> 32);
        fd->ftCreationTime = fd->ftLastAccessTime = fd->ftLastWriteTime;
        fd->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
        fd->nFileSizeLow = (DWORD)st.st_size;
        fd->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : 0x80;
    }
}

/* FindFirstFileA's listing, with each entry's times (the music cache's key has them). */
typedef struct { HANDLE h; char dir[4096]; } WFind;

static void from_a(WFind *w, const WIN32_FIND_DATAA *a, AM_FIND_DATAW *fd)
{
    char p[4400];
    memset(fd, 0, sizeof *fd);
    to_wide(a->cFileName, fd->cFileName, MAX_PATH);
    fd->dwFileAttributes = a->dwFileAttributes;
    fd->nFileSizeHigh = a->nFileSizeHigh; fd->nFileSizeLow = a->nFileSizeLow;
    snprintf(p, sizeof p, "%s/%s", w->dir, a->cFileName);
    fill_times(p, fd);
}

HANDLE am_wFindFirstFile(const wchar_t *pattern, AM_FIND_DATAW *fd)
{
    char p[4096], *sl;
    WIN32_FIND_DATAA a;
    WFind *w;
    HANDLE h;
    to_path(pattern, p, sizeof p);
    if ((h = FindFirstFileA(p, &a)) == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    w = (WFind *)calloc(1, sizeof *w);
    w->h = h;
    snprintf(w->dir, sizeof w->dir, "%s", p);
    if ((sl = strrchr(w->dir, '/')) != NULL) *sl = 0; else strcpy(w->dir, ".");
    from_a(w, &a, fd);
    return (HANDLE)w;
}

BOOL am_wFindNextFile(HANDLE h, AM_FIND_DATAW *fd)
{
    WFind *w = (WFind *)h;
    WIN32_FIND_DATAA a;
    if (!FindNextFileA(w->h, &a)) return FALSE;
    from_a(w, &a, fd);
    return TRUE;
}

/* am_music.c closes its listing with FindClose: the shim's takes WFind too. */
BOOL am_wFindClose(HANDLE h)
{
    WFind *w = (WFind *)h;
    BOOL r = FindClose(w->h);
    free(w);
    return r;
}

BOOL am_wGetFileAttributesEx(const wchar_t *path, int level, AM_FILE_ATTRIBUTE_DATA *fa)
{
    char p[4096];
    AM_FIND_DATAW fd;
    struct stat st;
    (void)level;
    to_path(path, p, sizeof p);
    if (stat(p, &st)) return FALSE;
    memset(&fd, 0, sizeof fd);
    fill_times(p, &fd);
    fa->dwFileAttributes = fd.dwFileAttributes;
    fa->ftCreationTime = fd.ftCreationTime; fa->ftLastAccessTime = fd.ftLastAccessTime;
    fa->ftLastWriteTime = fd.ftLastWriteTime;
    fa->nFileSizeHigh = fd.nFileSizeHigh; fa->nFileSizeLow = fd.nFileSizeLow;
    return TRUE;
}

DWORD am_wGetPrivateProfileString(const wchar_t *sec, const wchar_t *key, const wchar_t *def, wchar_t *out,
                                  DWORD n, const wchar_t *file)
{
    char s[512], k[512], d[1024], f[4096], *o = (char *)malloc((size_t)n * 4 + 4);
    DWORD r;
    if (!o) return 0;
    am_wWideCharToMultiByte(CP_UTF8, 0, sec, -1, s, sizeof s, NULL, NULL);
    am_wWideCharToMultiByte(CP_UTF8, 0, key, -1, k, sizeof k, NULL, NULL);
    am_wWideCharToMultiByte(CP_UTF8, 0, def ? def : L"", -1, d, sizeof d, NULL, NULL);
    to_path(file, f, sizeof f);
    r = GetPrivateProfileStringA(s, k, d, o, n * 4, f);
    to_wide(o, out, n);
    free(o);
    return r ? (DWORD)wcslen(out) : 0;
}

DWORD am_wGetPrivateProfileSection(const wchar_t *sec, wchar_t *out, DWORD n, const wchar_t *file)
{
    char s[512], f[4096], *o = (char *)malloc((size_t)n * 4 + 8);
    DWORD r, i = 0, k = 0;
    if (!o) return 0;
    am_wWideCharToMultiByte(CP_UTF8, 0, sec, -1, s, sizeof s, NULL, NULL);
    to_path(file, f, sizeof f);
    r = GetPrivateProfileSectionA(s, o, n * 4, f);
    /* key=value\0...\0\0, entry by entry */
    while (i < r && k + 1 < n) {
        size_t len = strlen(o + i);
        int m = am_wMultiByteToWideChar(CP_UTF8, 0, o + i, (int)len + 1, out + k, (int)(n - k - 1));
        if (m <= 0) break;
        k += (DWORD)m; i += (DWORD)len + 1;
    }
    if (n) out[k < n ? k : n - 1] = 0;
    free(o);
    return r ? k : 0;
}

DWORD am_wGetModuleFileName(HMODULE m, wchar_t *out, DWORD n)
{
    char p[4096];
    DWORD r = GetModuleFileNameA(m, p, sizeof p);
    if (!r) return 0;
    to_wide(p, out, n);
    return (DWORD)wcslen(out);
}

BOOL am_wCreateDirectory(const wchar_t *path, void *sa)
{
    char p[4096];
    (void)sa;
    to_path(path, p, sizeof p);
    return mkdir(p, 0755) == 0;
}

BOOL am_wDeleteFile(const wchar_t *path)
{
    char p[4096];
    to_path(path, p, sizeof p);
    return unlink(p) == 0;
}

BOOL am_wMoveFileEx(const wchar_t *from, const wchar_t *to, DWORD flags)
{
    char a[4096], b[4096];
    (void)flags;
    to_path(from, a, sizeof a);
    to_path(to, b, sizeof b);
    return rename(a, b) == 0;
}

/* The Microsoft meaning of a wide format: %s a wide string, %S a narrow one. */
int am_wsnprintf(wchar_t *out, size_t n, const wchar_t *fmt, ...)
{
    wchar_t f[512];
    size_t i, k = 0;
    va_list ap;
    int r;
    for (i = 0; fmt[i] && k + 3 < sizeof f / sizeof f[0]; i++) {
        f[k++] = fmt[i];
        if (fmt[i] == L'%' && fmt[i + 1] == L'%') { f[k++] = fmt[++i]; continue; }
        if (fmt[i] == L'%') {
            while (fmt[i + 1] && wcschr(L"-+ #0123456789.", fmt[i + 1])) f[k++] = fmt[++i];
            if (fmt[i + 1] == L's') { f[k++] = L'l'; f[k++] = L's'; i++; }
            else if (fmt[i + 1] == L'S') { f[k++] = L's'; i++; }
        }
    }
    f[k] = 0;
    va_start(ap, fmt);
    r = vswprintf(out, n, f, ap);
    va_end(ap);
    if (r < 0 && n) out[n - 1] = 0;
    return r;
}

DWORD am_SetFilePointer(HANDLE h, LONG lo, LONG *hi, DWORD how)
{
    int fd = w32_handle_fd(h);
    off_t to = hi ? (off_t)((uint64_t)(uint32_t)*hi << 32 | (uint32_t)lo) : (off_t)lo, r;
    if (fd < 0) return 0xFFFFFFFFu;
    r = lseek(fd, to, how == FILE_END ? SEEK_END : how == FILE_CURRENT ? SEEK_CUR : SEEK_SET);
    if (r < 0) return 0xFFFFFFFFu;
    if (hi) *hi = (LONG)((uint64_t)r >> 32);
    return (DWORD)r;
}

BOOL am_SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *at, DWORD how)
{
    int fd = w32_handle_fd(h);
    off_t r;
    if (fd < 0) return FALSE;
    r = lseek(fd, (off_t)to.QuadPart, how == FILE_END ? SEEK_END : how == FILE_CURRENT ? SEEK_CUR : SEEK_SET);
    if (r < 0) return FALSE;
    if (at) at->QuadPart = r;
    return TRUE;
}

void am_GetSystemInfo(AM_SYSTEM_INFO *si)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    si->dwNumberOfProcessors = (DWORD)(n > 0 ? n : 1);
}
