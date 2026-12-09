# Headless picture of the program

`headless_shot.sh` builds a private copy of the program with a screenshot hook, runs it with no screen (SDL dummy video, dummy
audio, software renderer) and saves a picture of one tab. It is for checking a layout change where there is no display, such as a
cloud workspace or a CI job. The repo itself is never changed: the hook is added to the copy only.

```
tools/headless/headless_shot.sh [out.png]
TAB=9 SETGROUP=4 WIN_W=1366 WIN_H=740 tools/headless/headless_shot.sh settings-input.png
```

Needs: `cmake`, `ninja`, `g++`, `git` (for SDL2), `python3` (and Pillow for a `.png`; without it a `.bmp` is written). The first
run builds SDL2 2.30.10 from GitHub under `$WORK/deps` (a few minutes, no root needed; set `SDL_PREFIX` to use an SDL2 you have).
The program itself builds in about 1.5 minutes. The other settings (`TAB`, `SETGROUP`, window size, frame) are listed at the top of
the script.

What it is not:
- The software renderer draws a little differently from OpenGL (anti-aliasing, fonts), so look at layout, not at pixels.
- Without the ALSA development files a stand-in `RtMidi.h` with no ports is used, so the MIDI page shows but no device is real.
- There is no sound and no real window: nothing here tests audio, timing or input.
- The script stops with an error when the main loop's `SDL_RenderPresent` line changes (the hook is placed there).
