/* Forced into the toolkit's sources when AM_GETENV_PROBE=ON (CMake): every
 * getenv() is counted by its file and line, and RECOMP_PROFILE's report lists
 * the busiest call sites. A diagnostic build only; off by default. */
#pragma once
#include <stdlib.h>
#ifdef __cplusplus
extern "C" {
#endif
char *am_getenv_probe(const char *name, const char *file, int line);
#ifdef __cplusplus
}
#endif
#define getenv(n) am_getenv_probe((n), __FILE__, __LINE__)
