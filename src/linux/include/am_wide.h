/*
 * Linux: the wide-character file functions src/am_music.c uses, on wchar_t
 * (32-bit here) rather than the toolkit's 16-bit WCHAR, so its L"..." names
 * work as on Windows. Included by am_music.c after <windows.h>, on Linux
 * only; implemented in src/linux/am_wide.c. Names are UTF-8 on disk; '\\' in
 * a path is '/'.
 */
#ifndef AM_WIDE_H
#define AM_WIDE_H
#include <wchar.h>
#include <wctype.h>
#include <stdlib.h>

#define WCHAR wchar_t

typedef struct {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
    wchar_t cFileName[MAX_PATH];
} AM_FIND_DATAW;
typedef struct {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
} AM_FILE_ATTRIBUTE_DATA;
typedef struct { DWORD dwNumberOfProcessors; } AM_SYSTEM_INFO;

#define WIN32_FIND_DATAW AM_FIND_DATAW
#define WIN32_FILE_ATTRIBUTE_DATA AM_FILE_ATTRIBUTE_DATA
#define SYSTEM_INFO AM_SYSTEM_INFO
#define GetFileExInfoStandard 0
#ifndef FILE_ATTRIBUTE_DIRECTORY
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#endif
#ifndef FILE_FLAG_SEQUENTIAL_SCAN
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000
#endif
#ifndef FILE_BEGIN
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#endif

HANDLE am_wCreateFile(const wchar_t *name, DWORD access, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE t);
HANDLE am_wFindFirstFile(const wchar_t *pattern, AM_FIND_DATAW *fd);
BOOL   am_wFindNextFile(HANDLE h, AM_FIND_DATAW *fd);
BOOL   am_wGetFileAttributesEx(const wchar_t *path, int level, AM_FILE_ATTRIBUTE_DATA *fa);
DWORD  am_wGetPrivateProfileString(const wchar_t *sec, const wchar_t *key, const wchar_t *def, wchar_t *out,
                                   DWORD n, const wchar_t *file);
DWORD  am_wGetPrivateProfileSection(const wchar_t *sec, wchar_t *out, DWORD n, const wchar_t *file);
DWORD  am_wGetModuleFileName(HMODULE m, wchar_t *out, DWORD n);
BOOL   am_wCreateDirectory(const wchar_t *path, void *sa);
BOOL   am_wDeleteFile(const wchar_t *path);
BOOL   am_wMoveFileEx(const wchar_t *from, const wchar_t *to, DWORD flags);
int    am_wMultiByteToWideChar(UINT cp, DWORD flags, const char *s, int n, wchar_t *out, int cap);
int    am_wWideCharToMultiByte(UINT cp, DWORD flags, const wchar_t *s, int n, char *out, int cap,
                               const char *def, BOOL *used);
int    am_wsnprintf(wchar_t *out, size_t n, const wchar_t *fmt, ...);
DWORD  am_SetFilePointer(HANDLE h, LONG lo, LONG *hi, DWORD how);
BOOL   am_SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *at, DWORD how);
void   am_GetSystemInfo(AM_SYSTEM_INFO *si);
BOOL   am_wFindClose(HANDLE h);

#define CreateFileW am_wCreateFile
#define FindFirstFileW am_wFindFirstFile
#define FindNextFileW am_wFindNextFile
#define FindClose am_wFindClose      /* am_music.c lists folders with the W functions only */
#define GetFileAttributesExW am_wGetFileAttributesEx
#define GetPrivateProfileStringW am_wGetPrivateProfileString
#define GetPrivateProfileSectionW am_wGetPrivateProfileSection
#define GetModuleFileNameW am_wGetModuleFileName
#define CreateDirectoryW am_wCreateDirectory
#define DeleteFileW am_wDeleteFile
#define MoveFileExW am_wMoveFileEx
#define MultiByteToWideChar am_wMultiByteToWideChar
#define WideCharToMultiByte am_wWideCharToMultiByte
#define _snwprintf am_wsnprintf
#define _wcsicmp wcscasecmp
#define _wcsnicmp wcsncasecmp
#define SetFilePointer am_SetFilePointer
#define SetFilePointerEx am_SetFilePointerEx
#define GetSystemInfo am_GetSystemInfo
#define _wtof(s) wcstod((s), NULL)
#define _atoi64 atoll

#endif
