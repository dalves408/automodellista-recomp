/*
 * Linux: host priorities for the game's threads.
 *
 * The game has a debug CPU-load meter thread (its routine is 0x001AF610)
 * that counts in a tight loop until a flag is set. On the Xbox, and on
 * Windows, the threads that do the work preempt it: they raise themselves
 * to time-critical around their locks, and both schedulers honour that.
 * Linux lets an ordinary process lower a priority but not raise one, so the
 * meter ran as an equal on the guest's one core and took most of it from
 * the game, which then ran at about a sixth of its speed. Here the meter
 * runs at SCHED_IDLE instead: it only counts when nothing else wants the
 * core, which is what it measures anyway.
 *
 * Game threads start in the CRT's thread entry (0x001F0E2D) with its
 * per-thread data as the second start context; the routine is at +0x4C.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include "recomp/gen/recomp_types.h"

extern void (*xbox_GuestThreadStartHook)(uint32_t ctx1, uint32_t ctx2);

#define CRT_THREAD_ENTRY 0x001F0E2Du
#define LOAD_METER       0x001AF610u

static void thread_start(uint32_t ctx1, uint32_t ctx2)
{
    uint32_t routine = ctx1;
    if (ctx1 == CRT_THREAD_ENTRY && ctx2 && ctx2 < 0x08000000u)
        routine = MEM32(ctx2 + 0x4C);
    if (routine == LOAD_METER) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);
        fprintf(stderr, "[LINUX] the load-meter thread runs at idle priority\n");
    }
}

void am_linux_threads_init(void)
{
    xbox_GuestThreadStartHook = thread_start;
}
