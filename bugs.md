# Known Bugs — bmatrix

## Japanese characters (`-j`)

When using `-j`, katakana glyphs are CJK-wide (double-width) characters
stored in single-cell grid positions. Because each terminal cell only holds
one logical glyph but katakana renders as two screen columns wide, the rain
can appear to scroll, stutter, or overlap awkwardly when trails fade and
cells are overwritten. The clear-on-exit cell writes 2 spaces to compensate,
but during animation the visual alignment may still look slightly off on
some terminals.

No Japanese characters are stored as permanent numbers under `-n` either —
only ASCII digits `0-9` are used there.

## Terminal resize (SIGWINCH)

Terminal width/height changes mid-animation are handled by reinitializing
the effect: the screen is cleared and all drops restart. This causes a brief
flash but avoids visual corruption.

## Terminal restoration

On exit the terminal is restored (cursor shown, colors reset, termios back
to normal), but the **last rendered frame is left on screen**. The screen
is not erased, so the rain visuals remain visible until you type more at
the shell prompt or run `clear` manually. This is intentional.

## Spawn density

New droplets spawn randomly at idle lanes each tick. On very small
windows the rain may appear sparse; on very large windows it can appear
dense. Use `-d <value>` to adjust density (0.1 - 5.0, default 1.0).

## Async scrolling (`-a`)

When using `-a`, each column gets a random speed between 0.5 and 2.0 cells
per tick. Columns with different speeds will have drops at different
vertical positions, creating a less uniform look. This is intentional.
The white heads can also be a bit flickery.

## Previously fixed

* Braille characters (`-b`): previously emitted invalid UTF-8 (wrong byte
  sequences). Now generates valid U+2800–U+28FF braille patterns directly
  in the rendering code.
* Terminal resize: previously not handled at all, causing visual garbling.
  Now triggers a screen reinitialization.

