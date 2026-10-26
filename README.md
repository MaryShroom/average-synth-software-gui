# Average Synth Software (GUI)

A small Linux synthesizer and note recorder. Play it with the computer keyboard, the mouse or the on-screen piano, record what you play into 16 channels, edit the notes in a piano roll or drum grid, shape pitch bend, modulation, sustain, volume and pan on a Control graph, and save the result as a project or a `.mid` file.

Built with SDL2 (window and input), Dear ImGui (interface), TinySoundFont (SoundFont rendering) and miniaudio (audio output).

**Want to try it?** Download the latest build or source from the [Releases page](https://github.com/MaryShroom/average-synth-software-gui/releases/latest). Build steps are below.

## Features

- **16 channels**, each with its own instrument, volume, pan, velocity, transpose, tune, mute, solo, sustain and mono/stereo setting.
- **Pitch bend and modulation** on a joystick pad (with a bend range knob), and a **sustain pedal** on `Space`.
- **Controllers are recorded** with the notes: pitch bend, modulation, the sustain pedal and the channel's volume and pan knobs. They play back with the song, are saved in projects and are exported to MIDI. While the song plays, the pad and the knobs follow it.
- **MIDI import and export**: Project tab. Import reads a .mid file (tempo changes, time signature, instruments, controllers; drums on channel 10 go to a kit); export writes one with the same mapping the other way.
- **MIDI keyboard**: pick the keyboard in Settings > MIDI keyboard (it is remembered and connected again when plugged in). Keys play the selected channel with their velocity and are recorded like the computer keyboard; pitch bend and modulation move the channel's Bend / Mod pad (and are recorded in the Control tab), CC 7 sets the channel volume, a sustain pedal (CC 64) the Sustain, and the universal "master volume" SysEx message (what some keyboards' volume sliders send) the master volume. Settings > MIDI keyboard > Controls has MIDI learn: click Learn next to a function (master volume, channel volume, pan, modulation, pitch bend, sustain), then move the knob, slider or wheel you want for it; a control moves one function, and Default / None put it back or free it. The choices are saved. The settings also show the last message received (and a message log), which tells what a slider or knob of the keyboard sends. Building needs the ALSA development files: `libasound2-dev` (Debian / Ubuntu), `alsa-lib-devel` (Fedora) or `alsa-lib` (Arch; on Arch the headers come with the normal package).
- **Rack tab**: a step grid for all 16 channels (one row per channel, one button per step of the shown bar; resolution 1/8, 1/16 or 1/32). Click a step to add or remove a note, drag to paint across steps and rows. The notes are the same ones the Piano Roll shows, with undo. Each row has a pitch box (drag or wheel; Shift = octave); a step that only has notes of other pitches shows a small dot. Louder notes are brighter, and the grid follows the song while it plays. A drum channel has a fold-out arrow: it opens one row per drum of the kit (name and key), each with the same step buttons, so clicking adds or removes that drum's hit; "+ Add a drum" gives a row to another drum.
- **Mixer tab**: 16 vertical channel strips (select, instrument, pan knob, volume fader with level meter and dB readout, Mute and Solo) and the master strip pinned on the left. In a narrow window the channel strips scroll sideways. Every strip carries the channel's knobs: velocity, transpose, tune, bend range, expression (CC 11, a second volume), the bend / mod pad, and Sustain and Mono buttons; "Hide knobs" folds them away for taller faders. Double-click a fader or knob to reset it.
- **Performance pads**: Numpad 1-9 play drum notes or run actions (play, record, metronome, mark loop, ...), Numpad 0 switches between three banks. Programmable in the Pads tab; the default is a General MIDI drum template.
- **Control tab**: one lane of the selected channel as a graph (Velocity, Bend, Mod, Sustain, Volume, Pan; Velocity is one bar per note and uses the notes' undo), plus a Tempo lane for the whole song with a list of the exact tempo points under it. Draw points on the snap grid (Snap Off: one point per pixel, so zooming in draws finer), drag them, erase with the right mouse button; sustain is drawn as bars. Zoom, scroll and playhead are shared with the piano roll, and the tab has its own undo (the tempo has one too).
- **View bar** (Channels, Piano Roll and Control tab): a strip with the whole song and a box for the part on screen. Drag the box to scroll, click to jump, drag its edges to zoom.
- **Shape tools** for the Control tab: Line, Sine, Triangle, Saw, Ramp, Square and Random, with Rate and Depth (fades, vibrato, auto-pan, a pumping sustain pedal).
- **Keyboard help window** (`F1` or the `?` button): the whole keyboard with every key's function; keys light up as you press them, and holding `Ctrl` shows the piano roll shortcuts.
- **Level meters**: per-channel bars in the Channels tab and a master meter with a dB scale and peak readout.
- **SoundFont playback** with a soundfont dropdown and a searchable instrument list. Each channel remembers the instrument it is meant to have (MIDI bank and program), so switching soundfonts keeps your choices: a box lists the instruments a soundfont lacks before you switch, and switching back restores them.
- **Keyboard and mouse playing**: computer keys with press and release, plus a scrollable full-range on-screen piano. With "By height" on, striking lower on a key plays harder.
- **Recording and playback** per channel, with a metronome, a tempo setting and tempo changes inside the song (the Tempo lane in the Control tab: a graph, with a list of exact tempo points under it).
- **Time signature** (the button next to Metronome): 2/4 to 12/8 presets or any 1-16 beats over a 2, 4, 8 or 16 note. The metronome accents the first beat, and bar lines, bar numbers and the MIDI file follow it.
- **Loop region**: right-drag on the ruler to mark it, right-click to clear it, or use the Loop checkbox and the Loop it button. Playback and recording jump back from the end to the start with no gap; notes held across the end are split. Recording in a loop plays back what earlier passes recorded (overdub).
- **Repeat...** copies the selected notes N times, one after another, as real notes (one undo step).
- **Playhead follow** while playing: Page, Smooth or Off, with an adjustable playhead position, and it pauses when you scroll by hand.
- **Master section**: the master volume is in dB, with a Mute and a safety limiter that keeps the output under full scale. Settings has a voice limit per channel with a live voice count.
- **Mouse help**: the F1 window lists the mouse gestures, and a hint line at the bottom of the window explains whatever the pointer is over.
- **UI scale** (75% to 200%, or Auto) for high-resolution and small screens, and the window remembers its size.
- **Smooth text** (Settings > Graphics): the interface uses a smooth system font (DejaVu Sans, Noto Sans, Liberation Sans or Ubuntu, whichever is found first) and falls back to the built-in pixel font when none is installed. It can be switched back at once.
- **Render driver** choice in Settings (Auto uses a GPU driver first; software drawing is available as a fallback), and an experimental custom title bar (Settings > Graphics > Native window frame).
- **Piano roll** with snap (1/4, 1/8, 1/16, 1/32 or off), select, copy, cut, paste, delete, undo/redo, quantize and ghost notes from other channels. Note names are drawn inside the notes, with a thin line showing each note's velocity, and the keys on the left light up while the channel sounds a note. A strip under the roll (checkbox "Control") holds one lane at a time, picked by clicking its name: Velocity shows one bar per note (drag a bar to change it), and Bend, Mod, Sustain, Volume and Pan are a mini Control tab (draw with the pencil, right-drag erases; the same data as the Control tab). In a short window the strip hides to leave room for the roll.
- **Drum grid** for percussion channels. Rows show the instrument's real sounds, named by sample name, then GM drum name, then "Note x".
- **Projects** (`.asproj`) that store the notes, controller data, tempo, soundfont and every channel's settings. Open, Save, Save As and New are available.
- **Unsaved-changes protection**: warnings on New, Open and closing the window, and a hidden autosave file (`~/AverageSynthSoftware/.unsaved.autosave`) that offers to recover your work after a crash.
- **Missing soundfont handling**: a project that needs a soundfont you don't have still opens with the current one, is marked unsaved, and asks before Save replaces the stored name.
- **Audio export** (`.wav`): the whole song rendered offline, 16-bit, 24-bit or 32-bit float, optionally normalized.
- **MIDI export** (`.mid`) with pitch bend, mod, sustain, volume and pan (and the bend range), optionally copying the soundfont next to it. A .mid has no master volume, so a player sets the loudness itself: fluidsynth starts at gain 0.2 (about 14 dB quieter than this program; `fluidsynth -g 1` matches it within about 1.5 dB).
- **Latency compensation** setting for recording.
- **Single instance**: a second copy shows a message instead of starting.
- **Low CPU use**: the window only redraws on input or ten times a second for the readouts, and not at all while minimised. SDL receives keys through window focus, so no `input`/`evdev` group is needed.

## Project Structure

| File | Purpose |
| :--- | :--- |
| `synth_gui.cpp` | Start-up, window, main loop, quit handling |
| `synth.h` / `synth.cpp` | Channels, notes, instruments, volume, recording and playback state, loop region |
| `audio.h` / `audio.cpp` | TinySoundFont instances, miniaudio device, audio callback, soundfont key and sample names |
| `soundfonts.h` / `soundfonts.cpp` | Finding and loading `.sf2` files |
| `input.h` / `input.cpp` | Computer keyboard to notes and shortcuts |
| `ui.h` / `ui.cpp` | All tabs: Channels, Mixer, Rack, Piano Roll, Control, Notes, Pads, Project, Settings |
| `ctl_edit.h` | Editing a controller lane: erase, put, replace, on/off bars and the shape generators |
| `export_audio.h` / `export_audio.cpp` | Export .wav: offline renderer on a background thread, WAV writer |
| `limiter.h` | The master safety limiter (look-ahead, header-only) |
| `help.h` / `help.cpp` | The keyboard and mouse help window |
| `frame.h` | The window frame: globals shared by the window code and the custom title bar (hit test, bar size) |
| `midi_import.h` / `midi_import.cpp` | Reading a Standard MIDI File: the parser (header, testable on its own) and applying it to the song |
| `pads.h` | Performance pads: the pad data (drum notes and actions), the default General MIDI template, the names |
| `hint.h` | The one-line hint for whatever the pointer is over (shown in the footer) |
| `piano.h` / `piano.cpp` | On-screen piano |
| `project.h` / `project.cpp` | `.asproj` save/load (named, versioned format), MIDI export, dirty tracking, autosave |
| `midi_in.h` / `midi_in.cpp` | MIDI keyboard input (RtMidi): the device list, a queue between RtMidi's thread and the GUI, and what each message does |
| `icons.h` / `icons.cpp` | The button icons: the `icons/*.svg` files (compiled in by CMake) drawn with nanosvg into one texture at the UI scale |
| `uifont.h` / `uifont.cpp` | The interface font: finds a system font for Smooth text (built-in font as fallback) and builds the font atlas |
| `prefs.h` / `prefs.cpp` | Saved settings (`~/.config/average-synth-software/settings.conf`) |
| `instance.h` / `instance.cpp` | Single-instance guard |
| `version.h` | The name and version shown on the splash screen (the version comes from CMakeLists.txt) |
| `stats.h` | CPU, memory and FPS readout |
| `knob.h` / `toggle.h` / `xypad.h` | Custom ImGui widgets: knob, glowing on/off switch, bend/mod pad |
| `imfilebrowser.h` | File dialog for Dear ImGui |

## Dependencies & Prerequisites

You need a C++17 compiler, CMake and the SDL2 development library. For MIDI keyboard input also the ALSA development files (`libasound2-dev` on Debian / Ubuntu, `alsa-lib-devel` on Fedora, `alsa-lib` on Arch; optional: without them the program builds, just without MIDI input). `miniaudio`, `TinySoundFont`, `Dear ImGui`, `nanosvg` and `RtMidi` are fetched by CMake during configuration, so the first build needs internet access.

### Ubuntu / Debian
```bash
sudo apt update
sudo apt install build-essential cmake libsdl2-dev libasound2-dev
```

### Fedora / RHEL
```bash
sudo dnf groupinstall "Development Tools"
sudo dnf install cmake SDL2-devel alsa-lib-devel
```

### Arch
```bash
sudo pacman -S base-devel cmake sdl2 alsa-lib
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
| `-` / `=` | Master volume down / up (1 dB) |
| `M` | Master mute / unmute |
| `Numpad 1`-`9` / `Numpad 0` | Performance pads (a drum note or an action) / next pad bank |
| `Tab` | Turn the computer-keyboard piano keys on / off |
| `Space` | Sustain pedal (hold it: released keys keep ringing) |
| `Esc` | Panic (stop all sound) |
| `F1` | Show / hide the keyboard help window |

### Piano roll (when it has focus)

| Key(s) | Action |
| :--- | :--- |
| `Ctrl+Z` | Undo |
| `Ctrl+Shift+Z` / `Ctrl+Y` | Redo |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy / cut / paste |
| `Ctrl+A` / `Ctrl+D` | Select all / deselect |
| `Delete` / `Backspace` | Delete the selected notes |

### Control tab (when it has focus)

| Key(s) | Action |
| :--- | :--- |
| `Ctrl+Z` | Undo (controller edits only; the piano roll keeps its own undo for notes) |
| `Ctrl+Shift+Z` / `Ctrl+Y` | Redo |

### Mouse

- **Piano**: click or drag to play; the wheel scrolls it.
- **Piano roll and drum grid**: click and drag to add, move or resize notes. The snap setting controls the grid.
- **Sliders and knobs**: double-click to reset to the default; Ctrl+click a slider to type a value.
- **Bend / Mod pad**: drag to bend (left/right) and add vibrato (up). Bend springs back on release; double-click resets.
- **Control tab**: left-drag draws with the chosen tool (a click adds a point, drag a point to move it), right-click or right-drag erases, the wheel scrolls sideways, `Ctrl`+wheel zooms, and clicking the ruler sets the start position. For the shape tools, press at the height the wave should be centred on and drag right for its length.
- **Hide/Show**: toggles the piano.

## Credits & Links

This project is built on these open-source libraries and resources:

| Component | Used for | Link |
| :--- | :--- | :--- |
| SDL2 | Window and keyboard/mouse input | https://github.com/libsdl-org/SDL |
| Dear ImGui (v1.91.9) | User interface | https://github.com/ocornut/imgui |
| TinySoundFont | SoundFont (`.sf2`) rendering | https://github.com/schellingb/TinySoundFont |
| miniaudio | Audio output | https://github.com/mackron/miniaudio |
| imgui-filebrowser (`imfilebrowser.h`) | File open/save dialog | https://github.com/AirGuanZ/imgui-filebrowser |
| TimGM6mb.sf2 | Bundled fallback SoundFont | https://packages.debian.org/timgm6mb-soundfont |

Drop any `.sf2` file into the `sf2` folder (or a system soundfont folder) and it shows up in the dropdown. On Debian/Ubuntu, `sudo apt install fluid-soundfont-gm` installs a full General MIDI soundfont into `/usr/share/sounds/sf2`.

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
