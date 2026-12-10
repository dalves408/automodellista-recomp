# Custom music

Play your own songs in place of the game's music.

1. Put the song in this `music` folder.
2. Name it like this: **`BGM 01 - Song Name.mp3`**
3. Start the game.

`BGM 01` picks the song it replaces (see the table). `Song Name` is your song's name: the game shows it on the
select BGM screen, and the F1 menu shows it while the song plays.
To get the game's song back, delete or move the file.

**How long a name can be:** about 13 characters fit at full size. Longer names are drawn narrower to fit, up to
about 30 characters. Anything longer is cut short with "...". Use plain letters: accents are dropped
(é shows as e).

The game's own files are never changed.

## Race songs

The number is the one on the game's **select BGM** screen. Your song loops for the whole race.
It also replaces that song in the remix room (VJ & theater).

| File name | Replaces |
|---|---|
| `BGM 01 - Song Name` | Springfield Ave. |
| `BGM 02 - Song Name` | Feasible... |
| `BGM 03 - Song Name` | No fazin' |
| `BGM 04 - Song Name` | Take it ! |
| `BGM 05 - Song Name` | S.I.T |
| `BGM 06 - Song Name` | Full Scaled |
| `BGM 07 - Song Name` | Cruisin' |
| `BGM 08 - Song Name` | XFER |
| `BGM 09 - Song Name` | Master Stroke |
| `BGM 10 - Song Name` | Stout Heart |
| `BGM 11 - Song Name` | Opaque air |
| `BGM 12 - Song Name` | In the light |
| `BGM 13 - Song Name` | Can't Miss it |
| `BGM 14 - Song Name` | Quartet Star |
| `BGM 15 - Song Name` | Outer limit |

## Other music

| File name | Replaces |
|---|---|
| `main_menu` | the main menu music |
| `garage` | the garage menu music |
| `garage_entry` | the music when entering Garage Life |
| `theater_menu` | the VJ & theater menu music |
| `course_intro` | the flyover before a race |
| `capcom_logo` | the Capcom logo jingle at start |
| `Track 15 - Song Name` | Upper (remix room only) |
| `Track 17 - Song Name` | White Heat (remix room only) |
| `Track 18 - Song Name` | On The Hands (remix room only) |

## File types

**.mp3, .ogg, .wav** or **.adx**. Any sample rate, mono or stereo, any length.

Not supported: .flac, .m4a, .aac, .wma, .opus. Convert those to .mp3 first.

The first start after adding a song takes a few extra seconds to convert it. After that it starts as fast as usual.

## Volume

The game sets each song's volume for you. It measures how loud your song is and how loud the game's song it
replaces is, then turns yours up or down to match. A limiter stops a song that is turned up from distorting.

## Loop point and volume (optional)

Make a file named `music.ini` in this folder. Use the song's file name (without `.mp3`) as the section:

```ini
[BGM 01 - Song Name]
loop_start = 12.5   ; seconds: after the song ends, it restarts from here instead of the beginning
volume = 130        ; percent, on top of the automatic level (default 100); over 100 is louder
level = off         ; turn the automatic level off for this song
```

## Song not playing?

- Check the name: `BGM 04 - Song Name.mp3`, with the space and the dash.
- In the game, press **F1**: the top right shows the song playing, with "(yours)" when it is your song.
- Open the newest file in `SaveData\logs` and look for lines starting with `[MUSIC]`.
  They say which songs were used and why a file was skipped.
