# bmatrix

A small "matrix rain" screensaver for Linux terminals, written in C with
nothing but libc — no ncurses or other dependencies.

It shows the classic green raining letters, but with smooth fading
trails, white heads, a brightness ramp, and per-cell characters that stay
fixed while they fade — which looks far better than the usual instant-jump
clone. Cells are drawn row-by-row in runs, so only changed cells are
written to the terminal, keeping it fast and flicker-free even on large
windows.

## Build

    make

## Install

It's now hosted on pacman! i havent tested it yet, but the command is CERTAINLY `sudo pacman -S bmatrix`.

## Run

    ./bmatrix                     default green rain
    ./bmatrix -s 2.0              twice as fast (0.1 - 10.0)
    ./bmatrix -d 2.0              denser rain (0.1 - 5.0)
    ./bmatrix -r                  rainbow colors (each row a fixed hue)
    ./bmatrix -c <color>          fixed droplet color: red blue white yellow cyan
                                  magenta lime black green (default green)
    ./bmatrix -j                  japanese katakana characters
    ./bmatrix -b                  braille dot-matrix characters
    ./bmatrix -l                  lambda mode: every character becomes λ
    ./bmatrix -a                  asynchronous scrolling: each column moves
                                  at its own random speed
    ./bmatrix -n                  faded cells become permanent dim numbers
    ./bmatrix -S                  screensaver mode: exits on the first keystroke
    ./bmatrix -v                  print version and exit
    ./bmatrix -h                  show this help and exit

-c and -r are mutually exclusive.
-j and -b are mutually exclusive.
-l cannot be combined with -j or -b.

The effect starts immediately and runs until you press Ctrl-C. It is a
pure animation: there are no interactive commands while it runs (options
are given on the command line instead).

On exit the terminal settings are restored (cursor shown, colors reset,
termios back to normal), but the last frame is left visible on screen.

## Notes

* Rendering uses truecolor escape codes; works on xterm, gnome-terminal,
  konsole, tmux, alacritty, kitty and most modern terminals.
* Drops spawn one at a time at random lanes, so the rain starts
  immediately and flows continuously without pulsing.
* With `-n`, cells that would normally fade away are replaced with
  permanent dim digits that stay on screen forever.
* With `-j`, katakana characters are used instead of latin letters.
  Katakana is double-width; on some terminals it may scroll or stutter
  when trails fade.
* With `-b`, braille dot patterns (U+2800–U+28FF) are used. These give a
  digital dot-matrix look.
* Terminal resize (SIGWINCH) is handled by reinitializing the effect,
  which causes a brief flash. The screen is cleared on resize.
* With `-a`, each column moves at its own random speed (0.5–2.0 cells per
  tick), creating an asynchronous scrolling effect. Without `-a`, all
  columns move at exactly 1 cell per tick.
