/*
 * Android: what has to be set before the Linux entry (src/linux/main_linux.c) runs. SDLActivity calls main (SDL_main)
 * in libmain.so on its own thread, with no working folder, no command line and no program path to go by.
 *
 *   AM_ROOT   the app's folder: game/ (the disc's files), SaveData/, textures/, music/, automodellista.ini. The app's
 *             own storage on the device, or its folder on shared storage (Android/data/<package>/files) when the game
 *             files are there instead.
 *   env.txt   there: NAME=value lines, the settings a PC would take from the environment (tests).
 */
#ifdef __ANDROID__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sys/system_properties.h>
#include <SDL3/SDL.h>
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/auxv.h>
#include <sched.h>
#include <jni.h>
#include <errno.h>
#include <pthread.h>
#include "../am_texjob.h"
#include "../am_lang.h"
#include <android/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>
#include <ucontext.h>
#include <sys/syscall.h>

#define ALOG(...) __android_log_print(ANDROID_LOG_INFO, "automodellista", __VA_ARGS__)

/* Every thread of this library is made through here (-Wl,--wrap=pthread_create, cmake/Linux.cmake): the generated code
 * finds the Xbox's registers in a slot of the thread, set before anything else runs (recomp_regs_bind). */
extern void recomp_regs_bind(void);
extern int __real_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
struct start { void *(*fn)(void *); void *arg; };
static void *bound_start(void *p)
{
    struct start s = *(struct start *)p;
    free(p);
    recomp_regs_bind();
    return s.fn(s.arg);
}
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
    struct start *s = malloc(sizeof *s);
    int r;
    if (!s) return EAGAIN;
    s->fn = fn; s->arg = arg;
    r = __real_pthread_create(t, a, bound_start, s);
    if (r) free(s);
    return r;
}

static int have_game(const char *root)
{
    char p[1200];
    struct stat st;
    snprintf(p, sizeof p, "%s/game/default.xbe", root);
    return !stat(p, &st) && S_ISREG(st.st_mode);
}

static void read_env_file(const char *root)
{
    char p[1200], line[512];
    FILE *f;
    snprintf(p, sizeof p, "%s/env.txt", root);
    if (!(f = fopen(p, "r"))) return;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        line[strcspn(line, "\r\n")] = 0;
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        setenv(line, eq + 1, 1);
        ALOG("env.txt: %s=%s", line, eq + 1);
    }
    fclose(f);
}

/* The game's threads share one core, as on the Xbox (RECOMP_GUEST_CPUS). On a PC any core will do; a phone's core 0 is
 * one of the slow ones, so: the last of the fastest.
 *
 * Or, on a chip with three speeds whose middle cores reach MID_KHZ (Snapdragon 8 Gen 2: 2.8 GHz), the last of the
 * middle ones, and the drawing stays off the fastest too (cores_init): a race holds its 60 fps there and the whole
 * device takes about 5% less power. On a Snapdragon 865, middle cores 2.4 GHz, it made no difference. AM_TOP_CORE=1:
 * the fastest all the same. */
#define MID_KHZ 2600000
static int s_no_top;                            /* the game runs on a middle core */
static int s_game_core = -1;

/* All the cores the same small in-order kind (Cortex-A53, A55), at one speed or two: an older or cheaper phone, where a
 * race needs all of one core for the game and nearly all of another for the drawing. Returns the kind, or 0. */
static int small_kind(int n)
{
    int i, kind = 0;
    if (access("/sys/devices/system/cpu/cpu0/regs/identification/midr_el1", R_OK)) {
        char t[256];
        FILE *f = fopen("/proc/cpuinfo", "r");
        if (!f) return 0;
        while (fgets(t, sizeof t, f)) {
            char *c = strncmp(t, "CPU part", 8) ? NULL : strchr(t, ':');
            int id = c ? (int)strtol(c + 1, NULL, 16) : 0;
            if (!c) continue;
            if ((id != 0xD03 && id != 0xD05) || (kind && kind != id)) { kind = 0; break; }
            kind = id;
        }
        fclose(f);
        return kind;
    }
    for (i = 0; i < n; i++) {
        char p[96];
        unsigned long long id = 0;
        FILE *f;
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/regs/identification/midr_el1", i);
        if (!(f = fopen(p, "r"))) return 0;
        if (fscanf(f, "%llx", &id) != 1) id = 0;
        fclose(f);
        id = id >> 4 & 0xFFF;
        if ((id != 0xD03 && id != 0xD05) || (kind && kind != (int)id)) return 0;
        kind = (int)id;
    }
    return kind;
}

static void pick_game_core(void)
{
    long best = -1, mid = -1, lo = -1, all[32];
    int core = -1, mid_core = -1, i, n = (int)sysconf(_SC_NPROCESSORS_CONF);
    const char *top = getenv("AM_TOP_CORE");
    char p[96], v[16];
    for (i = 0; i < n; i++) {
        long khz = 0;
        FILE *f;
        if (i < 32) all[i] = 0;
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
        if (!(f = fopen(p, "r"))) continue;
        if (fscanf(f, "%ld", &khz) == 1 && khz >= best) { best = khz; core = i; }
        fclose(f);
        if (i < 32) all[i] = khz;
        if (khz > 0 && (lo < 0 || khz < lo)) lo = khz;
    }
    for (i = 0; i < n && i < 32; i++)
        if (all[i] > lo && all[i] < best && all[i] >= mid) { mid = all[i]; mid_core = i; }
    if (mid >= MID_KHZ && !(top && top[0] == '1')) { core = mid_core; best = mid; s_no_top = 1; }
    if (core < 0) core = n - 1;
    snprintf(v, sizeof v, "%d", core);
    setenv("RECOMP_GUEST_CPUS", v, 0);
    s_game_core = atoi(getenv("RECOMP_GUEST_CPUS"));
    ALOG("game core: cpu %d of %d (%ld MHz)", core, n, best / 1000);
}

/* Which cores for which threads. Only for chips with three speeds of core (Snapdragon 865: four small, three big, one
 * bigger): the small, frequent jobs (sound, vblank, input, the log) else land on the biggest core and keep it awake.
 * On the small cores the whole device took 2 to 5% less power, measured in a race that stood still; which of the
 * others the game or the drawing had made no difference. With two speeds (the first tablet) the system's own choice
 * stays.
 *
 * A thread that needs speed asks for it (am_android_fast), the game's are pinned (pick_game_core), and every few
 * seconds the rest get the small cores. A thread's cores are remembered: Android forgets them when the app has been
 * in the background. AM_SMALL_CORES=0: off.
 *
 * And for chips whose cores are all small ones (small_kind), for speed: left to itself the system put the drawing on
 * the game's core, or on the slower half, as it came. The drawing gets the fast cores but the game's; where all are
 * the same speed, one of its own, as the game has. The Marvel vs. Capcom 2 port won a sixth with that. */
static unsigned s_all, s_small, s_fast;         /* masks; s_small 0: leave the threads alone */
static unsigned s_draw;                         /* the drawing thread's core where it has one of its own */

static void cores_init(void)
{
    long khz[32], lo = 0, hi = 0;
    int i, mid = 0, n = (int)sysconf(_SC_NPROCESSORS_CONF);
    const char *e = getenv("AM_SMALL_CORES");
    char p[96];
    if (n > 32) return;
    for (i = 0; i < n; i++) {
        FILE *f;
        khz[i] = 0;
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
        if ((f = fopen(p, "r"))) { if (fscanf(f, "%ld", &khz[i]) != 1) khz[i] = 0; fclose(f); }
        if (khz[i] <= 0) return;
        if (!i || khz[i] < lo) lo = khz[i];
        if (khz[i] > hi) hi = khz[i];
        s_all |= 1u << i;
    }
    for (i = 0; i < n; i++) mid += khz[i] > lo && khz[i] < hi;
    if (e && e[0] == '0') return;
    if (!mid && n >= 4 && s_game_core >= 0 && s_game_core < n && small_kind(n)) {
        unsigned slow = 0;
        for (i = 0; i < n; i++) if (khz[i] == lo && lo < hi) slow |= 1u << i;
        s_fast = s_all & ~slow & ~(1u << s_game_core);
        if (slow && s_fast & (s_fast - 1)) s_small = slow;
        else {
            for (i = n - 1; i >= 0 && !s_draw; i--) if (s_fast >> i & 1) s_draw = 1u << i;
            s_fast = s_draw;
            s_small = s_all & ~s_draw & ~(1u << s_game_core);
        }
        ALOG("small cores only: the game on cpu %d, the drawing on %#x, the rest on %#x", s_game_core, s_fast, s_small);
        return;
    }
    if (!mid) return;
    for (i = 0; i < n; i++) {
        if (khz[i] == lo) s_small |= 1u << i;
        else if (!s_no_top || khz[i] < hi) s_fast |= 1u << i;
    }
    ALOG("helper threads on the small cores, mask %#x of %#x", s_small, s_all);
}

static unsigned cores_of(int tid)
{
    cpu_set_t set;
    unsigned m = 0;
    int i;
    if (sched_getaffinity(tid, sizeof set, &set)) return 0;
    for (i = 0; i < 32; i++) if (CPU_ISSET(i, &set)) m |= 1u << i;
    return m;
}

static void cores_set(int tid, unsigned m)
{
    cpu_set_t set;
    int i;
    CPU_ZERO(&set);
    for (i = 0; i < 32; i++) if (m >> i & 1) CPU_SET(i, &set);
    sched_setaffinity(tid, sizeof set, &set);
}

void am_android_fast(void)                      /* the calling thread: any core but the small ones (and the fastest, s_no_top) */
{
    if (s_small && !s_draw) cores_set(0, s_fast);
}

void am_android_threads(void)                   /* the drawing thread, once a frame */
{
    static struct { int tid; unsigned want; int seen; } t[160];
    static int n, pass;
    static time_t next;
    struct timespec now;
    struct dirent *d;
    DIR *dir;
    int i, k;
    if (!s_small) return;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (now.tv_sec < next) return;
    next = now.tv_sec + 3;
    /* Android gives threads its own list of cores back, now and then, and not always all of them. */
    { unsigned m = cores_of(0); if (!pass++ || (m != s_fast && (m & s_fast))) cores_set(0, s_fast); }
    if (cores_of(0) & s_small) return;          /* on the way to the background: every thread has the few cores left */
    if (!(dir = opendir("/proc/self/task"))) return;
    while ((d = readdir(dir))) {
        int tid = atoi(d->d_name);
        unsigned m;
        if (tid <= 0 || !(m = cores_of(tid))) continue;
        for (i = 0; i < n && t[i].tid != tid; i++) ;
        if (i == n) {
            if (n == (int)(sizeof t / sizeof t[0])) continue;
            t[n].tid = tid; t[n++].want = s_small;
        }
        t[i].seen = pass;
        if (s_draw && m == s_draw && tid != (int)gettid()) m = s_all;       /* started by the drawing: not on its core */
        if (s_game_core >= 0 && t[i].want == 1u << s_game_core) {       /* the game's, for good */
            if (m != t[i].want) cores_set(tid, t[i].want);
        } else if (m == s_all || (m & s_small && m & (s_fast | (s_game_core >= 0 ? 1u << s_game_core : 0u))))
            cores_set(tid, t[i].want);
        else t[i].want = m;                     /* it chose its own */
    }
    closedir(dir);
    for (i = k = 0; i < n; i++) if (t[i].seen == pass) t[k++] = t[i];
    n = k;
}

/* Where a thread is that is busy while no picture comes: its place in the code, and the game's registers and return
 * addresses. Asked with a signal, at most three times in a run. */
static volatile struct { uintptr_t pc, lr; uint32_t r[8]; int done; } s_where;     /* eax ecx edx esp ebx esi edi ebp */
static void where_signal(int sig, siginfo_t *si, void *uc)
{
    const mcontext_t *m = &((ucontext_t *)uc)->uc_mcontext;
    void **tp;
    int i;
    (void)sig; (void)si;
    __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    s_where.pc = m->pc; s_where.lr = m->regs[30];
    for (i = 0; i < 8; i++) s_where.r[i] = tp[2] ? ((const uint32_t *)tp[2])[i] : 0;
    s_where.done = 1;
}

static void stuck_log(int tid, const char *name, double pct)
{
    extern ptrdiff_t xbox_GetMemoryOffset(void);
    extern volatile uint32_t *xbox_Nv2aRegPtr(uint32_t offset);
    static int said, on;
    struct sigaction sa;
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    volatile uint32_t *put = xbox_Nv2aRegPtr(0x800040u), *get = xbox_Nv2aRegPtr(0x800044u), *busy = xbox_Nv2aRegPtr(0x100410u);
    int round, i;
    if (said >= 3 && !getenv("AM_STUCK_TEST")) return;
    said++;
    if (!on) {
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = where_signal;
        sa.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        if (sigaction(SIGURG, &sa, NULL)) return;
        on = 1;
    }
    fprintf(stderr, "[STUCK] no picture for 10 s, %s busy %.0f%%; commands to %08X, done to %08X, wait bit %X\n",
            name, pct, put ? *put : 0, get ? *get : 0, busy ? *busy : 0);
    for (round = 0; round < 3; round++) {
        char line[700];
        uint32_t sp;
        int len, n = 0;
        Dl_info di, dl;
        s_where.done = 0;
        if (syscall(SYS_tgkill, getpid(), tid, SIGURG)) return;
        for (i = 0; i < 100 && !s_where.done; i++) usleep(1000);
        if (!s_where.done) return;
        memset(&di, 0, sizeof di); memset(&dl, 0, sizeof dl);
        dladdr((void *)s_where.pc, &di); dladdr((void *)s_where.lr, &dl);
        len = snprintf(line, sizeof line, "[STUCK]  at %s+0x%zx from +0x%zx; registers", di.dli_sname ? di.dli_sname : "?",
                       (size_t)(s_where.pc - (uintptr_t)di.dli_fbase), (size_t)(s_where.lr - (uintptr_t)dl.dli_fbase));
        for (i = 0; i < 8; i++) len += snprintf(line + len, sizeof line - (size_t)len, " %08X", s_where.r[i]);
        sp = s_where.r[3];
        len += snprintf(line + len, sizeof line - (size_t)len, "; called from");
        if (sp >= 0x10000u && sp < 0x03FF0000u && !(sp & 3u))
            for (i = 0; i < 256 && n < 14; i++) {
                uint32_t w = *(const volatile uint32_t *)(mem + sp + (uint32_t)i * 4u);
                if (w >= 0x00011000u && w < 0x002C0000u) { n++; len += snprintf(line + len, sizeof line - (size_t)len, " %X", w); }
            }
        fprintf(stderr, "%s\n", line);
        usleep(70000);
    }
}

/* What each thread takes of a core, every ten seconds, into the log: a report from a slow device then says whether the
 * game, the drawing or the graphics chip holds it back. */
static void *load_log(void *arg)
{
    static struct { int tid; unsigned long ticks; } was[192], is[192];
    extern volatile unsigned am_steps, am_drawn;        /* d3d11_backend.c */
    extern double am_vk_blocked_ms(void);               /* vk/am_vk.c */
    int nwas = 0, ncpu = (int)sysconf(_SC_NPROCESSORS_CONF);
    unsigned steps = 0, drawn = 0;
    double blocked = 0.0, at = 0.0, hz = (double)sysconf(_SC_CLK_TCK);
    (void)arg;
    for (;; sleep(10)) {
        struct timespec ts;
        struct { char name[20]; double pct; int cpu, game, tid; } top[6];
        char line[640];
        double now, sec, b;
        unsigned s, d;
        int n = 0, i, k, ntop = 0, len;
        struct dirent *e;
        DIR *dir = opendir("/proc/self/task");
        if (!dir) continue;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        now = (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9; sec = now - at; at = now;
        s = am_steps; d = am_drawn; b = am_vk_blocked_ms();
        while ((e = readdir(dir)) && n < 192) {
            char p[64], t[512], *c;
            unsigned long u = 0, y = 0;
            int cpu = -1;
            double pct;
            FILE *f;
            if ((is[n].tid = atoi(e->d_name)) <= 0) continue;
            snprintf(p, sizeof p, "/proc/self/task/%d/stat", is[n].tid);
            if (!(f = fopen(p, "r"))) continue;
            c = fgets(t, sizeof t, f) ? strrchr(t, ')') : NULL;
            fclose(f);
            if (!c || sscanf(c + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &u, &y) != 2) continue;
            is[n].ticks = u + y;
            for (i = 0; i < nwas && was[i].tid != is[n].tid; i++) ;
            pct = i < nwas && sec > 0.0 ? (double)(is[n].ticks - was[i].ticks) / hz / sec * 100.0 : 0.0;
            n++;
            if (pct < 3.0) continue;
            for (k = ntop < 6 ? ntop++ : 5; k > 0 && top[k - 1].pct < pct; k--) top[k] = top[k - 1];
            if (k == 5 && ntop == 6 && top[5].pct > pct) continue;
            *c = 0;
            { int f2 = 0; char *q = c + 2; for (i = 0; *q && f2 < 36; q++) f2 += *q == ' '; cpu = atoi(q); }
            snprintf(top[k].name, sizeof top[k].name, "%s", strchr(t, '(') ? strchr(t, '(') + 1 : t);
            top[k].pct = pct; top[k].cpu = cpu; top[k].tid = is[n - 1].tid;
            top[k].game = s_game_core >= 0 && cores_of(is[n - 1].tid) == 1u << s_game_core;
        }
        closedir(dir);
        memcpy(was, is, sizeof was);
        if (nwas && sec > 1.0 && s != steps) {
            len = snprintf(line, sizeof line, "[LOAD] %.0f steps/s, %.0f pictures/s, waiting for the graphics chip %.0f%%;",
                           (s - steps) / sec, (d - drawn) / sec, (b - blocked) / sec / 10.0);
            for (i = 0; i < ntop && len < (int)sizeof line - 64; i++)
                len += snprintf(line + len, sizeof line - (size_t)len, " %s%s %.0f%% cpu%d%s", top[i].name,
                                top[i].game ? " (game)" : "", top[i].pct, top[i].cpu, i + 1 < ntop ? "," : ";");
            len += snprintf(line + len, sizeof line - (size_t)len, " MHz");
            for (i = 0; i < ncpu && len < (int)sizeof line - 16; i++) {
                char p[96];
                long khz = 0;
                FILE *f;
                snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i);
                if ((f = fopen(p, "r"))) { if (fscanf(f, "%ld", &khz) != 1) khz = 0; fclose(f); }
                len += snprintf(line + len, sizeof line - (size_t)len, " %ld", khz / 1000);
            }
            fprintf(stderr, "%s\n", line);
        }
        if (nwas && sec > 5.0 && ntop && ((s == steps && s && top[0].pct > 60.0) || getenv("AM_STUCK_TEST"))) stuck_log(top[0].tid, top[0].name, top[0].pct);
        nwas = n; steps = s; drawn = d; blocked = b;
    }
    return NULL;
}

/* The network address the game shows other players' games. Without a console's own (Setup Insignia) the toolkit makes
 * one from the computer's name, and every Android device is called "localhost". So: three random bytes, kept. */
static void own_mac(const char *root)
{
    char p[1200], mac[32] = "";
    unsigned v[6];
    FILE *f;
    snprintf(p, sizeof p, "%s/SaveData", root);
    mkdir(p, 0700);
    snprintf(p, sizeof p, "%s/SaveData/net_mac.txt", root);
    if ((f = fopen(p, "r"))) {
        if (!fgets(mac, sizeof mac, f)) mac[0] = 0;
        fclose(f);
        mac[strcspn(mac, "\r\n")] = 0;
    }
    if (sscanf(mac, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        Uint32 r = SDL_rand_bits();
        snprintf(mac, sizeof mac, "00:50:F2:%02X:%02X:%02X", (r >> 24) & 255, (r >> 16) & 255, (r >> 8) & 255);
        if ((f = fopen(p, "w"))) { fprintf(f, "%s\n", mac); fclose(f); }
    }
    setenv("RECOMP_XBOX_MAC", mac, 0);
}

/* A method of GameActivity: (Z)V with arg 0 or 1, ()V with -1. */
static void activity_call(const char *name, int arg)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    jclass cls;
    jmethodID m;
    if (!env || !act) return;
    cls = (*env)->GetObjectClass(env, act);
    m = (*env)->GetMethodID(env, cls, name, arg < 0 ? "()V" : "(Z)V");
    if (m && arg < 0) (*env)->CallVoidMethod(env, act, m);
    else if (m) (*env)->CallVoidMethod(env, act, m, (jboolean)arg);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
}

/* A Mangmi handheld's "button layout": 1 Switch, 0 Xbox, -1 another make's device. The property says true for Xbox,
 * and the other way round on the MQ87, whose own marking is Xbox. */
static int mangmi_style(void)
{
    char v[PROP_VALUE_MAX] = "", code[PROP_VALUE_MAX] = "";
    int xbox;
    if (__system_property_get("ro.mangmi.dev.code", code) <= 0) return -1;
    if (__system_property_get("persist.vendor.mangmi.isxbox", v) <= 0) return -1;
    xbox = !strcmp(v, "true") || !strcmp(v, "1");
    if (!strcmp(code, "MQ87")) xbox = !xbox;
    return !xbox;
}

/* How the pad with this id (vendor << 16 | product) is laid out if it is a handheld's own, which always says "Xbox":
 * 1 as a Nintendo one, 0 as an Xbox one, -1 not known or not such a pad. Retroid: the "controller style"
 * (GameActivity.retroStyle). AM_RETRO_STYLE=0|1 stands in for it, for testing. */
int am_android_pad_style(unsigned id)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    jclass cls;
    jmethodID m;
    int r = -1;
    const char *e = getenv("AM_RETRO_STYLE");
    if (id != 0x20223002 && id != 0x045E028E) return -1;
    if (id == 0x045E028E && (r = mangmi_style()) < 0) return -1;      /* a real Xbox 360 one elsewhere */
    if (e && *e) return atoi(e) != 0;
    if (id == 0x045E028E) return r;
    if (!env || !act) return -1;
    cls = (*env)->GetObjectClass(env, act);
    m = (*env)->GetMethodID(env, cls, "retroStyle", "()I");
    if (m) r = (*env)->CallIntMethod(env, act, m);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); r = -1; }
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return r;
}

/* A function of the dynamic linker's own (__loader_*), which dlsym does not give an app. */
static void *linker_sym(const char *name)
{
    uintptr_t base = (uintptr_t)getauxval(AT_BASE), bias, sym = 0, str = 0, len = 0, a;
    const ElfW(Ehdr) *eh = (const ElfW(Ehdr) *)base;
    const ElfW(Phdr) *ph;
    const ElfW(Dyn) *d = NULL;
    uintptr_t first = UINTPTR_MAX;
    int i;
    if (!base || memcmp(eh->e_ident, ELFMAG, SELFMAG)) return NULL;
    ph = (const ElfW(Phdr) *)(base + eh->e_phoff);
    for (i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr - ph[i].p_offset < first) first = ph[i].p_vaddr - ph[i].p_offset;
    bias = base - first;
    for (i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_DYNAMIC) d = (const ElfW(Dyn) *)(bias + ph[i].p_vaddr);
    for (; d && d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_SYMTAB) sym = d->d_un.d_ptr;
        if (d->d_tag == DT_STRTAB) str = d->d_un.d_ptr;
        if (d->d_tag == DT_STRSZ) len = d->d_un.d_val;
    }
    if (!sym || str <= sym) return NULL;      /* the names follow the symbols: where the table ends */
    if (sym < base) { sym += bias; str += bias; }
    for (a = sym; a + sizeof(ElfW(Sym)) <= str; a += sizeof(ElfW(Sym))) {
        const ElfW(Sym) *s = (const ElfW(Sym) *)a;
        if (s->st_value && s->st_name < len && !strcmp((const char *)str + s->st_name, name)) return (void *)(bias + s->st_value);
    }
    return NULL;
}

/* Some custom Android builds for older phones (ro.treble.enabled=false; a Moto G5 Plus) have a Vulkan driver, but
 * their Vulkan library asks for it by a name its search path does not reach, and finds no device. Loaded first by
 * its full path, in that library's own namespace, it is found by that name. Before anything else calls
 * the Vulkan library: it looks for the driver once. */
static void vulkan_driver(void)
{
    static const char *const props[] = { "ro.hardware.vulkan", "ro.board.platform" };
    void *(*ldopen)(const char *, int, const void *);
    void *lib, *in = NULL;
    char v[PROP_VALUE_MAX] = "", p[PROP_VALUE_MAX + 48];
    int i;
    __system_property_get("ro.treble.enabled", v);
    if (strcmp(v, "false")) return;
    if ((lib = dlopen("libvulkan.so", RTLD_NOW))) in = dlsym(lib, "vkGetInstanceProcAddr");
    if (!in) return;
    *(void **)&ldopen = linker_sym("__loader_dlopen");
    for (i = 0; i < 2; i++) {
        void *h = NULL;
        v[0] = 0;
        __system_property_get(props[i], v);
        snprintf(p, sizeof p, "/vendor/lib64/hw/vulkan.%s.so", v);
        if (!v[0] || access(p, R_OK)) continue;
        if (ldopen) h = ldopen(p, RTLD_NOW, in);
        ALOG("Vulkan driver %s: %s", p, h ? "loaded by its path" : ldopen ? dlerror() : "no way to load it");
        return;
    }
}

/* The screen's refresh rate while the game runs: 60, or AM_SCREEN_HZ (0: the device's own choice). */
static void screen_rate(void)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    const char *e = getenv("AM_SCREEN_HZ");
    jclass cls;
    jmethodID m;
    if (!env || !act) return;
    cls = (*env)->GetObjectClass(env, act);
    m = (*env)->GetMethodID(env, cls, "setScreenRate", "(I)V");
    if (m) (*env)->CallVoidMethod(env, act, m, (jint)(e && *e ? atoi(e) : 60));
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
}

/* TextureJob.java (am_texjob.c): 0 looks at the textures folder, 1 downloads and installs the pack, -1 stops that. */
int am_android_textures(int what)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    const char *root = getenv("AM_ROOT");
    jclass cls;
    jmethodID m;
    jstring dir;
    int ok = 0;
    if (!env || !act || !root) return 0;
    cls = (*env)->GetObjectClass(env, act);
    dir = (*env)->NewStringUTF(env, root);
    m = (*env)->GetMethodID(env, cls, "textures", "(Ljava/lang/String;I)Z");
    if (m && dir) ok = (*env)->CallBooleanMethod(env, act, m, dir, (jint)what);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); ok = 0; }
    if (dir) (*env)->DeleteLocalRef(env, dir);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
    return ok;
}

JNIEXPORT void JNICALL Java_org_automodellista_recomp_TextureJob_nativeLine(JNIEnv *env, jclass c, jstring line)
{
    char buf[512];
    const char *s = (*env)->GetStringUTFChars(env, line, NULL);
    (void)c;
    if (!s) return;
    snprintf(buf, sizeof buf, "%s", s);
    (*env)->ReleaseStringUTFChars(env, line, s);
    am_texjob_line(buf);
}

JNIEXPORT void JNICALL Java_org_automodellista_recomp_TextureJob_nativeEnd(JNIEnv *env, jclass c, jboolean ok)
{
    (void)env; (void)c;
    am_texjob_end(ok);
}

void am_android_link_play(int on) { activity_call("setLinkPlay", on != 0); }
void am_android_restart(void) { activity_call("restartSoon", -1); }
void am_android_insignia(void) { activity_call("openInsignia", -1); }

/* ReportActivity.java, with its words in the menu's language (the order of its TEXT). */
void am_android_report(void)
{
    static const char *const TEXT[] = { "Report a problem",
        "Makes one ZIP file with the game's newest logs, crash details, your settings and what device this is. Your saves and "
        "Xbox Live identity are not in it, and nothing is sent until you send it. Report right after the problem, and say what "
        "happened and where in the game.",
        "Share the report", "Report on GitHub", "Close", "Making the report...", "Saved in Downloads:",
        "Attach this file to the GitHub page (it needs a free GitHub account).", "The report could not be saved.",
        "No app on this device can open that. The file is in Downloads." };
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    jclass cls, str;
    jobjectArray a;
    jmethodID m;
    int i, n = (int)(sizeof TEXT / sizeof TEXT[0]);
    if (!env || !act) return;
    cls = (*env)->GetObjectClass(env, act);
    str = (*env)->FindClass(env, "java/lang/String");
    m = (*env)->GetMethodID(env, cls, "openReport", "([Ljava/lang/String;)V");
    a = str ? (*env)->NewObjectArray(env, n, str, NULL) : NULL;
    for (i = 0; a && i < n; i++) {
        jstring s = (*env)->NewStringUTF(env, T(TEXT[i]));
        (*env)->SetObjectArrayElement(env, a, i, s);
        (*env)->DeleteLocalRef(env, s);
    }
    if (m && a) (*env)->CallVoidMethod(env, act, m, a);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (a) (*env)->DeleteLocalRef(env, a);
    if (str) (*env)->DeleteLocalRef(env, str);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, act);
}

void am_android_quit(void) { activity_call("quitApp", -1); }

void am_android_boot(void)
{
    const char *in = SDL_GetAndroidInternalStoragePath(), *ext = SDL_GetAndroidExternalStoragePath();
    const char *root = in && have_game(in) ? in : ext && have_game(ext) ? ext : in ? in : ext;
    char p[1200];
    recomp_regs_bind();                         /* this thread is SDL's */
    if (!root) root = ".";
    setenv("AM_ROOT", root, 1);
    setenv("HOME", root, 1);
    snprintf(p, sizeof p, "%s/tmp", root);
    mkdir(p, 0700);
    setenv("TMPDIR", p, 1);
    if (chdir(root)) {}
    read_env_file(root);
    setenv("RECOMP_GPU_IDLE_US", "150", 0);     /* the GPU's thread sleeps between looks at an idle queue: battery */
    snprintf(p, sizeof p, "%s/SaveData/Identity/eeprom.bin", root);
    if (access(p, R_OK)) own_mac(root);         /* else the console's own */
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "1");   /* off the screen: the event thread and the sound stop, after am_overlay_background has paused the game */
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    vulkan_driver();                            /* before the window: SDL calls the Vulkan library for it */
    screen_rate();
    pick_game_core();
    cores_init();
    { pthread_t t; if (!pthread_create(&t, NULL, load_log, NULL)) pthread_detach(t); }
    ALOG("folder %s", root);
}
#endif

/* The game's wait for the graphics chip's flush bit (cmake/Linux.cmake puts the call in): the executor clears it, but
 * holds it back while a finished frame waits for its vblank. A short spin for the quick answers, then sleeps. */
void am_flush_wait(void)
{
    extern volatile uint32_t *xbox_Nv2aRegPtr(uint32_t offset);
    extern volatile int g_xbox_vblank_hold;         /* LONG */
    volatile uint32_t *r = xbox_Nv2aRegPtr(0x100410u);
    int i;
    if (!r) return;
    for (i = 0; i < 2000; i++) {
        if (!(*r & 0x10000u)) return;
        __asm__ volatile("yield");
    }
    while (*r & 0x10000u) {
        struct timespec t = { 0, g_xbox_vblank_hold ? 4000000 : 60000 };
        nanosleep(&t, NULL);
    }
}

/* The game's test of whether a point lies in a triangle, seen from above (0x00076010; cmake/Linux.cmake puts the call
 * in): 1, 0, or -1 for the generated code to do it. The side of each edge the point is on, against the way the
 * triangle winds; for a triangle without area, all three 0. Rounded where the game rounds: every result to float
 * (R float), or under the control word a race runs with only what it stores, the area and the x distances (R double). */
#define POINT_IN_TRI(name, R) \
static int name(const float *p, const float *t) \
{ \
    const R z1 = (R)t[3] - p[2], z2 = (R)t[6] - p[2], z3 = (R)t[9] - p[2]; \
    const float x1 = (float)((R)t[1] - p[0]), x2 = (float)((R)t[4] - p[0]), x3 = (float)((R)t[7] - p[0]); \
    const float a = (float)(((R)t[7] - t[1]) * ((R)t[6] - t[3]) - ((R)t[4] - t[1]) * ((R)t[9] - t[3])); \
    const R e1 = z1 * x2 - z2 * x1; \
    R e2, e3; \
    if (!(__builtin_fabs((double)a) < 1e18 && __builtin_fabs((double)e1) < 1e18)) return -1; \
    if (a != 0.0f && (double)e1 * a < 0.0) return 0; \
    e2 = z2 * x3 - z3 * x2; \
    e3 = z3 * x1 - z1 * x3; \
    if (!(__builtin_fabs((double)e2) < 1e18 && __builtin_fabs((double)e3) < 1e18)) return -1; \
    if (a != 0.0f) return (double)e2 * a >= 0.0 && (double)e3 * a >= 0.0; \
    return e1 == 0 && e2 == 0 && e3 == 0; \
}
POINT_IN_TRI(point_in_tri_f, float)
POINT_IN_TRI(point_in_tri_d, double)

int am_point_in_tri(uint32_t point, uint32_t tri, int single)
{
    extern ptrdiff_t xbox_GetMemoryOffset(void);
    const uint8_t *mem = (const uint8_t *)xbox_GetMemoryOffset();
    if (((point | tri) & 3u) || *(const float *)(mem + 0x2BC708u) != 0.0f) return -1;
    return single ? point_in_tri_f((const float *)(mem + point), (const float *)(mem + tri))
                  : point_in_tri_d((const float *)(mem + point), (const float *)(mem + tri));
}
