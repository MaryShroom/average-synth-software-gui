# Third-party components

Average Synth Software itself is MIT licensed (see [LICENSE](LICENSE)). It uses the components below, each under its
own licence. The full licence texts are in [licenses/](licenses/). If you pass on a built program, pass on this file and
the `licenses` folder with it (most of these licences ask for their notice to travel with the program).

## In the program

| Component | Used for | Licence | Copyright | How it is used |
|---|---|---|---|---|
| [SDL2](https://www.libsdl.org) | window, input, audio device | zlib | Sam Lantinga | system library, linked dynamically (not distributed with the source) |
| [Dear ImGui](https://github.com/ocornut/imgui) v1.91.9 | the whole interface | MIT | Omar Cornut | downloaded at build time, compiled in |
| [miniaudio](https://github.com/mackron/miniaudio) | audio output and capture | MIT-0 or public domain (your choice) | David Reid | downloaded at build time, compiled in |
| [TinySoundFont](https://github.com/schellingb/TinySoundFont) | SoundFont engine, and the base of WASTE | MIT | Bernhard Schelling (based on SFZero by Steve Folta) | our own patched copy, `src/audio/tsf.h` (the licence text stays in the file) |
| [stb_vorbis](https://github.com/nothings/stb) | reads compressed SoundFont 3 (`.sf3`) files | MIT or public domain (your choice) | Sean Barrett | downloaded at build time, compiled in |
| [nanosvg](https://github.com/memononen/nanosvg) | draws the SVG icons | zlib | Mikko Mononen | downloaded at build time, compiled in |
| [RtMidi](https://github.com/thestk/rtmidi) 6.0.0 | MIDI keyboard input (optional, needs ALSA) | MIT-style (with a non-binding request to send modifications upstream) | Gary P. Scavone | downloaded at build time, compiled in; left out when the ALSA development files are missing |
| [CLAP headers](https://github.com/free-audio/clap) 1.2.9 | hosting CLAP effect plugins (headers only, nothing is linked) | MIT | Alexandre BIQUE and the CLAP contributors | downloaded at build time, compiled in; licence text in `licenses/CLAP-LICENSE.txt` |
| [imgui-filebrowser](https://github.com/AirGuanZ/imgui-filebrowser) | file dialogs | MIT | Zhuang Guan (AirGuanZ), 2019-2025 | copied into `src/ui/imfilebrowser.h`; licence text in `licenses/imgui-filebrowser-LICENSE.txt` |

Not distributed, used from the computer where the program runs:

- CLAP plugins (`.clap` files in `~/.clap`, `/usr/lib/clap`, ...): the program loads them when asked to; none is bundled and each keeps its own licence. See [PLUGINS.md](PLUGINS.md).
- ALSA (`libasound2`, LGPL-2.1): linked dynamically by RtMidi and SDL2 when present.
- The interface fonts: the program loads TrueType fonts that are already installed on the computer (DejaVu, Noto, Liberation, Ubuntu, ...); none is bundled.
- `parec`, `pw-record` and `pw-link` (PulseAudio / PipeWire): started as separate programs for the "sound of one application" recording input.

## Data that comes with the project

| File | Licence | Notes |
|---|---|---|
| `soundfonts/TimGM6mb.sf2` | GPL-2, by Tim Brechbill (2004) and David Bolton (2010) | the fallback SoundFont, from the Debian package `timgm6mb-soundfont`; the notice and the licence text are in `soundfonts/TimGM6mb-LICENSE.txt`. The program only reads it as data (separate work, not linked), so the GPL-2 stays with this file and does not change the licence of the code. |
| `icons/*.svg` | MIT (drawn for this project) | |
| `soundfonts/fm80s.sf3` and everything `tools/fmsf` makes | MIT | our own sounds, made from scratch by FM and noise synthesis (sine operators, no recordings, no copied patches) |

## Build tools (not distributed)

`tools/fmsf` needs Python 3 with NumPy and SciPy (both BSD-3-Clause) and, for `.sf3` output, FFmpeg with libvorbis. They are only used to
make the SoundFont; nothing of them is in the program or in the SoundFont files.
