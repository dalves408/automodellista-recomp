/*
 * am_callprof.c -- the call profile (diagnostic, AM_CALL_PROFILE builds only).
 *
 * Built with RECOMP_CALL_PROFILE, every direct call in the generated code
 * reports its target here (recomp_types.h, RECOMP_ABI_CALL). The counts go in
 * an open-addressed table, one atomic add per call. Every AM_CALLPROF_EVERY
 * seconds (default 2) a thread writes the counts that changed since the last
 * snapshot to AM_CALLPROF_DIR (default SaveData\callprof) as NNNN.txt, one
 * "va count" line each, so diffing two moments shows which functions one of
 * them ran: for example which Xbox Live library entries a menu reaches.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define SLOTS (1u << 20)                    /* > the title's 23k functions */

static volatile LONG s_va[SLOTS];           /* 0: empty */
static volatile LONG s_count[SLOTS];
static LONG s_last[SLOTS];
static volatile LONG s_started;

static DWORD WINAPI dump_thread(LPVOID arg)
{
    char dir[MAX_PATH], path[MAX_PATH];
    const char *d = getenv("AM_CALLPROF_DIR"), *ev = getenv("AM_CALLPROF_EVERY");
    int every = ev ? atoi(ev) : 2, n = 0;
    (void)arg;
    if (every < 1) every = 1;
    snprintf(dir, sizeof dir, "%s", d && *d ? d : "SaveData\\callprof");
    CreateDirectoryA("SaveData", NULL);
    CreateDirectoryA(dir, NULL);
    for (;;) {
        FILE *f;
        uint32_t i;
        Sleep((DWORD)every * 1000u);
        snprintf(path, sizeof path, "%s\\%04d.txt", dir, n++);
        f = fopen(path, "w");
        if (!f) continue;
        fprintf(f, "# tick %lu\n", GetTickCount());
        for (i = 0; i < SLOTS; i++) {
            LONG va = s_va[i], c;
            if (!va) continue;
            c = s_count[i];
            if (c != s_last[i]) {
                fprintf(f, "%08lx %ld\n", (unsigned long)va, (long)(c - s_last[i]));
                s_last[i] = c;
            }
        }
        fclose(f);
    }
    return 0;
}

void recomp_call_profile_hit(uint32_t va)
{
    uint32_t h = (va * 2654435761u) >> 12 & (SLOTS - 1);
    if (!s_started && !InterlockedExchange(&s_started, 1))
        CloseHandle(CreateThread(NULL, 0, dump_thread, NULL, 0, NULL));
    for (;;) {
        LONG cur = s_va[h];
        if (cur == (LONG)va) break;
        if (cur == 0) {
            LONG prev = InterlockedCompareExchange(&s_va[h], (LONG)va, 0);
            if (prev == 0 || prev == (LONG)va) break;
        }
        h = (h + 1) & (SLOTS - 1);
    }
    InterlockedIncrement(&s_count[h]);
}
