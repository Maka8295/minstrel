# Minstrel

A music player for Linux, written in C: a full library with playlists, a
simple player with one large cover, an audio path that leaves the samples
alone, and the dungeonOS look.

![The simple player with an album](docs/simple.png)

![The simple player with a whole playlist, album by album](docs/playlist.png)

![The library, showing a playlist](docs/library.png)

(The records in the pictures are made up.)

## What it does

- **Library**: songs, albums as a grid of covers, artists, genres, instant
  search, sortable and resizable columns, star ratings, play counts.
- **Simple player** (Ctrl+M): the album that is playing with its cover as
  large as the window allows, the controls, and a small menu. While a playlist
  plays it can show all of that instead, divided into its albums (Ctrl+P). It
  fits itself to any window, wide, tall or tiny.
- **Playlists**: make one from a selection, drag songs onto it, drag to
  reorder. Smart playlists keep a search up to date. Imports M3U and PLS, and
  brings playlists over from cmus and cmusplus on the first start.
- **Up Next**: queue songs without disturbing what is playing.
- **Cue sheets**: album-sized files show up as their songs, from a `.cue`
  beside the file or one stored in its tags.
- **Picks up where it was**: list, order, queue, song and second, paused.
- FLAC, ALAC, WavPack, APE, WAV, AIFF, MP3, AAC, Vorbis, Opus, Musepack and
  whatever else FFmpeg decodes. Gapless throughout.

## Sound

Samples travel as 64-bit floats, which hold every integer sample exactly.
With the volume at 100% and nothing switched on, the output receives the very
integers in the file. The badge at the bottom right of the library says whether
that is so right now; click it for each step between the file and the device.

| Output | What happens |
| --- | --- |
| ALSA, your DAC chosen by name | Exclusive. The card runs at the song's rate. Other programs are silent meanwhile. |
| PipeWire (default) | Shared. PipeWire gets untouched samples, but resamples if the device runs at another rate. The badge says so. |

Also there: libsoxr resampling, noise-shaped dither (only when samples were
recomputed), ReplayGain with clip protection, a ten-band equalizer, crossfeed
for headphones.

## Build

Needs SDL3, FFmpeg, libsoxr, ALSA, PipeWire, FreeType and fontconfig. On Arch:

    sudo pacman -S --needed base-devel pkgconf sdl3 ffmpeg libsoxr alsa-lib libpipewire freetype2 fontconfig

The fonts are FantasqueSansM Nerd Font (`ttf-fantasque-nerd`) and Cloister
Black when installed, and whatever fontconfig offers otherwise.

    make
    make check      # opens no window and no sound device; needs ffmpeg and python3
    make install    # into ~/.local; PREFIX=/usr/local for elsewhere

## From a terminal, a hotkey or a script

    minstrel play-pause | play | pause | stop | next | prev
    minstrel volume +5          # or -5, or 80
    minstrel seek -10           # or +10, or 90; in seconds
    minstrel shuffle | repeat   # step through the settings
    minstrel simple             # simple player / library
    minstrel status             # one "name value" per line

There is one Minstrel at a time; these talk to it, whether its window is in
sight or not. In Hyprland, for example:

    bind = , XF86AudioPlay, exec, minstrel play-pause

Programs that ask often can do it themselves: write the same words and a
newline to the socket `$XDG_RUNTIME_DIR/minstrel.sock` and read the answer.

F1 in the window lists its keys. Settings are in `~/.config/minstrel`; the
library, the playlists (plain `.m3u8` files) and what was playing in
`~/.local/share/minstrel`. Music files are never written to.

## Source

| | |
| --- | --- |
| `src/decoder.c`, `dsp.c`, `player.c`, `out_*.c` | from the file to the device |
| `src/library.c`, `probe.c`, `playlist.c`, `session.c` | what is known about the music |
| `src/app.c`, `views.c`, `simple.c`, `dialogs.c` | the window: library, simple player, dialogs |
| `src/ui.c`, `font.c`, `art.c` | widgets, text and covers |
| `src/remote.c` | commands from outside |

The window can be driven by a script and drawn without a screen, which is how
`tests/` checks it: see `--script` in `src/main.c`.

## Licence

GPL v2 or later. The signal chain follows the one written for
[cmusplus](https://github.com/Maka8295/cmusplus).
