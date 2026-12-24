/**
 * Manual function overrides and ICALL diagnostics
 *
 * This file provides:
 *   - recomp_lookup_manual()  : intercept specific Xbox VAs with hand-written code
 *   - recomp_icall_fail_log() : log when an indirect call target can't be resolved
 *   - ICALL trace ring buffer  : globals used by the RECOMP_ICALL macro
 *
 * The recomp pipeline generates an auto-dispatch table (recomp_lookup) that
 * resolves most function addresses. recomp_lookup_manual() is called FIRST,
 * giving you a chance to override any function with a custom implementation.
 *
 * Common reasons to add manual overrides:
 *   - Trace a function to understand call flow (wrap the generated version)
 *   - Fix a function the lifter translated incorrectly
 *   - Stub out a function that crashes (return early, set eax to a safe value)
 *   - Redirect a function to a native implementation (e.g., skip CRT init)
 *   - Intercept D3D/audio calls for custom rendering or sound
 */

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>   /* ptrdiff_t */

/* ── ICALL trace ring buffer ───────────────────────────────── */

/*
 * These globals are written by the RECOMP_ICALL macro (defined in
 * recomp_types.h) every time an indirect call is dispatched. When a
 * crash occurs, the VEH handler or recomp_icall_fail_log() can dump
 * the last 16 call targets to help you trace what happened.
 *
 * The runtime owns them: xbox_kernel defines all three in
 * src/kernel/xbox_memory_layout.c, and recomp_types.h declares them extern.
 * Declare, do not define -- a definition here as well is a duplicate symbol,
 * and a project copied from this template failed to link on all three:
 *
 *   xbox_memory_layout.obj : error LNK2005: g_icall_count already defined
 *                            in recomp_manual.obj
 */
extern volatile uint32_t g_icall_trace[16];
extern volatile uint32_t g_icall_trace_idx;
extern volatile uint64_t g_icall_count;

typedef void (*recomp_func_t)(void);

/* ── Register state (defined in xbox_memory_layout.c) ──────── */

extern uint32_t g_eax;
extern ptrdiff_t g_xbox_mem_offset;
extern __declspec(thread) uint32_t g_esp;   /* thread-local, as recomp_types.h has it */
#define GUEST32(va) (*(volatile uint32_t *)(g_xbox_mem_offset + (ptrdiff_t)(uint32_t)(va)))

/* ── Manual function overrides ─────────────────────────────── */

/*
 * Return a function pointer to override the given Xbox VA, or NULL
 * to fall through to the auto-generated dispatch table.
 *
 * This is called on every indirect call (RECOMP_ICALL) and every
 * direct call through the dispatch table, so keep it fast. A chain
 * of if-statements on uint32_t compiles to a simple comparison
 * sequence; for large override tables, consider a sorted array
 * with binary search.
 *
 * Examples of common override patterns:
 *
 *   // Trace wrapper: log entry/exit around the generated function
 *   extern void sub_00012345(void);
 *   static void traced_sub_00012345(void) {
 *       fprintf(stderr, "[TRACE] sub_00012345 entered, eax=0x%08X\n", g_eax);
 *       sub_00012345();
 *       fprintf(stderr, "[TRACE] sub_00012345 returned, eax=0x%08X\n", g_eax);
 *   }
 *
 *   // Stub: skip a function entirely (return 0 in eax)
 *   static void stub_00067890(void) {
 *       g_eax = 0;
 *   }
 *
 *   // Fix: replace a broken lifted function with correct C
 *   static void fixed_sub_000ABCDE(void) {
 *       // Read arguments from stack/registers per calling convention
 *       uint32_t arg1 = g_ecx;
 *       uint32_t arg2 = MEM32(g_esp + 4);
 *       // ... correct implementation ...
 *       g_eax = result;
 *   }
 */
#include "am_account.h"

#if !defined(_WIN32)
/* ── CRI's SVM lock, made a lock (Linux) ─────────────────────────────────
 *
 * CRI's middleware (ADX sound, Sofdec movies, the file streams) serialises
 * its server with svm_lock/svm_unlock (sub_001B7290/sub_001B77D0), and this
 * game hands it the pair it calls for the actual exclusion: sub_001AF4F0 and
 * sub_001AF540, registered as function pointers (0x795904/0x79590C) and
 * reached only through them. They lock by priority: the first raises the
 * caller to CRI's top priority (and wakes a helper), the second puts it
 * back. On the console's one CPU nothing below that priority runs until the
 * unlock, so that was a lock. Windows keeps it so (one core, strict
 * priorities); Linux does not apply a raised priority, so another CRI thread
 * could get in and take the lock as well, the nest count and the lock type
 * mixed, and CRI stopped the game on "svm_unlock: lock type miss match" (the
 * error hook, sub_001237D0, is a loop that never returns): a freeze about one
 * start in 40, in the intro or the menus.
 *
 * So around the two a real lock is held, one deep per thread (the server
 * nests). It is waited for at most 250 ms: whatever is holding it then is
 * not coming back soon, and going in anyway is what happened before, where
 * a wait for ever would be a hang of its own. */
#include <errno.h>
#include <pthread.h>
#include <time.h>

extern void sub_001AF4F0(void);
extern void sub_001AF540(void);

static pthread_mutex_t s_svm_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_svm_cv = PTHREAD_COND_INITIALIZER;
static int s_svm_held;                          /* a thread has it */
static __thread int t_svm_depth, t_svm_own;     /* this thread's nesting; whether it got the lock */

static void am_svm_lock(void)
{
    if (t_svm_depth++ == 0) {
        static int late, waits;
        struct timespec until;
        int timed_out = 0;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += 250000000L;
        if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
        pthread_mutex_lock(&s_svm_mx);
        if (s_svm_held && waits < 3) {
            waits++;
            fprintf(stderr, "  [CRI] SVM lock: a CRI thread waits for another (on the console its priority kept it out)\n");
        }
        while (s_svm_held && !timed_out)
            timed_out = pthread_cond_timedwait(&s_svm_cv, &s_svm_mx, &until) == ETIMEDOUT;
        t_svm_own = !s_svm_held;
        if (t_svm_own) s_svm_held = 1;
        pthread_mutex_unlock(&s_svm_mx);
        if (!t_svm_own && late++ < 3)
            fprintf(stderr, "  [CRI] the SVM lock was held for 250 ms; going in without it\n");
    }
    sub_001AF4F0();
}

static void am_svm_unlock(void)
{
    sub_001AF540();
    if (t_svm_depth > 0 && --t_svm_depth == 0 && t_svm_own) {
        t_svm_own = 0;
        pthread_mutex_lock(&s_svm_mx);
        s_svm_held = 0;
        pthread_cond_signal(&s_svm_cv);
        pthread_mutex_unlock(&s_svm_mx);
    }
}
#endif

/* CRI's idle counter (sub_001AF610), a thread of the lowest priority that
 * counts at 0x795844 until 0x79585C says stop. On the console it only ran
 * when nothing else could, and nothing in the game reads the count; here it
 * would keep a core of its own busy all the time. Same loop, asleep. */
#if !defined(_WIN32)
static void am_cri_idle(void)
{
    static const struct timespec nap = { 0, 5000000 };
    while (!GUEST32(0x79585C)) {
        GUEST32(0x795844)++;
        nanosleep(&nap, NULL);
    }
    GUEST32(0x795860) = 1;
    g_esp += 8;     /* ret 4 */
}
#endif

recomp_func_t recomp_lookup_manual(uint32_t xbox_va)
{
#if !defined(_WIN32)
    if (xbox_va == 0x001AF610u) return am_cri_idle;
#endif
#if !defined(_WIN32)
    if (xbox_va == 0x001AF4F0u) return am_svm_lock;
    if (xbox_va == 0x001AF540u) return am_svm_unlock;
#endif
    /* Insignia account recovery (AM_ACCT, am_account.c): its thread's routine
     * and its step on KeQuerySystemTime, both synthetic kernel-range addresses.
     * Nothing else is looked up here: every other address goes to the
     * generated dispatch table. */
    if (xbox_va >= 0xFE000000u) {
        recomp_func_t f = (recomp_func_t)am_account_override(xbox_va);
        if (f) return f;
    }
    return (recomp_func_t)0;
}

/* ── ICALL failure logging ─────────────────────────────────── */

/*
 * Called when RECOMP_ICALL cannot resolve a target address.
 * This usually means one of:
 *   - A vtable dispatch to an address not in the dispatch table
 *   - A function pointer loaded from uninitialized or corrupt memory
 *   - A kernel thunk address that the bridge doesn't handle
 *
 * During early bring-up you will see many of these. Most are harmless
 * (the ICALL macro pops the dummy return address and continues).
 * Focus on the ones that cause crashes or incorrect behavior.
 */
void recomp_icall_fail_log(uint32_t va)
{
    fprintf(stderr, "[ICALL] Failed to resolve VA 0x%08X (total calls: %llu)\n",
            va, (unsigned long long)g_icall_count);

    /* Dump last 16 call targets from the ring buffer */
    fprintf(stderr, "  Recent ICALL targets:\n");
    for (int i = 0; i < 16; i++) {
        int idx = (g_icall_trace_idx - 16 + i) & 15;
        if (g_icall_trace[idx])
            fprintf(stderr, "    [%2d] 0x%08X\n", i, g_icall_trace[idx]);
    }
    fflush(stderr);
}

/* An indirect call whose target is not code: a null or wild function pointer.
 *
 * Skipping these is right -- calling a data address is worse -- but skipping
 * them *silently* is not. They almost always arrive inside a loop, so the
 * symptom is a hang with no output rather than a diagnosable null vtable call.
 *
 * Rate-limited per address: a spin can produce millions of these, and the
 * useful information is which addresses occur, not how often.
 */
void recomp_icall_not_code_log(uint32_t va)
{
    enum { SLOTS = 16 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    /* Report at 1, 10, 100, 1000 ... rather than once. A single line says a
     * wild pointer was skipped; the progression says it is being skipped in a
     * loop, which is the difference between a curiosity and the reason the
     * title is hung. */
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }
    fprintf(stderr, "[ICALL] target 0x%08X is not code -- skipped %llu time(s) "
                    "(null or wild function pointer, at call #%llu)\n",
            va, (unsigned long long)hits[i],
            (unsigned long long)g_icall_count);
    /* Where from: the call's return address is on the guest stack (pushed
     * before the target is checked), then the caller's frame; and the last
     * indirect targets before it. The first time only. */
    if (hits[i] == 1) {
        int k;
        fprintf(stderr, "  [ICALL] returning to 0x%08X; stack:", GUEST32(g_esp));
        for (k = 1; k < 9; k++) fprintf(stderr, " %08X", GUEST32(g_esp + 4u * (uint32_t)k));
        fprintf(stderr, "\n  [ICALL] recent indirect targets:");
        for (k = 0; k < 16; k++) {
            uint32_t t = g_icall_trace[(g_icall_trace_idx - 16 + k) & 15];
            if (t) fprintf(stderr, " %08X", t);
        }
        fprintf(stderr, "\n");
    }
    fflush(stderr);
}

/* ── Untranslated instructions ───────────────────────────────────────────
 *
 * The lifter emits RECOMP_UNIMPL(text, va) at every instruction it has no
 * translation for, in place of the bare comment it used to leave. The
 * instruction is still a no-op; this only stops the omission being silent.
 * RECOMP_UNIMPL_TRAP=1 aborts at the first hit, at the guest address of the
 * cause rather than wherever the damage surfaces. */
#include <stdlib.h>

/* cli / sti as real interrupt masking.
 *
 * The XPP (USB peripheral) driver guards its transfer lists with cli/sti
 * (e.g. 0x002B9DB2 / 0x002B9DC3). The translator emits both as RECOMP_UNIMPL
 * no-ops, so the OHCI model's interrupt thread could run the driver's ISR in
 * the middle of a list edit: the occasional startup crash in sub_002B9F67
 * (list walk reading 0x7FFFFFxx, DPC thread esp 0x00A3FF5C) and the startup
 * hang with 0 flips. cli now raises this thread to HIGH_LEVEL the way the
 * runtime brackets a host-run ISR (no DPC drain, unlike KfRaiseIrql); device
 * models hold their interrupts off while any thread is raised. sti puts the
 * level back. Nesting is tracked per thread.
 *
 * The raise alone did not close the race (still ~1 boot in 7). Two gaps:
 * the device model checks "is any thread raised?" and then runs the ISR,
 * so a cli landing between the two ran beside it; and the done-queue DPC
 * (sub_002BA3C0, on the toolkit's timer thread) is excluded only by the
 * one-CPU dispatch gate, which a raise to HIGH_LEVEL does not take
 * (xbox_IrqlEnterInterrupt gates only levels <= DISPATCH). On the Xbox's
 * single CPU nothing else runs while interrupts are off. So cli also holds
 * the gate until sti: an ISR or DPC due meanwhile waits and runs at the
 * sti (the gate's release point), as a pending interrupt fires at sti on
 * hardware. Needs RECOMP_DISPATCH_GATE=1 (a main.c default); without it
 * the gate calls are no-ops. */
extern int  xbox_IrqlEnterInterrupt(int level);
extern void xbox_IrqlLeaveInterrupt(int saved);
extern int  xbox_IrqlCurrent(void);
extern void xbox_DispatchGateEnter(void);
extern void xbox_DispatchGateLeave(void);
#if defined(_MSC_VER)
#define AM_TLS __declspec(thread)
#else
#define AM_TLS __thread
#endif
#define AM_HIGH_LEVEL 31
static AM_TLS int t_cli_depth;
static AM_TLS int t_cli_saved[8];
static AM_TLS int t_cli_raised[8];

static void am_cli(void)
{
    int d = t_cli_depth++;
    if (d >= 8) return;                      /* absurd nesting: just count */
    xbox_DispatchGateEnter();                /* the one CPU: no ISR/DPC beside us */
    t_cli_raised[d] = xbox_IrqlCurrent() < AM_HIGH_LEVEL;
    t_cli_saved[d] = t_cli_raised[d] ? xbox_IrqlEnterInterrupt(AM_HIGH_LEVEL) : 0;
}

static void am_sti(void)
{
    int d;
    if (t_cli_depth == 0) return;            /* sti without cli: interrupts already on */
    d = --t_cli_depth;
    if (d >= 8) return;
    if (t_cli_raised[d]) xbox_IrqlLeaveInterrupt(t_cli_saved[d]);
    xbox_DispatchGateLeave();                /* pending ISR/DPC run here, as at sti */
}

/* FXTRACT, which the lifter leaves to this handler (once in this game, at
 * 0x0019A3C4). As a no-op it pushed nothing: the voice codec's _fLog2
 * (fld x; fxtract; faddp st(1); fld1; fsubp) returned garbage and left the
 * x87 stack one deeper per call -- Halo 2's voice decoded as noise until it
 * was implemented (insignia-support 07-halo2.md, section 11).
 * ST(0) = x becomes ST(1) = exponent, ST(0) = significand in [1, 2). */
#include <math.h>
#include <string.h>
extern AM_TLS double g_fp_stack[8];
extern AM_TLS int g_fp_top;

static void am_fxtract(void)
{
    double x = g_fp_stack[g_fp_top], sig, ex;
    if (x == 0.0) {                      /* exponent -inf, significand keeps the sign */
        ex = -INFINITY; sig = x;
    } else if (isinf(x)) {
        ex = INFINITY; sig = x;
    } else if (isnan(x)) {
        ex = x; sig = x;
    } else {
        int e;
        double m = frexp(x, &e);         /* x = m * 2^e, |m| in [0.5, 1) */
        sig = m * 2.0;
        ex = (double)(e - 1);
    }
    g_fp_stack[g_fp_top] = ex;
    g_fp_top = (g_fp_top + 7) & 7;      /* push */
    g_fp_stack[g_fp_top] = sig;
}

void recomp_unimpl(const char *text, uint32_t va)
{
    static int printed;
    if (!strcmp(text, "fxtract")) { am_fxtract(); return; }
    if (text[0] == 'c' && text[1] == 'l' && text[2] == 'i' && !text[3]) { am_cli(); return; }
    if (text[0] == 's' && text[1] == 't' && text[2] == 'i' && !text[3]) { am_sti(); return; }
    const char *trap = getenv("RECOMP_UNIMPL_TRAP");
    int stop = trap && *trap && *trap != '0';

    if (printed < 50 || stop) {
        printed++;
        fprintf(stderr,
                "[UNIMPL] untranslated instruction REACHED: `%s` at 0x%08X"
                " (a no-op; set RECOMP_UNIMPL_TRAP=1 to stop here)\n",
                text, va);
        fflush(stderr);
    }
    if (stop) {
        extern void am_log_drain(void);   /* main.c */
        am_log_drain();
        abort();
    }
}
