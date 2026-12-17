/*
 * Linux: the <windows.h> the game's own sources include.
 *
 * The toolkit's POSIX layer (external/xboxrecomp/src/platform/win32_compat.h)
 * already implements the Win32 primitives its kernel uses: threads, events,
 * interlocked, files, time. This adds what the game's files use on top of
 * that (ini files, the exe's path, the environment, key codes), implemented
 * in src/linux/am_win32_extra.c. Only on the include path of a Linux build.
 */
#ifndef AM_LINUX_WINDOWS_H
#define AM_LINUX_WINDOWS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include "platform/win32_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- module, environment, ini files ----------------------------------- */
/* The exe's path, with '\\' as the separator so the Windows code's
 * strrchr(path, '\\') finds the folder; the file functions below and the
 * toolkit's take either separator. */
DWORD GetModuleFileNameA(HMODULE m, LPSTR buf, DWORD size);
DWORD GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD size);
int   _putenv_s(const char *name, const char *value);
DWORD GetPrivateProfileStringA(LPCSTR sect, LPCSTR key, LPCSTR def, LPSTR out, DWORD size, LPCSTR file);
UINT  GetPrivateProfileIntA(LPCSTR sect, LPCSTR key, int def, LPCSTR file);
DWORD GetPrivateProfileSectionA(LPCSTR sect, LPSTR out, DWORD size, LPCSTR file);
BOOL  WritePrivateProfileStringA(LPCSTR sect, LPCSTR key, LPCSTR value, LPCSTR file);
int   fopen_s(FILE **f, const char *path, const char *mode);
/* fopen with '\\' read as '/' (a path built the Windows way). */
FILE *am_fopen(const char *path, const char *mode);
#define fopen(p, m) am_fopen((p), (m))

#ifndef INVALID_HANDLE_VALUE
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#endif

/* ---- directory listing (FindFirstFileA over opendir) ------------------- */
typedef struct {
    DWORD dwFileAttributes;
    DWORD nFileSizeHigh, nFileSizeLow;
    char  cFileName[MAX_PATH];
} WIN32_FIND_DATAA;
HANDLE FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA *fd);
BOOL   FindNextFileA(HANDLE h, WIN32_FIND_DATAA *fd);
BOOL   FindClose(HANDLE h);
BOOL   MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags);
#define MOVEFILE_REPLACE_EXISTING 1
#define MOVEFILE_COPY_ALLOWED     2

int rand_s(unsigned int *v);
unsigned long long _strtoui64(const char *s, char **end, int base);

/* ---- small helpers ----------------------------------------------------- */
#ifndef LOWORD
#define LOWORD(l) ((WORD)((uintptr_t)(l) & 0xffff))
#define HIWORD(l) ((WORD)(((uintptr_t)(l) >> 16) & 0xffff))
#endif
static inline BOOL PtInRect(const RECT *r, POINT p)
{
    return p.x >= r->left && p.x < r->right && p.y >= r->top && p.y < r->bottom;
}
#ifndef CopyMemory
#define CopyMemory(d, s, n) memcpy((d), (s), (n))
#endif
typedef uint8_t  UINT8;
typedef uint16_t UINT16;
typedef uint64_t UINT64;
typedef int64_t  INT64;
#ifndef InterlockedExchangePointer
#define InterlockedExchangePointer(p, v) __atomic_exchange_n((void **)(p), (void *)(v), __ATOMIC_SEQ_CST)
#endif
/* ---- virtual-key codes the game's menus and bindings use --------------- */
#ifndef VK_CLEAR
#define VK_CLEAR     0x0C
#endif
#ifndef VK_LWIN
#define VK_LWIN      0x5B
#define VK_RWIN      0x5C
#define VK_APPS      0x5D
#endif
#ifndef VK_SNAPSHOT
#define VK_SNAPSHOT  0x2C
#endif
#ifndef VK_NUMPAD0
#define VK_NUMPAD0   0x60
#define VK_NUMPAD1   0x61
#define VK_NUMPAD2   0x62
#define VK_NUMPAD3   0x63
#define VK_NUMPAD4   0x64
#define VK_NUMPAD5   0x65
#define VK_NUMPAD6   0x66
#define VK_NUMPAD7   0x67
#define VK_NUMPAD8   0x68
#define VK_NUMPAD9   0x69
#endif
#ifndef VK_SEPARATOR
#define VK_SEPARATOR 0x6C
#endif
#ifndef VK_DECIMAL
#define VK_DECIMAL   0x6E
#endif
#ifndef VK_F6
#define VK_F6        0x75
#define VK_F7        0x76
#define VK_F8        0x77
#define VK_F9        0x78
#define VK_F10       0x79
#define VK_F11       0x7A
#endif
#ifndef VK_NUMLOCK
#define VK_NUMLOCK   0x90
#define VK_SCROLL    0x91
#endif
#ifndef VK_LSHIFT
#define VK_LSHIFT    0xA0
#define VK_RSHIFT    0xA1
#define VK_LCONTROL  0xA2
#define VK_RCONTROL  0xA3
#define VK_LMENU     0xA4
#define VK_RMENU     0xA5
#endif
#ifndef VK_OEM_1
#define VK_OEM_1     0xBA
#define VK_OEM_2     0xBF
#define VK_OEM_3     0xC0
#define VK_OEM_4     0xDB
#define VK_OEM_5     0xDC
#define VK_OEM_6     0xDD
#define VK_OEM_7     0xDE
#define VK_OEM_102   0xE2
#endif

BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists);

#ifdef __cplusplus
}
#endif
#include "am_gdi.h"
#endif
