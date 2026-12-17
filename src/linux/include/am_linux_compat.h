/*
 * Linux: forced into every game source (-include): MSVC spellings the
 * Windows build uses outside <windows.h>.
 */
#ifndef AM_LINUX_COMPAT_H
#define AM_LINUX_COMPAT_H
#define __declspec(x) AM_DECLSPEC_##x
#define AM_DECLSPEC_thread __thread
#define AM_DECLSPEC_dllexport __attribute__((visibility("default")))
#define AM_DECLSPEC_noinline __attribute__((noinline))
#define AM_DECLSPEC_noreturn __attribute__((noreturn))
#endif
