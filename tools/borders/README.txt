BORDERS
=======

When the game's picture is narrower (or wider) than your screen, for example
4:3 on a widescreen monitor, black spaces are left beside it. A border is a
picture that fills them.


PICKING ONE

  1. In the game press F1 (BACK + START on a controller, the gear on a
     touchscreen). Config has the same page.
  2. On the video page set "screen shape" to the shape you want to play in,
     for example 4:3. With "auto" the game fills the whole screen; a border
     then only shows beside the movies, which are 4:3.
  3. Set "borders" to one of the pictures, or to "off" for black.


MAKING YOUR OWN

  1. Make a picture the size of your screen: 1920x1080, 2560x1440,
     3840x2160 ... Any program will do.
  2. Save it as a PNG or JPG in this folder. The file's name is the name in
     the menu: my-border.png becomes "my-border".
  3. Open the settings menu again (F1). Your border is in the list.

  The picture is scaled until it covers the whole screen, and the game is
  drawn over the middle. Only what is left beside the game is seen, so put
  nothing important in the middle.

  What is seen on a 16:9 screen, in a 1920x1080 picture:

     playing in 4:3      240 pixels at the left and at the right
     playing in 3:2      150 pixels at the left and at the right
     playing in 16:10     96 pixels at the left and at the right
     playing in 18:9      60 pixels at the top and at the bottom
     playing in 20:9     108 pixels at the top and at the bottom
     playing in 21:9     128 pixels at the top and at the bottom

  (Twice as many in a 3840x2160 picture.) _template.png in this folder shows
  these areas; paint over a copy of it.


GOOD TO KNOW

  - One border for several screens: add a second picture with the screen's
    shape at the end of its name, and the game picks the one that fits.
        my-border.png           for every screen
        my-border_21x9.png      for 21:9 monitors
        my-border_20x9.png      for 20:9 phones
        my-border_16x10.png     for 16:10 screens such as the Steam Deck
  - A file whose name starts with "_" is not shown in the menu.
  - See-through parts of a PNG are black.
  - The largest size is 8192x8192 (4096x4096 on Android), 64 MB. Names can
    have up to 60 letters, and the menu lists up to 99 borders.
  - The pictures that come with the game are ordinary files too. An update
    may put them back, so save a changed one under a name of its own.


WHERE THIS FOLDER IS

  Windows    "borders" beside automodellista_recomp.exe
  Linux      "borders" in the folder the game is installed in
  Android    No folder needed: open your picture in the gallery, tap Share
             and choose "Auto Modellista border". Then pick it in the game's
             settings, under "borders".
