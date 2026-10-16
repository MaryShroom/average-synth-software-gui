# Average Synth Software (GUI)

A small Linux synthesizer and note recorder. Play it with the computer keyboard, the mouse or the on-screen piano, record what you play into 16 channels, edit the notes in a piano roll or drum grid, and save the result as a project or a `.mid` file.

Built with SDL2 (window and input), Dear ImGui (interface), TinySoundFont (SoundFont rendering) and miniaudio (audio output).

## Features

- **16 channels**, each with its own instrument, volume, pan, velocity and mono/stereo setting.
- **SoundFont playback** with a soundfont dropdown and a searchable instrument list.
- **Keyboard and mouse playing**: computer keys with press and release, plus a scrollable full-range on-screen piano. With "By height" on, striking lower on a key plays harder.
- **Recording and playback** per channel, with a metronome, a tempo setting and tempo changes inside the song (Tempo tab).
- **Piano roll** with snap (1/4, 1/8, 1/16, 1/32 or off), select, copy, cut, paste, delete, undo/redo, quantize and ghost notes from other channels. Note names are drawn inside the notes.
- **Drum grid** for percussion channels. Rows show the instrument's real sounds, named by sample name, then GM drum name, then "Note x".
- **Projects** (`.asproj`) that store the notes, tempo, soundfont and every channel's settings. Open, Save, Save As and New are available.
- **Unsaved-changes protection**: warnings on New, Open and quit, and a hidden autosave file (`~/AverageSynthSoftware/.unsaved.autosave`) that offers to recover your work after a crash.
- **Missing soundfont handling**: a project that needs a soundfont you don't have still opens with the current one, is marked unsaved, and asks before Save replaces the stored name.
- **MIDI export** (`.mid`), optionally copying the soundfont next to it.
- **Latency compensation** setting for recording.
- **Single instance**: a second copy shows a message instead of starting.
- **Low CPU use**: the window only redraws on input or ten times a second for the readouts, and not at all while minimized. SDL receives keys through window focus, so no `input`/`evdev` group is needed.

## Project Structure

| File | Purpose |
| :--- | :--- |
| `synth_gui.cpp` | Start-up, window, main loop, quit handling |
| `synth.h` / `synth.cpp` | Channels, notes, instruments, volume, recording and playback state |
| `audio.h` / `audio.cpp` | TinySoundFont instances, miniaudio device, audio callback, soundfont key and sample names |
| `soundfonts.h` / `soundfonts.cpp` | Finding and loading `.sf2` files |
| `input.h` / `input.cpp` | Computer keyboard to notes and shortcuts |
| `ui.h` / `ui.cpp` | All tabs: Channels, Notes, Piano Roll, Tempo, Project, Settings |
| `piano.h` / `piano.cpp` | On-screen piano |
| `project.h` / `project.cpp` | `.asproj` save/load, MIDI export, dirty tracking, autosave |
| `prefs.h` / `prefs.cpp` | Saved settings (`~/.config/average-synth-software/settings.conf`) |
| `instance.h` / `instance.cpp` | Single-instance guard |
| `stats.h` | CPU, memory and FPS readout |
| `imfilebrowser.h` | File dialog for Dear ImGui |

## Dependencies & Prerequisites

You need a C++17 compiler, CMake and the SDL2 development library. `miniaudio`, `TinySoundFont` and `Dear ImGui` are fetched by CMake during configuration, so the first build needs internet access.

### Ubuntu / Debian
```bash
sudo apt update
sudo apt install build-essential cmake libsdl2-dev
```

### Fedora / RHEL
```bash
sudo dnf groupinstall "Development Tools"
sudo dnf install cmake SDL2-devel
```

### Arch
```bash
sudo pacman -S base-devel cmake sdl2
```

## Build Instructions

From the project root:

```bash
mkdir -p build && cd build
cmake ..
make
```

The build type defaults to Release.

## Running the Application

```bash
./build/AverageSynthSoftwareGUI [soundfont path or name fragment]
```

### SoundFont Resolution Rules
- System folders are searched first (`/usr/share/sounds/sf2`, `/usr/share/soundfonts`, `/usr/local/share/soundfonts`), then an `sf2` folder next to the source files. Drop your own `.sf2` files there.
- Everything found appears in the soundfont dropdown.
- With no argument, the first one found is loaded.
- If none is found, the bundled `TimGM6mb.sf2` is used.

### Files the program creates
- `~/AverageSynthSoftware/`: default project folder, plus the hidden `.unsaved.autosave`, `.lock` and `.raise` files.
- `~/.config/average-synth-software/settings.conf`: your settings (respects `XDG_CONFIG_HOME`).

## Controls

The window must have focus to receive the keyboard.

### Keyboard

| Key(s) | Action |
| :--- | :--- |
| `A` `W` `S` `E` `D` `F` `T` `G` `Y` `H` `U` `J` `K` `O` `L` `P` `;` | Piano keys (C4 upward at octave 0) |
| `Z` / `X` | Octave down / up (-5 to +5) |
| `Left` / `Right` | Previous / next instrument on the selected channel |
| `Up` / `Down` | Next / previous soundfont |
| `-` / `=` | Master volume down / up |
| `M` | Mute / unmute |
| `Space` | Panic (stop all sound) |
| `Esc` | Quit (asks first if there are unsaved changes) |

### Piano roll (when it has focus)

| Key(s) | Action |
| :--- | :--- |
| `Ctrl+Z` | Undo |
| `Ctrl+Shift+Z` / `Ctrl+Y` | Redo |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy / cut / paste |
| `Ctrl+A` / `Ctrl+D` | Select all / deselect |
| `Delete` / `Backspace` | Delete the selected notes |

### Mouse

- **Piano**: click or drag to play; the wheel scrolls it.
- **Piano roll and drum grid**: click and drag to add, move or resize notes. The snap setting controls the grid.
- **Sliders**: double-click to reset to the default; Ctrl+click to type a value.
- **Hide/Show**: toggles the piano.

## Credits & Links

This project is built on these open-source libraries and resources:

| Component | Used for | Link |
| :--- | :--- | :--- |
| SDL2 | Window and keyboard/mouse input | https://github.com/libsdl-org/SDL · https://www.libsdl.org |
| Dear ImGui (v1.91.9) | User interface | https://github.com/ocornut/imgui |
| TinySoundFont | SoundFont (`.sf2`) rendering | https://github.com/schellingb/TinySoundFont |
| miniaudio | Audio output | https://github.com/mackron/miniaudio |
| imgui-filebrowser (`imfilebrowser.h`) | File open/save dialog | https://github.com/AirGuanZ/imgui-filebrowser |
| TimGM6mb.sf2 | Bundled fallback SoundFont | https://packages.debian.org/timgm6mb-soundfont |
| 1mgm.sf2 | Bundled fallback SoundFont | https://musical-artifacts.com/artifacts/6620 |

### Find more SoundFonts

Drop any `.sf2` file into the `sf2` folder (or a system soundfont folder) and it shows up in the dropdown.

- Musical Artifacts (community-shared soundfonts): https://musical-artifacts.com/artifacts?formats=sf2
- MuseScore's soundfont page: https://musescore.org/en/handbook/soundfont
- Linux package: `sudo apt install fluid-soundfont-gm` (Debian/Ubuntu) installs a full General MIDI soundfont into `/usr/share/sounds/sf2`, which the app searches automatically.

## License

MIT License

Copyright (c) 2026 Average Synth Software contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

This licence covers only the code in this repository. Third-party components
(SDL2, Dear ImGui, TinySoundFont, miniaudio, imgui-filebrowser) and any
bundled soundfonts keep their own licences.
