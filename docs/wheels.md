# Racing wheels

A racing wheel drives the first controller: steering, pedals, paddles or an H shifter, the wheel's buttons and
force feedback. Logitech wheels have their layouts built in (Driving Force, MOMO, Driving Force Pro / GT, G25, G27,
G29, G920, G923). Any other wheel, and pedals or a shifter on a USB cable of their own, can be set up in the F1
menu. An Xbox controller or the keyboard can stay connected and works alongside the wheel.

Status: built and tested against a simulated G27 (`AM_WHEEL_SIM`, below). The button and axis numbers of real
wheels come from their published layouts and still need checking on the hardware. If something is off, the F1
menu's **wheel buttons** page fixes it, and a log with `AM_WHEEL_LOG=1` shows what the wheel really sends.

## Setting up

1. Plug in the wheel before or after starting the game. The log says
   `[WHEEL] wheel: <name> (046D:C29B, G27) axes 4 buttons 24 hats 1 -> first controller`, then a line with the
   axes, shifter gears and buttons it will use.
2. Logitech wheels from before the G29 (G25, G27, Driving Force GT) start in a compatibility mode that has only
   200 degrees of rotation, and the G27's shifter and clutch don't work in it. Logitech's driver software
   (Logitech Gaming Software or G HUB) switches them to their full mode. Set the wheel's rotation there; 900 is
   what the settings below expect.
3. In the game, press F1 (or hold horn and press start on the wheel) and go to **wheel buttons**. If the pedals
   and buttons light up in the right rows, there is nothing to do. If not, pick **set up the wheel**: see below.
4. Settings go in `automodellista.ini` next to the exe, under `[settings]`, one per line, for example:

   ```ini
   [settings]
   AM_WHEEL_RANGE=270
   AM_WHEEL_FFB=60
   ```

   Environment variables of the same names work too.

## The wheel buttons page

It shows the wheel in use, which of its inputs does what, and lights up each row as you use it.

- **set up the wheel** asks for everything in turn: turn the wheel right, press each pedal all the way and let go,
  then each button and shifter gear. Enter or a click skips one (so does waiting 12 seconds), and skipping gear 1
  skips the whole H shifter. Esc stops; what was done so far is kept.
- To change one thing, pick its row (Enter, a click, or the wheel's ok button) and use it on the wheel. Delete or a
  right-click clears a row. An input does one thing: giving it a new one takes it off the old one.
- Pedals are measured while you press them, so a pedal that runs backwards, or doesn't reach the end of its range,
  comes out right. So does a steering axis that runs backwards.
- Pedals, shifters and handbrakes with a USB cable of their own work: use them when asked. They show as "USB".
- **wheel** at the top is for a wheel that isn't found, or when the wrong device is: pick yours by name.
- **restore defaults** goes back to the built-in layout.

The assignments are kept for each wheel in `automodellista.ini`:

```ini
[wheel 046D:C24F]
accelerator=axis 1 100>-97
emergency_brake=button 3 @1234:0001
menu_up=hat 0 up
horn=none
```

An axis has its number, then its position at rest and fully pressed, in %. `@VID:PID` is another USB device
(`@VID:PID/2`: the second of several that share the id). A line
can have up to three, separated by commas. Lines that aren't there use the built-in layout (and `AM_WHEEL_AXES`,
`AM_WHEEL_GEARS`, `AM_WHEEL_BUTTONS`).

The wheel also works the F1 menu itself: its d-pad and ok button, the button for menu back (the emergency brake if it has none), the shift paddles for the next and last page, and horn with start to
open and close it.

## How the game reads it

With the Japanese handling (`AM_HANDLING=jp`, the default) a wheel drives as it did on the PlayStation 2, which
supported Logitech's GT Force; the steering curve, pedals and forces below are that release's (`src/am_ps2handling.c`,
`src/am_wheel.c`):
- **steering** goes straight to the car, finer near full lock, without the pad's smoothing;
- **the accelerator and brake are analogue**. The accelerator does nothing for the first half of its travel, and the
  brake nothing for about the first quarter. That is the original's design;
- **force feedback** is a spring whose centre and strength follow the steering and the speed, and the game's own shakes.

Each can be changed on the F1 menu's wheel page: **steering curve**, **pedals** (full travel makes both count from
the first touch) and **force style**.

The rest of this section is about the US handling, and Xbox Live, which always has it.

Auto Modellista was made for the Xbox pad. It reads the accelerator and the brake as **on or off**: a pedal a third
of the way down drives the same as the floor. This was tested on both the pad's A button and its trigger. Steering
is fully analog.

`AM_WHEEL_PULSE=1` gives part-way pedals a use: a pedal part-way down switches the accelerator or brake on and off
in 100 ms steps, on for that share of the time. In testing, half pedal gave about two thirds of full acceleration.
It is off by default until someone tries it on a real pedal. `AM_WHEEL_PULSE_MS` sets the step: the game smooths
its throttle, so steps much shorter than 100 ms drive like full throttle.

The game's gearbox is sequential (up shift, down shift). An **H shifter** works anyway: picking a gear sends up or
down shifts until the game's gear, read from its memory, is the one picked. Reverse is one down shift below first,
at a stop. Neutral on the shifter leaves the gear as it is. Paddles are plain up and down shifts. Choose **MT**
(manual) for the race. With AT the game changes gear itself, and the shifter only sends one shift and then waits.

## What drives what

The game's controller type A (its default, Options > controller):

| Wheel | Game |
|---|---|
| Steering | left stick |
| Gas pedal | A (accelerator) |
| Brake pedal | X (brake) |
| Clutch pedal | nothing, unless `AM_WHEEL_CLUTCH=1` (below) |
| Right paddle / left paddle | up shift (R) / down shift (L) |
| H shifter | gears, as above |
| D-pad on the wheel | d-pad |

With type C chosen in the game (accelerator R, brake L, up shift B, down shift A), set `AM_WHEEL_TYPE=c` so the
pedals and shifts go to the right buttons. The game keeps the type only once the options are saved (save/load),
so save after changing it. Both types read the pedals as on or off.

The wheel's buttons, by layout (SDL button numbers, from 0):

| Layout | Buttons |
|---|---|
| G25 / G27 (and older Logitech) | 0 start, 1 back, 2 Y, 3 black, 4/5 paddles, 6 A, 7 B, 8-13 gears 1-6, 14 reverse, 15 white |
| G29 / G923 (PlayStation) | 0 cross = A, 1 square = black, 2 circle = B, 3 triangle = white, 4/5 paddles, 6 Y, 8 back, 9 options = start, 23 Enter (by the red dial) = start, 12-17 gears 1-6, 18 reverse |
| G920 / G923 (Xbox) | 0 A, 1 B, 2 black, 3 white, 4/5 paddles, 6 start, 7 back, 12-17 gears 1-6, 18 reverse |
| Other wheels | 0 A, 1 B, 2 black, 3 white, 4/5 paddles, 6 back, 7 start; no shifter or clutch until set |

Every layout takes axis 0 as steering, 1 gas, 2 brake and 3 clutch. Pedals may run either way: each axis's first
reading is taken as the pedal at rest, so keep your feet off the pedals while the game starts.

## Settings

The F1 menu's **wheel** page (and Config.exe's) has the main ones. In the game they take effect at once (racing
wheel on/off and a new car handling later, as the page says), and the page shows the wheel in use with a bar for
the steering the game gets. The page has the settings that count with the car handling picked: pedals and force
style with the Japanese one, the game's dead zone and part pedal with the US one. They are saved to
`automodellista.ini` like the rest; the others below go there by hand.

| Setting | Default | |
|---|---|---|
| `AM_WHEEL` | `1` | `0` turns wheel support off (the wheel is then an ordinary controller to SDL). |
| `AM_WHEEL_DEVICE` | | `VID:PID` of the wheel to use (the wheel buttons page's top row). Not set: found by itself. |
| `AM_WHEEL_NAME` | | Part of a device name (case ignored), to use a wheel SDL doesn't report as one. |
| `AM_WHEEL_LOCK` | `900` | The wheel's rotation lock to lock, in degrees, as set in the driver software (G HUB, Logitech Gaming Software). It must match: a G29 set to 270 there needs `AM_WHEEL_LOCK=270`, or the steering is 3.3 times too quick. |
| `AM_WHEEL_RANGE` | `270` | Degrees of wheel rotation for the game's full lock (half each way). Lower is quicker steering. |
| `AM_WHEEL_DEADZONE` | `0` | Steering dead zone at the centre, %. |
| `AM_WHEEL_CURVE` | `original` | Steering curve. `original`: the PS2 release's with the Japanese handling, linear with the US one. A number: the steering is raised to the power curve/100. `100` linear, `150` gentle, `200` gentler: small turns of the wheel steer less, full lock is unchanged. |
| `AM_WHEEL_GAME_DEADZONE` | `24` | The game's own stick dead zone, %, which the wheel cancels so steering starts as soon as the wheel turns. `0` leaves the game's dead zone in. |
| `AM_WHEEL_PEDAL_DEADZONE` | `3` | Pedal dead zone at both ends, %. |
| `AM_WHEEL_FFB` | `70` | Force feedback strength, %; `0` turns it off. |
| `AM_WHEEL_SHAKE` | `100` | How strong the shake over kerbs, on rough ground and on hits is, %, to `300` ("kerbs and hits" in the menu). At `100` a race's strongest is half of full strength. |
| `AM_WHEEL_ENGINE` | `100` | Japanese handling: how strongly the wheel vibrates with the engine, one pulse a turn from half the revs on, %, to `300`. |
| `AM_WHEEL_PEDALS` | `original` | Japanese handling: `original` has the PS2 release's dead first part, `full` counts from the first touch. |
| `AM_WHEEL_FORCES` | `original` | Japanese handling: `original` is the PS2 release's forces, `spring` the simple spring the US handling has. |
| `AM_WHEEL_CLUTCH` | `0` | `1`: the H shifter changes gear only with the clutch pedal more than half down. |
| `AM_WHEEL_TYPE` | `a` | `c` when the game's controller type is set to C. |
| `AM_WHEEL_PULSE` | `0` | `1`: part-way pedals pulse the accelerator and brake (above). |
| `AM_WHEEL_PULSE_MS` | `100` | Length of one pulse step, ms. |
| `AM_WHEEL_AXES` | | `steer,gas,brake,clutch` axis numbers, `-1` for none, e.g. `0,2,3,1`. |
| `AM_WHEEL_GEARS` | | H shifter buttons for gears 1-6 and reverse, `-1` for none, e.g. `8,9,10,11,12,13,14`. |
| `AM_WHEEL_BUTTONS` | | `button:action` pairs on top of the layout, e.g. `7:start,6:back,20:none`. Actions: `a b x y black white start back up down left right upshift downshift lt rt none`. |
| `AM_WHEEL_LOG` | `0` | `1`: the wheel's axes and buttons, and the game's gear and speed, to the log (below). |

## Force feedback

With the Japanese handling, in a race: the PS2 release's GT Force effects, a spring with a moving centre that
stiffens from 60 to 200 km/h, and a 70 ms shake where the game rumbles the pad. `AM_WHEEL_FFB` scales both, and
`AM_WHEEL_LOG=1` shows them (`[WHEEL] PS2 forces: ...`). Otherwise, with `AM_WHEEL_FORCES=spring`, and in the menus:

The game has only the Xbox pad's rumble, so the wheel's forces are made here from its state:

- a centring spring, gentle at a standstill and in menus, stiffening with the car's speed up to 120 km/h;
- a little damping, so the wheel doesn't oscillate;
- the game's rumble (kerbs, grass, hits) as a shake.

Wheels without a spring effect get the same centring from a constant force. The log line
`[WHEEL] force feedback: ...` lists what the wheel offers.

## Checking a wheel: AM_WHEEL_LOG

With `AM_WHEEL_LOG=1` the log (`SaveData\logs\automodellista-<date>-<time>.log`) shows:

- every button press and release with its number and what it does: `[WHEEL] button 4 down (up_shift)`, and the
  hat: `[WHEEL] hat 1`;
- every 0.5 s: steering, pedals, the game's gear and speed, and the force feedback sent, then every axis raw:
  ```
  [WHEEL] steer +0.12 gas 1.00 brake 0.00 clutch 0.00 | game gear 3 speed 87 km/h | spring 0.44 shake 0.00
  [WHEEL] axes 0:+0.04 1:-1.00 2:+1.00 3:+1.00
  ```
- the H shifter at work: `[WHEEL] shifter to 4 (game gear 2)`, `[WHEEL] shift done: game gear 4, wanted 4, 2 presses`.

The game's gear counts 0 reverse, 1 neutral, 2 first and so on, so 4 is third.

The wheel buttons page is the easy way to map a wheel. By hand: turn the wheel and press each pedal in turn, watching which value moves. Then press each button and
each shifter gear, noting the numbers. Then set `AM_WHEEL_AXES`, `AM_WHEEL_GEARS` and `AM_WHEEL_BUTTONS` to match.
A log from a wheel whose layout was wrong is worth attaching to an issue, so the built-in layout can be fixed.

## For developers

`src/am_wheel.c`; the menu pages are in `src/am_menu.c`, through `src/am_wheelui.h`. The wheel is an SDL joystick kept out of the SDL3 pad layer (`g_sdl3pad_skip`) and merged into
the first controller through the toolkit's `g_xbox_input_extra` hook, which runs after the pad and keyboard. The
game's rumble comes in through `g_xbox_rumble_extra` (`patches/xboxrecomp-zzzzzz-wheel.patch`).

The game's state is read from fixed addresses, found by comparing memory dumps (`AM_RAMDUMP`) against the HUD:

| Address | Type | |
|---|---|---|
| `0x008B65C8` | float | player car speed, m/s, negative in reverse |
| `0x008B6460` | u8 | player car gear: 0 reverse, 1 neutral, 2 first ... 7 sixth |

The game changes gear a few hundred ms after the shift press, so the H shifter waits up to 800 ms for each one.

`AM_WHEEL_SIM=<file>` creates a simulated G27 (an SDL virtual joystick, 046D:C29B) driven by lines appended to the
file:

```
steer -0.5        steering, -1 (left) to 1
gas 1             gas, brake or clutch, 0 to 1
btn 4 1           button 4 down (0 up)
hat 1             hat: 1 up, 2 right, 4 down, 8 left
gear 3            H shifter: 1-6, r, n
axis 2 0.5        any axis, raw, -1 to 1
paxis 0 1         an axis of the USB pedals (AM_WHEEL_SIM_PEDALS=1)
pbtn 3 1          a button of the USB pedals
```

`AM_WHEEL_SIM_TWIN=1` puts a second device with the wheel's id before it, one without force feedback, as a Fanatec
CSL DD shows up; `taxis` and `tbtn` move that one. `AM_WHEEL_SIM_PEDALS=1` adds a second device, pedals of their own (1234:0001). `AM_WHEEL_SIM_ID=1234:0002` makes the
wheel one with no built-in layout.

With `AM_WHEEL_SIM_SILENT=1` every axis reads 0 until the file moves it, as a real G29 does until its first
report; the pedals' rest is only taken once an axis reads something other than 0.

`AM_RAMDUMP=<file>`: when that file appears, the game's memory (0x10000 to 0x4000000) is written to
`<file>.<n>.bin` and the file is deleted; used to find the addresses above.
