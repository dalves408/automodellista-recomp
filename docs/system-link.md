# System Link (LAN play)

Auto Modellista has no System Link mode of its own: its multiplayer is two-player split screen (VS) and Xbox Live.
This port adds one, built on its Xbox Live races. Those already run peer to peer through XNet, the Xbox's secure
network library, which the toolkit carries between PCs (`external/xboxrecomp/src/kernel/nvnet_link.c`: every
console's Ethernet frames in UDP, on the LAN or over Tailscale). Only the Xbox Live **services** are replaced, in
`src/am_lan.c`; nothing reaches the internet.

## What the player sees

1. The main menu's "Xbox Live" reads **network**. It opens a second level with **Xbox Live** (Insignia) and
   **system link** (`src/am_netmenu.c`).
2. System Link has no Xbox Live warning. The sign-in list shows this PC's System Link names and **New name**, which
   opens the game's own keyboard.
3. Quick match starts by itself and searches until **X** (create game: "Will you create a game session?") or **B**.
   Its screen shows "create game: (X)" beside "cancel: (B)".
4. B while searching, "no" to creating a game, or a game over, signs out to the name list.

## The menus (`src/am_netmenu.c`)

The Japanese release asks how to connect after "Xbox Live" (broadband, dial-up); the US one goes straight on, but
the level is all still there: the second-level list arcade and VJ & theater use (state 7, `sub_000F1D40`), two
entries for item 3 (`0x393D74`), the "network" header, and state 9's Xbox Live case (`sub_000F0E40`), which reaches
the same Xbox Live mode (state 0xB, `0x393DC4[3]`) as the US path through state 0xA. The overrides of
`sub_000F19D0` (the main menu), `sub_000F1D40` and `sub_000F0E40` open the level, give its entries and the main menu
item help of their own (a copy of the language's help table at `0x93A47C`, 0x400 entries long, ours the last two), and set am_lan's
mode from the choice.

The labels are drawn by the renderer (`d3d11_backend.c`), from the game's atlases:
- the network level's two cells (the Japanese "broadband" and "dial-up", u 128..256, v 96..160 of the label atlas
  `d266c388a9754f2a`): "Xbox Live" from its own cell beside them, "system link" a quad a letter from the atlas's
  other labels (the 'y' from "sound type");
- the main menu's "Xbox Live" cell: the header atlas's "network" (`8ddd68a6acd1b46a`), scaled to the labels'
  x-height;
- quick match's "create game: (X)" from the prompts' atlas (`2d5ef188299c9976`): the words of "cancel", "exit",
  with 'r', 'g' and 'm' from the smaller "fromject" and "message", and the X icon, where the sign-in screen has its
  "ok: (A)".

The hi-res pack is the same atlases scaled, so both draw alike.

## Names

`SaveData\syslink_names.txt`, one a line, up to seven, then "New name" in the eight-slot sign-in list
(XOnlineGetUsers). A name's user id is this PC's random id (`SaveData\syslink_id.bin`, made once) mixed with the
name's hash: the same name on a PC is the same player, two players on a PC are two. Signing in with "New name" opens
the game's keyboard (`sub_000272B0` opens it on a buffer, `sub_00028610` runs a frame of it) from the sign-in task
the game polls each frame; the game copies the picked user before that, so every "New name" copy in guest RAM gets
the typed name. In the Xbox Live mode the keyboard reads the pad only when the Xbox Live screen behind it is waiting
for it, so for its frames the menu's item is set to another than 3.

## Sign-in and services

XOnlineLogon gives a local task that answers `0x1510F0` (connection established; `0x1512F0` sends the game to its
"new message" screen), then the logon result, the users (hr 0) and the services (6, 7, 8) all succeed. Friends,
presence, notifications and stats are answered empty by `am_lan_generic`: the task slot is the first pointer after a
0 (the XDK's `hEvent, phTask`), later pointers (counts, buffers) get 0. Local tasks end with
`XONLINETASK_S_SUCCESS` (`0x1500F0`).

## Matchmaking

- **Hosting**: XOnlineMatchSessionCreate makes a System Link session ID and key (an XNKID with the type bits clear),
  reads this console's address (XNetGetTitleXnAddr), and a thread announces the session every second: broadcast
  Ethernet frames of EtherType `0x88B5` through `nvlink_send`; `patches/xboxrecomp-zz-lan.patch` gives the project
  the frames it receives (`xbox_NvnetSetFrameHook`).
- **Finding**: a search returns the sessions heard in the last 5 s in the library's own search-result layout
  (XMATCH_SEARCHRESULT, then offsets to the attributes), which its XOnlineMatchSearchParse reads. A result carries
  what Live's search procedure returns, not the session's attributes: the game parses it with the spec at
  `0x31A838` (five integers, then a 0x42-byte string) into 106 bytes of its session table that the session ID
  follows; anything longer overran the ID, and the QoS probes (XNet type `0x5806`, the ID at +0x12) went out with
  ID 0. The host announces six columns: the session's integers 1..5 and the host's name (`0x0010000C`).
- **Unreachable hosts**: a session heard from a host this PC cannot reach (another subnet) is probed and never
  answers; quick match would search for it forever. QoS results (XNQOS, read as the game releases them,
  XNetQosRelease) mark a host never contacted, and searches leave its session out for 30 s.
- A search task runs 1.5 s, as one on Live does (quick match searches every two seconds, not every frame).

## Handling

A session's races have its **host's** handling (`AM_HANDLING` when it creates the session), whatever the players who
join have set, so nobody has the faster cars. The announcement carries it after the attributes (`"HAND"`, then 1
Japanese or 0 US), where older versions don't look. A host without it counts as US. A player with an older version
in a Japanese session still drives the US handling: everyone needs the new version. Each PC runs only its own car
and sends its position, so a mismatch is unfair but does not break the race. Xbox Live races are always US.
Log: `[LAN] this session's handling: ...`.

## Quick match

The online screens (`0x77E6A0` the mode, `0x77E6A4` the screen, `0x77E6A8` its state) and the presses System Link
makes for the player through the pad's own path (`xbox_PadPress`, in the zz-lan patch), each when its screen waits:

| Screen, state | | |
| --- | --- | --- |
| 0, 2 | the Xbox Live menu, cursor on quick match | A (after the sign-in) |
| 1, 1 | quick match's own screen | A |
| 2, 6 | a search; 19 the wait after it in the first pass, 20 in the second | |
| 0, 2 | the menu again (B, "no", a game over) | B (the cursor to sign out), A |
| 0, 21 | "You're going to sign out from Xbox Live." yes / no | left, A: the sign-in list |

After each search the round (+0xAD of the quick match globals, `0x791B00`) goes up; past its phase's list
(`sub_00153590`) the phase (+0xAE) goes up, and at phase 3 the pass ends (`sub_00165A70`). After the second pass the
game asks "No opponent could be found. Will you create a game session?". System Link keeps the round at the first
(it searches until X or B); X (pad 1's bit `0x100` at `0x8D2968`) ends the search running and makes each wait the
last phase, its round past any list, a frame long: the question is up at once.

## Logs and switches

- `[LAN]` and `[NETMENU]` lines: the choice, the names (lengths only), sign-in, sessions heard and hosted, XNet's
  answers (XNetRegisterKey, XNetQosListen, XNetQosLookup), each QoS result, quick match's presses.
- `RECOMP_NET_TRACE=1`: the addresses, the session IDs and attributes, the bytes of XNet's own unicast frames (UDP
  3074), the online states and pad 1's word as they change. It writes the consoles' Ethernet addresses to the log.
- A null function pointer call (`[ICALL]`) logs where it came from and the indirect calls before it.
- `AM_NETWORK_MENU=0`: the US menus (no network level, labels or help of ours). `AM_SYSLINK=1`: System Link for
  every Xbox Live visit. `AM_SYSLINK_NAME`: a first name when there is none. `AM_LAN_FAKE=<n>`: n made-up sessions
  in every search (tests of several results and of unreachable hosts).

## Tools

- `AM_CALL_PROFILE` (CMake option, its own build tree: `cmake -B build-prof -DAM_CALL_PROFILE=ON`): every direct
  call counted by target (`src/am_callprof.c`), snapshots every 2 s in `SaveData\callprof`. Diffing two moments
  shows what one of them runs.

## The XOnline library (XDK 5558)

Sections: `XNET` 0x26B7A0..0x27F9E8, `XONLINE` 0x27FA00..0x2AC764, its strings in `XON_RD` 0x973620. The library
object (CXo) is at `0x007954B0`. The public API is 138 small stubs at 0x27FA00..0x2812xx, each `ecx = CXo; jmp
method`; the game calls 45 of them. Argument counts below are the method's stack arguments (stdcall/thiscall).

### Sign-in

| Stub | Method | Args | API | Game |
| --- | --- | --- | --- | --- |
| 0x280C12 | (itself) | 1 | XOnlineStartup | 0x1763D0, 0x1387B0 |
| 0x280CFD | (itself) | 0 | XOnlineCleanup | 0x1387F0 |
| 0x27FA16 | 0x286396 | 2 | XOnlineGetUsers (the drive's accounts) | 0x138810, 0x139AA0 |
| 0x27FA21 | 0x284ECE | 5 | XOnlineLogon | 0x176400 |
| 0x27FA00 | 0x285E3E | 1 | XOnlineTaskContinue: 0 while running, then the result | 9 callers |
| 0x27FA0B | 0x285E53 | 1 | XOnlineTaskClose | 11 callers |
| 0x27FA30 | 0x280F1A | 1 | after logon (wrapper 0x176420) | |
| 0x27FA5C | 0x283B19 | 2 | probably XOnlineGetServiceInfo (wrapper 0x176470) | |
| 0x27FA93 | 0x285CE9 | 1 | after logon (wrapper 0x176480) | |
| 0x27FE47 | 0x28CEF1 | 1 | at Xbox Live start (0x15F820) | |

A probe with the network off: choosing Xbox Live calls XOnlineStartup and 0x27FE47; the warning's OK calls
XOnlineGetUsers (the gamertag list); picking a gamertag calls XOnlineLogon, then XOnlineTaskContinue until it fails.

### Matchmaking

The request builder is `sub_0028B946`: it posts to the path table at `0x3FD770` (0 `/xmatch/xmatchhost.srf`,
1 `/xmatch/xmatchclient.srf`, 2 `/xmatch/xmatchhostdelete.srf`, 3 `/xpnfront/xpresence.srf`,
4 `/xpnfront/xnotification.srf`).

| Stub | Method | Args | API | Game |
| --- | --- | --- | --- | --- |
| 0x27FBF1 | 0x28BDAF | 8 | XOnlineMatchSessionCreate | 0x13FB30 |
| 0x27FC00 | 0x28BE1A | 10 | XOnlineMatchSessionUpdate | 0x1419C0 |
| 0x27FC3B | 0x28BB4C | 4 | XOnlineMatchSessionDelete | 0x141DD0 |
| 0x27FC59 | 0x28BE85 | 4 | XOnlineMatchSessionFindFromID (joining a friend) | 0x162490 |
| 0x27FC30 | 0x28B475 | 3 | XOnlineMatchSessionGetInfo (ID and key) | 0x141E60 |
| 0x27FC77 | 0x28BE6F | 7 | XOnlineMatchSearch | 0x140690 0x140B50 0x141020 0x1414B0 |
| 0x27FCB7 | 0x28B622 | 3 | XOnlineMatchSearchResultsLen | the same four |
| 0x27FCA1 | 0x28B4A7 | 3 | XOnlineMatchSearchGetResults | 0x140850 0x140D20 0x1411D0 0x141610 |
| 0x27FCAC | 0x28B521 | 4 | XOnlineMatchSearchParse | the same four |

### Stats and rankings (to answer empty)

0x27FFD3 (0x2966D9, 4 args), 0x27FFDE (0x2968A0, 4), 0x27FFF8 (0x2969D9, 8), 0x27FFE9 (0x295DA9, 5),
0x280007 (0x296033, 9), 0x280016 (6), through the game's wrappers at 0x176490..0x176520.

### Friends, presence, notifications (to answer empty)

The stubs 0x27FCEE..0x27FEB0, called from the game's 0x154000..0x160630.
