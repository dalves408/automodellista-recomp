/*
 * am_triggers.c -- a controller's triggers as analog accelerator and brake.
 *
 * The game reads its accelerator and brake as on or off from any button, and
 * has the triggers change gear (controller type A). It does have analog
 * pedals, for a racing wheel; am_ps2handling.c feeds those from here.
 *
 * In a race the game turns each pad's buttons into actions once a frame
 * (000E6910), with the player's button setup. That is the place for this:
 * the menus, the pause menu too, read the buttons before it. With the option
 * on, the right trigger is the accelerator and the left one the brake, and
 * the two buttons that were take what the triggers did: with type A, A shifts
 * up and X down. With type C the triggers are the pedals already, and only
 * become analog.
 *
 * Only a controller's own buttons change places. The toolkit marks those in
 * the high byte of the pad's buttons, which the Xbox leaves empty
 * (g_xbox_pad_mark); what the keyboard or a racing wheel presses, by the
 * name of the pad button it stands for, goes through the player's own setup.
 */
#include <windows.h>
#include <stdint.h>
#include "recomp/gen/recomp_types.h"
#include "am_triggers.h"

extern volatile int g_xbox_pad_mark;           /* toolkit, xinput_device.c */

#define PADS      0x911F20u                    /* what each player's pad does in the race, 140 bytes each */
#define PAD_SIZE  0x8Cu
#define PORT_OF   0x4191D8u                    /* s8 a player: the controller port */
#define RAW       0x42ED14u                    /* XINPUT_GAMEPAD a port, 22 bytes each */
#define SETUP     0x918CC0u                    /* the button setup, 36 bytes a player: a button number an action */
#define SETUP_GAS   3
#define SETUP_BRAKE 4
#define BTN_L     4                            /* the setup's button numbers */
#define BTN_R     5
#define ACT_GAS   0x10u
#define ACT_BRAKE 0x100u
#define DEAD      0.05                         /* of a trigger's travel: one that doesn't quite come back */

static volatile LONG s_on;
static struct { double pedal[2]; DWORD at; } s_pad[2];

void am_triggers_set(int on)
{
    InterlockedExchange(&s_on, on != 0);
    g_xbox_pad_mark = on != 0;
}

/* Button number b does what the action at setup+act did, and the other way round. */
static void trade(uint32_t setup, uint32_t act, uint8_t b)
{
    static const uint8_t ACTS[8] = { 3, 5, 4, 6, 10, 9, 7, 8 };
    uint8_t was = MEM8(setup + act);
    int i;
    if (was == b) return;
    for (i = 0; i < 8; i++)
        if (MEM8(setup + ACTS[i]) == b) MEM8(setup + ACTS[i]) = was;
    MEM8(setup + act) = b;
}

static double travel(uint8_t v)
{
    double p = (v / 255.0 - DEAD) / (1.0 - 2 * DEAD);
    return p < 0 ? 0 : p > 1 ? 1 : p;
}

void am_triggers_map(void (*gen)(void))
{
    /* The game's button bit for each of the pad's analog buttons: A B X Y black white L R. */
    static const uint32_t BIT[8] = { 0x10, 0x20, 0x100, 0x200, 0x40, 0x400, 0x80, 0x800 };
    uint32_t sp = g_esp, bp = g_ebp, sbp = g_seh_ebp;
    uint32_t who = MEM32(sp + 4), from = MEM32(sp + 8), to = MEM32(sp + 12);
    uint32_t raw, setup, held, own = 0, others;
    uint8_t keep[12], marks;
    double gas = 0, brake = 0;
    int port, i;

    if (who < 2) s_pad[who].pedal[0] = s_pad[who].pedal[1] = 0;
    port = who < 2 ? SMEM8(PORT_OF + who) : -1;
    if (!s_on || port < 0 || port > 3 || MEM16(from + 2) != 1) { gen(); return; }   /* 1: an ordinary pad */
    raw = RAW + (uint32_t)port * 22;
    setup = SETUP + who * 36;
    marks = MEM8(raw + 1);
    held = MEM32(from + 8);
    for (i = 0; i < 8; i++)
        if (marks & (1 << i)) own |= BIT[i];

    MEM32(from + 8) = held & ~own;              /* the keyboard and a wheel, as set up */
    gen();
    others = MEM32(to + 8);

    g_esp = sp; g_ebp = bp; g_seh_ebp = sbp;
    for (i = 0; i < 12; i++) keep[i] = MEM8(setup + i);
    trade(setup, SETUP_GAS, BTN_R);
    trade(setup, SETUP_BRAKE, BTN_L);
    MEM32(from + 8) = held & own;               /* the pad's own, traded */
    gen();
    for (i = 0; i < 12; i++) MEM8(setup + i) = keep[i];
    MEM32(from + 8) = held;

    /* A key held for a pedal is all the way down: the trigger adds nothing. */
    if ((marks & 0x80) && !(others & ACT_GAS)) gas = travel(MEM8(raw + 2 + 7));
    if ((marks & 0x40) && !(others & ACT_BRAKE)) brake = travel(MEM8(raw + 2 + 6));
    MEM32(to + 8) |= others | (gas > 0 ? ACT_GAS : 0) | (brake > 0 ? ACT_BRAKE : 0);
    s_pad[who].pedal[0] = gas;
    s_pad[who].pedal[1] = brake;
    s_pad[who].at = GetTickCount();
}

double am_triggers_pedal(uint32_t pad, int brake)
{
    uint32_t who = (pad - PADS) / PAD_SIZE;
    if (!s_on || pad < PADS || who > 1 || GetTickCount() - s_pad[who].at > 250) return 0;
    if (!(MEM32(pad + 8) & (brake ? ACT_BRAKE : ACT_GAS))) return 0;    /* the game took the controls away */
    return s_pad[who].pedal[brake != 0];
}
