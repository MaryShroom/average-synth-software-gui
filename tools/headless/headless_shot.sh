#!/usr/bin/env bash
# Builds a private copy of the program with a screenshot hook and runs it without a screen (SDL dummy video, dummy audio,
# software renderer), then saves a picture of one tab. For checking a layout change on a machine with no display (a cloud
# workspace, a CI job). Nothing in the repo is changed: the hook is added to the copy only.
#
#   tools/headless/headless_shot.sh [out.png]
#
# Settings through the environment (all optional):
#   WORK        where everything goes (default /tmp/ass-headless)
#   SDL_PREFIX  an installed SDL2 (default: SDL 2.30.10 is cloned from GitHub and built under $WORK/deps, a few minutes, once)
#   TAB         start tab: 0 Channels, 1 Mixer, 2 Effects, 3 Rack, 4 Piano Roll, 5 Control, 6 Notes, 7 Pads, 8 Project, 9 Settings,
#               10 Audio, 11 Sampler (default 9)
#   SETGROUP    the Settings page: 0 General, 1 Display, 2 Audio, 3 Soundfonts, 4 Input (default 4)
#   WIN_W WIN_H window size (default 1366 x 740)
#   FRAMES      the frame to take the picture at (default 40)
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
WORK="${WORK:-/tmp/ass-headless}"
OUT="${1:-$WORK/shot.png}"
TAB="${TAB:-9}"; SETGROUP="${SETGROUP:-4}"; WIN_W="${WIN_W:-1366}"; WIN_H="${WIN_H:-740}"; FRAMES="${FRAMES:-40}"
mkdir -p "$WORK"

# 1. SDL2 (the usual -dev package is often missing where there is no display; building it from source needs no root)
if [ -z "${SDL_PREFIX:-}" ]; then
    SDL_PREFIX="$WORK/deps/sdl-inst"
    if [ ! -f "$SDL_PREFIX/lib/libSDL2.so" ]; then
        mkdir -p "$WORK/deps"
        [ -d "$WORK/deps/sdl-src" ] || git clone -q --depth 1 -b release-2.30.10 https://github.com/libsdl-org/SDL.git "$WORK/deps/sdl-src"
        cmake -S "$WORK/deps/sdl-src" -B "$WORK/deps/sdl-build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$SDL_PREFIX" \
              -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF >/dev/null
        cmake --build "$WORK/deps/sdl-build" -j"$(nproc)" >/dev/null
        cmake --install "$WORK/deps/sdl-build" >/dev/null
    fi
fi

# 2. A copy of the program with the screenshot hook (SDL_RenderReadPixels after FRAMES frames, then exit)
rm -rf "$WORK/src"
mkdir -p "$WORK/src"
(cd "$REPO" && tar --exclude=.git --exclude='*.sf2' --exclude='*.sf3' -cf - .) | tar -xf - -C "$WORK/src"
python3 - "$WORK/src/src/app/synth_gui.cpp" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
a = "        SDL_RenderPresent(renderer);          // paced by FRAME_MS (while the window is resized: by vsync)"
assert s.count(a) == 1, "the main loop's SDL_RenderPresent line changed: update this script"
hook = ('        { static int fr = 0;  if (const char* sp = getenv("ASS_SHOT")) { const char* fn = getenv("ASS_SHOT_FRAMES");  if (++fr == (fn ? atoi(fn) : 40)) {'
        ' int w, h;  SDL_GetRendererOutputSize(renderer, &w, &h);  SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);'
        '  SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch);  SDL_SaveBMP(sf, sp);  SDL_FreeSurface(sf);  exit(0); } } }\n')
open(p, 'w').write(s.replace(a, hook + a))
PY

# 3. Build. Without the ALSA development files the MIDI input is left out of the program, and its Settings page with it:
#    a stand-in RtMidi.h (no ports) keeps that page in the picture.
EXTRA=""
if ! pkg-config --exists alsa 2>/dev/null; then
    mkdir -p "$WORK/stub"
    cat > "$WORK/stub/RtMidi.h" <<'H'
#pragma once
#include <string>
#include <vector>
struct RtMidiError { std::string getMessage() const { return ""; } };
struct RtMidi { enum Api { UNSPECIFIED }; };
struct RtMidiIn : RtMidi {
    typedef void (*Cb)(double, std::vector<unsigned char>*, void*);
    RtMidiIn(Api, std::string) {}
    void ignoreTypes(bool, bool, bool) {}
    unsigned getPortCount() { return 0; }  std::string getPortName(unsigned) { return ""; }
    void openPort(unsigned, std::string) {}  void closePort() {}  bool isPortOpen() { return false; }
    void setCallback(Cb, void* = nullptr) {}  void cancelCallback() {}
};
H
    EXTRA="-DASS_HAVE_MIDI -I$WORK/stub"
fi
cmake -S "$WORK/src" -B "$WORK/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL2_DIR="$SDL_PREFIX/lib/cmake/SDL2" -DCMAKE_CXX_FLAGS="$EXTRA" >/dev/null
cmake --build "$WORK/build" -j"$(nproc)" >/dev/null

# 4. Run: an empty home with a settings file that opens the wanted tab at the wanted size
export HOME="$WORK/home"
rm -rf "$HOME"; mkdir -p "$HOME/.config/average-synth-software"
printf 'start_tab %s\nwin_w %s\nwin_h %s\n' "$TAB" "$WIN_W" "$WIN_H" > "$HOME/.config/average-synth-software/settings.conf"
export LD_LIBRARY_PATH="$SDL_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
BMP="$WORK/shot.bmp"; rm -f "$BMP"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy SDL_RENDER_DRIVER=software SETGROUP="$SETGROUP" ASS_SHOT="$BMP" ASS_SHOT_FRAMES="$FRAMES" \
    timeout 120 "$WORK/build/AverageSynthSoftwareGUI" >/dev/null 2>&1 || true
[ -f "$BMP" ] || { echo "no picture was made (the program did not reach frame $FRAMES)"; exit 1; }
if python3 -c "import PIL" 2>/dev/null; then python3 -c "from PIL import Image; Image.open('$BMP').save('$OUT')"; echo "$OUT"
else cp "$BMP" "${OUT%.png}.bmp"; echo "${OUT%.png}.bmp (install Pillow for a .png)"; fi
