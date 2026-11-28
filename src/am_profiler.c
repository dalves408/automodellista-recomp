/*
 * am_profiler.c - a small sampling profiler for the busiest threads.
 *
 * RECOMP_PROFILE=1 starts it. About 1,000 times a second it suspends each of
 * the (up to four) threads that used the most CPU over the last second,
 * reads its instruction pointer and resumes it. Every 10 seconds it prints,
 * per thread, the functions the samples landed in -- generated functions
 * (sub_XXXXXXXX, i.e. the guest function), runtime functions and system
 * DLLs alike, resolved through the PDB that Release builds now emit.
 *
 * Why: races run at ~29 fps (60 halved by vsync) while no thread is pinned
 * at 100%, so "which code is too slow" has to be measured, not guessed.
 * Suspending a thread 1,000 times a second costs it a little; numbers are
 * relative, so leave it off for normal play.
 */
#include <windows.h>
#include <stdint.h>
#include <tlhelp32.h>
#include <dbghelp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROF_THREADS 4
#define PROF_SLOTS   16384           /* per-thread RIP table, power of two */
#define PROF_TOP     14

typedef struct {
    DWORD tid;
    HANDLE h;
    unsigned long long rip[PROF_SLOTS];
    unsigned cnt[PROF_SLOTS];
    unsigned samples, dropped;
} ProfThread;

static ProfThread *s_pt;             /* PROF_THREADS entries */
static DWORD s_self;

/* The up-to-four threads of this process with the most CPU since last time. */
static void pick_threads(void)
{
    enum { MAXT = 256 };
    static DWORD ids[MAXT];
    static ULONGLONG last[MAXT];
    static int n;
    DWORD me = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te;
    DWORD best[PROF_THREADS] = {0};
    ULONGLONG bestd[PROF_THREADS] = {0};
    int i, k;

    if (snap == INVALID_HANDLE_VALUE) return;
    te.dwSize = sizeof te;
    if (Thread32First(snap, &te)) do {
        HANDLE h;
        FILETIME c, e, kt, ut;
        ULONGLONG t, d;
        int f = -1;
        if (te.th32OwnerProcessID != me || te.th32ThreadID == s_self) continue;
        h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        if (GetThreadTimes(h, &c, &e, &kt, &ut)) {
            t = ((ULONGLONG)kt.dwHighDateTime << 32 | kt.dwLowDateTime)
              + ((ULONGLONG)ut.dwHighDateTime << 32 | ut.dwLowDateTime);
            for (i = 0; i < n; i++) if (ids[i] == te.th32ThreadID) { f = i; break; }
            if (f < 0 && n < MAXT) { f = n++; ids[f] = te.th32ThreadID; last[f] = t; }
            if (f >= 0) {
                d = t - last[f];
                last[f] = t;
                for (k = 0; k < PROF_THREADS; k++)
                    if (d > bestd[k]) {
                        int m;
                        for (m = PROF_THREADS - 1; m > k; m--) { best[m] = best[m-1]; bestd[m] = bestd[m-1]; }
                        best[k] = te.th32ThreadID; bestd[k] = d;
                        break;
                    }
            }
        }
        CloseHandle(h);
    } while (Thread32Next(snap, &te));
    CloseHandle(snap);

    /* Keep threads that stay hot (their tables keep accumulating). */
    for (k = 0; k < PROF_THREADS; k++) {
        if (!best[k] || bestd[k] < 100000) continue;     /* < 10 ms in the last second */
        for (i = 0; i < PROF_THREADS; i++) if (s_pt[i].tid == best[k]) break;
        if (i < PROF_THREADS) continue;
        for (i = 0; i < PROF_THREADS; i++) if (!s_pt[i].tid) break;
        if (i == PROF_THREADS) continue;                 /* full: keep the current set */
        s_pt[i].h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT
                               | THREAD_QUERY_INFORMATION, FALSE, best[k]);
        if (s_pt[i].h) s_pt[i].tid = best[k];
    }
}

static void sample(ProfThread *p)
{
    CONTEXT ctx;
    unsigned long long rip;
    unsigned h, j;

    if (SuspendThread(p->h) == (DWORD)-1) { p->dropped++; return; }
    memset(&ctx, 0, sizeof ctx);
    ctx.ContextFlags = CONTEXT_CONTROL;
    if (!GetThreadContext(p->h, &ctx)) { ResumeThread(p->h); p->dropped++; return; }
    ResumeThread(p->h);
    rip = ctx.Rip;
    p->samples++;
    h = (unsigned)((rip >> 4) * 2654435761u) & (PROF_SLOTS - 1);
    for (j = 0; j < 64; j++, h = (h + 1) & (PROF_SLOTS - 1)) {
        if (p->rip[h] == rip) { p->cnt[h]++; return; }
        if (!p->rip[h]) { p->rip[h] = rip; p->cnt[h] = 1; return; }
    }
    p->dropped++;
}

/* AM_GETENV_PROBE (CMake): the toolkit's getenv() calls, counted by call site
 * (src/am_getenv_probe.h). Listed with each report, then reset. */
#ifdef AM_GETENV_PROBE
#undef getenv
enum { GP_SLOTS = 1024 };
static struct { const char *file; int line; volatile LONG n; } s_gp[GP_SLOTS];

char *am_getenv_probe(const char *name, const char *file, int line)
{
    unsigned h = (unsigned)(((uintptr_t)file >> 4) * 2654435761u + (unsigned)line * 40503u) & (GP_SLOTS - 1);
    unsigned j;
    for (j = 0; j < 32; j++, h = (h + 1) & (GP_SLOTS - 1)) {
        if (s_gp[h].file == file && s_gp[h].line == line) break;
        if (!s_gp[h].file) {
            if (InterlockedCompareExchangePointer((PVOID volatile *)&s_gp[h].file, (PVOID)file, NULL) == NULL) {
                s_gp[h].line = line;
                break;
            }
            if (s_gp[h].file == file && s_gp[h].line == line) break;
        }
    }
    if (j < 32) InterlockedIncrement(&s_gp[h].n);
    return getenv(name);
}

static void getenv_report(void)
{
    int k, i;
    for (k = 0; k < 8; k++) {
        int b = -1;
        for (i = 0; i < GP_SLOTS; i++)
            if (s_gp[i].n > 0 && (b < 0 || s_gp[i].n > s_gp[b].n)) b = i;
        if (b < 0 || s_gp[b].n < 100) break;
        {
            const char *f = strrchr(s_gp[b].file, '\\');
            fprintf(stderr, "[PROFILE] getenv %ld x  %s:%d\n", (long)s_gp[b].n,
                    f ? f + 1 : s_gp[b].file, s_gp[b].line);
        }
        s_gp[b].n = -s_gp[b].n;    /* shown; reset below */
    }
    for (i = 0; i < GP_SLOTS; i++) s_gp[i].n = 0;
}
#else
static void getenv_report(void) {}
#endif

/* Print the top functions for each sampled thread, then reset. */
static void report(void)
{
    getenv_report();
    {   /* trapped APU accesses by host function (xbox_memory_layout.c) */
        extern int xbox_MmioFaultRips(uint64_t *rip, long *n, int max);
        static uint64_t rip[256]; static long cnt[256];
        char sb[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *sy = (SYMBOL_INFO *)sb;
        int nr = xbox_MmioFaultRips(rip, cnt, 256), k, j;
        for (k = 0; k < 16; k++) {
            int b = -1;
            for (j = 0; j < nr; j++) if (cnt[j] > 0 && (b < 0 || cnt[j] > cnt[b])) b = j;
            if (b < 0 || cnt[b] < 50) break;
            memset(sb, 0, sizeof sb);
            sy->SizeOfStruct = sizeof(SYMBOL_INFO); sy->MaxNameLen = 255;
            {
                DWORD64 dp = 0;
                fprintf(stderr, "[PROFILE] APU trap %ld x  %s+0x%llX\n", cnt[b],
                        SymFromAddr(GetCurrentProcess(), rip[b], &dp, sy) ? sy->Name : "?",
                        (unsigned long long)dp);
            }
            cnt[b] = -cnt[b];
        }
    }
    HANDLE proc = GetCurrentProcess();
    enum { MAXF = 4096 };
    static unsigned long long faddr[MAXF];
    static unsigned fcnt[MAXF];
    static char fname[MAXF][64];
    char symbuf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *sym = (SYMBOL_INFO *)symbuf;
    int t, i, nf;

    for (t = 0; t < PROF_THREADS; t++) {
        ProfThread *p = &s_pt[t];
        unsigned other = 0;
        if (!p->tid || !p->samples) continue;
        nf = 0;
        for (i = 0; i < PROF_SLOTS; i++) {
            DWORD64 disp = 0;
            unsigned long long key;
            const char *name;
            char modname[64];
            int f;
            if (!p->rip[i]) continue;
            memset(symbuf, 0, sizeof symbuf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            if (SymFromAddr(proc, p->rip[i], &disp, sym)) {
                key = sym->Address;
                name = sym->Name;
                /* Outside our exe (which has full debug info) the name may be
                 * just the nearest export of a DLL without symbols: say which
                 * module, and when far from the export, bucket by 256 B and
                 * show the offset. */
                HMODULE m = NULL;
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                       | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       (LPCSTR)(uintptr_t)p->rip[i], &m)
                        && m && m != GetModuleHandleA(NULL)) {
                    char path[MAX_PATH], *b2;
                    GetModuleFileNameA(m, path, sizeof path);
                    b2 = strrchr(path, '\\');
                    if (disp > 0x100) {
                        key = p->rip[i] & ~0xFFull;
                        snprintf(modname, sizeof modname, "%.24s+0x%llX [%.20s]", sym->Name,
                                 (unsigned long long)(key - sym->Address), b2 ? b2 + 1 : path);
                    } else {
                        snprintf(modname, sizeof modname, "%.40s [%.20s]", sym->Name,
                                 b2 ? b2 + 1 : path);
                    }
                    name = modname;
                }
            } else {
                /* No symbol: group by module. */
                HMODULE m = NULL;
                modname[0] = 0;
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                       | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       (LPCSTR)(uintptr_t)p->rip[i], &m) && m) {
                    char path[MAX_PATH], *b;
                    GetModuleFileNameA(m, path, sizeof path);
                    b = strrchr(path, '\\');
                    snprintf(modname, sizeof modname, "[%s]", b ? b + 1 : path);
                } else
                    snprintf(modname, sizeof modname, "[unknown]");
                key = (unsigned long long)(uintptr_t)m;
                name = modname;
            }
            for (f = 0; f < nf; f++) if (faddr[f] == key) break;
            if (f == nf) {
                if (nf == MAXF) { other += p->cnt[i]; continue; }
                faddr[nf] = key; fcnt[nf] = 0;
                snprintf(fname[nf], sizeof fname[nf], "%s", name);
                nf++;
            }
            fcnt[f] += p->cnt[i];
        }
        fprintf(stderr, "[PROFILE] tid %lu: %u samples\n", (unsigned long)p->tid, p->samples);
        for (i = 0; i < PROF_TOP; i++) {
            int b = -1, f;
            for (f = 0; f < nf; f++) if (fcnt[f] && (b < 0 || fcnt[f] > fcnt[b])) b = f;
            if (b < 0) break;
            fprintf(stderr, "[PROFILE]   %5.1f%%  %s\n", 100.0 * fcnt[b] / p->samples, fname[b]);
            fcnt[b] = 0;
        }
        memset(p->rip, 0, sizeof p->rip);
        memset(p->cnt, 0, sizeof p->cnt);
        p->samples = p->dropped = 0;
    }
    fflush(stderr);
}

static DWORD WINAPI profiler_thread(LPVOID unused)
{
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL,
                        0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                        TIMER_ALL_ACCESS);
    DWORD last_pick = 0, last_report = GetTickCount();
    (void)unused;
    s_self = GetCurrentThreadId();
    for (;;) {
        DWORD now = GetTickCount();
        int t;
        if (now - last_pick >= 1000) { pick_threads(); last_pick = now; }
        for (t = 0; t < PROF_THREADS; t++)
            if (s_pt[t].tid) sample(&s_pt[t]);
        if (now - last_report >= 10000) { report(); last_report = now; }
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -10000;                       /* 1 ms */
            SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
            WaitForSingleObject(timer, 20);
        } else
            Sleep(1);
    }
    return 0;
}

/* ---- Hitch profile -------------------------------------------------------
 * AM_HITCH_PROFILE=1: what the game thread and the GPU model's thread were
 * doing during a frame that took far too long. Both are sampled about 1,000
 * times a second into a ring of timed short stacks; when the back end sees a
 * hitch (AM_PACE_LOG's, 60 ms or more) it asks for the samples inside it and
 * the report lists, per thread, the stacks they landed in. A stack is the
 * innermost frames that are in this exe, so a wait shows who waited. */
#define HP_RING   4096                 /* per thread, power of two: ~4 s */
#define HP_DEPTH  8
typedef struct { LONGLONG t; unsigned long long pc[HP_DEPTH]; } HpSample;
typedef struct { DWORD tid; HANDLE h; const char *name; volatile LONG n; HpSample ring[HP_RING]; } HpThread;
static HpThread *s_hp[3];              /* 0 game (main), 1 GPU model (flip caller), 2 kernel timer */
extern volatile DWORD g_kernel_timer_tid;   /* kernel_bridge.c */
static volatile LONG s_hp_on;

static int in_exe(unsigned long long pc)
{
    static unsigned long long lo, hi;
    if (!lo) {
        HMODULE m = GetModuleHandleA(NULL);
        IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((char *)m + ((IMAGE_DOS_HEADER *)m)->e_lfanew);
        lo = (unsigned long long)(uintptr_t)m;
        hi = lo + nt->OptionalHeader.SizeOfImage;
    }
    return pc >= lo && pc < hi;
}

static void hp_sample(HpThread *p)
{
    CONTEXT ctx;
    HpSample *s;
    LARGE_INTEGER now;
    int k = 0, depth;

    if (SuspendThread(p->h) == (DWORD)-1) return;
    memset(&ctx, 0, sizeof ctx);
    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (!GetThreadContext(p->h, &ctx)) { ResumeThread(p->h); return; }
    QueryPerformanceCounter(&now);
    s = &p->ring[(unsigned)p->n & (HP_RING - 1)];
    memset(s, 0, sizeof *s);
    s->t = now.QuadPart;
    /* Unwind while suspended: the innermost frames in our exe. Outside it the
     * first system frame is kept too, so "waiting" and "computing" differ. */
    for (depth = 0; depth < 24 && k < HP_DEPTH && ctx.Rip; depth++) {
        DWORD64 base = 0, est = 0;
        void *hd = NULL;
        PRUNTIME_FUNCTION fe;
        if (in_exe(ctx.Rip) || k == 0) s->pc[k++] = ctx.Rip;
        fe = RtlLookupFunctionEntry(ctx.Rip, &base, NULL);
        if (!fe) {                     /* leaf */
            ctx.Rip = *(DWORD64 *)(uintptr_t)ctx.Rsp;
            ctx.Rsp += 8;
        } else
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fe, &ctx, &hd, &est, NULL);
    }
    ResumeThread(p->h);
    InterlockedIncrement(&p->n);
}

static void hp_attach_tid(int i, const char *name, DWORD tid)
{
    HpThread *p = (HpThread *)calloc(1, sizeof *p);
    if (!p) return;
    p->tid = tid;
    p->name = name;
    p->h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, p->tid);
    InterlockedExchangePointer((PVOID volatile *)&s_hp[i], p);
}

static DWORD WINAPI hp_thread(LPVOID unused)
{
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002, TIMER_ALL_ACCESS);
    (void)unused;
    for (;;) {
        int i;
        if (!s_hp[2] && g_kernel_timer_tid) hp_attach_tid(2, "kernel timer (vblank clock)", g_kernel_timer_tid);
        for (i = 0; i < 3; i++) if (s_hp[i] && s_hp[i]->h) hp_sample(s_hp[i]);
        if (timer) {
            LARGE_INTEGER due;
            due.QuadPart = -10000;
            SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
            WaitForSingleObject(timer, 20);
        } else
            Sleep(1);
    }
    return 0;
}


/* The back end's flip, on the GPU model's thread: attach it on first call. */
void am_hitch_flip_thread(void)
{
    if (s_hp_on && !s_hp[1]) hp_attach_tid(1, "GPU model", GetCurrentThreadId());
}

static const char *hp_name(unsigned long long pc, char *buf, size_t n)
{
    char sb[sizeof(SYMBOL_INFO) + 128];
    SYMBOL_INFO *sy = (SYMBOL_INFO *)sb;
    DWORD64 d = 0;
    memset(sb, 0, sizeof sb);
    sy->SizeOfStruct = sizeof(SYMBOL_INFO); sy->MaxNameLen = 127;
    if (SymFromAddr(GetCurrentProcess(), pc, &d, sy)) snprintf(buf, n, "%s", sy->Name);
    else snprintf(buf, n, "%llX", pc);
    return buf;
}

/* The stacks each thread was sampled in between QPC from and to. */
void am_hitch_report(LONGLONG from, LONGLONG to, double ms)
{
    enum { MAXS = 64 };
    int i;
    if (!s_hp_on) return;
    fprintf(stderr, "[HITCH] %.1f ms:\n", ms);
    for (i = 0; i < 3; i++) {
        HpThread *p = s_hp[i];
        unsigned long long key[MAXS][HP_DEPTH];
        unsigned cnt[MAXS], total = 0;
        int nk = 0, j, top;
        LONG n, a;
        if (!p) continue;
        n = p->n;
        for (a = n - 1; a >= 0 && a > n - HP_RING; a--) {
            HpSample *s = &p->ring[(unsigned)a & (HP_RING - 1)];
            int f;
            if (s->t < from) break;
            if (s->t > to) continue;
            total++;
            for (f = 0; f < nk; f++) if (!memcmp(key[f], s->pc, sizeof key[f])) break;
            if (f == nk) {
                if (nk == MAXS) continue;
                memcpy(key[nk], s->pc, sizeof key[nk]); cnt[nk++] = 0;
            }
            cnt[f]++;
        }
        fprintf(stderr, "[HITCH]   %s thread: %u samples\n", p->name, total);
        for (top = 0; top < 5; top++) {
            int b = -1;
            char line[1024], nm[128];
            size_t o = 0;
            for (j = 0; j < nk; j++) if (cnt[j] && (b < 0 || cnt[j] > cnt[b])) b = j;
            if (b < 0) break;
            for (j = 0; j < HP_DEPTH && key[b][j] && o < sizeof line - 1; j++)
                o += snprintf(line + o, sizeof line - o, "%s%s", j ? " < " : "", hp_name(key[b][j], nm, sizeof nm));
            fprintf(stderr, "[HITCH]     %3u%%  %s\n", total ? 100 * cnt[b] / total : 0, o ? line : "?");
            cnt[b] = 0;
        }
    }
}

/* Called from WinMain after SymInitialize. */
void am_profiler_start(void)
{
    const char *e = getenv("RECOMP_PROFILE");
    const char *hp = getenv("AM_HITCH_PROFILE");
    if (hp && hp[0] == '1') {
        s_hp_on = 1;
        hp_attach_tid(0, "game", GetCurrentThreadId());
        CloseHandle(CreateThread(NULL, 0, hp_thread, NULL, 0, NULL));
        fprintf(stderr, "[HITCH] sampling the game and GPU model threads for slow frames (AM_HITCH_PROFILE)\n");
    }
    if (!e || e[0] != '1') return;
    s_pt = (ProfThread *)calloc(PROF_THREADS, sizeof *s_pt);
    if (!s_pt) return;
    CloseHandle(CreateThread(NULL, 0, profiler_thread, NULL, 0, NULL));
    fprintf(stderr, "[PROFILE] sampling the 4 busiest threads at ~1 kHz; report every 10 s\n");
}
