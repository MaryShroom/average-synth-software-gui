# Average Synth Software (GUI)

A Linux synthesizer, sampler and note recorder. Play it with the computer keyboard, the mouse, the on-screen piano or a MIDI keyboard, record what you play into 16 channels (plus two audio channels), edit the notes in a piano roll or drum grid, shape pitch bend, modulation, sustain, volume, pan, breath and more on a Control graph, play SoundFonts or your own samples, add effects, and save the result as a project, a `.mid` file or an audio file.

Current version: **0.10.0** (see [CHANGELOG.md](CHANGELOG.md)).

Built with SDL2 (window and input), Dear ImGui (interface), TinySoundFont and our own WASTE player (SoundFont rendering), RtMidi (MIDI keyboards) and miniaudio (audio output).

**Want to try it?** Download the latest build or source from the [Releases page](https://github.com/MaryShroom/average-synth-software-gui/releases/latest). Build steps are below.

## Features

**Playing and recording**
- Play with the computer keyboard (press and release), the mouse, the on-screen piano, a MIDI keyboard (with MIDI learn) or the Numpad performance pads (drum notes, actions, or your own WAV / FLAC / MP3 samples with one-shot, hold and loop modes).
- 16 channels, each with its own instrument, volume, pan, velocity, transpose, tune, expression, breath, mute, solo, sustain, mono, and portamento / legato glide (both sound engines). Channel presets and mixer presets (with factory presets) save and load a whole channel or the whole mixer.
- MIDI keyboards and controllers: notes, pitch bend, mod wheel, sustain and sostenuto pedals, 14-bit controllers (coarse + fine CC), balance, breath, portamento (CC 5 / 37 / 65 / 84), legato (CC 68), reset all controllers (CC 121), and MIDI learn for the program's own controls. Settings > MIDI also has: Follow the MIDI channel (a note on MIDI channel n plays channel n), a timeout that lets go of a key held for too long (for a keyboard that loses a note-off), GM / GS / XG system-on messages that reset the synth, a message log that shows what the keyboard sends, and a second port for controllers that send their transport buttons and knob banks on a port of their own (listed in the log only for now).
- Record the sound of one other program (browser, player ...) into a Rec channel: pick it in the Rec input list (PipeWire: needs `pw-dump`, `pw-record`, `pw-link` plus `pactl`; PulseAudio: `pactl` and `parec`; packages `pipewire-bin` and `pulseaudio-utils` on Debian / Ubuntu).
- Record notes and controllers (pitch bend, modulation, sustain, volume, pan, breath, portamento and more) with a metronome, tempo changes, several time signatures in one song, a loop region with overdub, tap tempo with a live tempo suggestion, and latency compensation.
- **Audio channels Rec 1 / Rec 2** record a microphone, a line-in or one program's sound together with the notes; the takes play with the song and are saved with the project.

**Editing**
- **Piano roll** and **drum grid**: snap, select, copy / cut / paste, repeat, quantize, ghost notes, undo / redo, and a control strip with a tempo lane under the roll.
- **Rack**: an FL Studio style step grid for all 16 channels, with a fold-out row per drum.
- **Control tab**: draw controller lanes (bend, mod, sustain, volume, expression, pan, the sound controllers, breath, portamento and glide time, legato) and the song's tempo as graphs, with Line, Sine, Triangle, Saw, Ramp, Square and Random shapes. Eight **custom CC lanes** per channel can be given any free CC number (optionally 14 bit) and a target: an aux send or level, a sound knob (Bright, Resonance, Release, Attack), SF send, Gain or Tune.
- **Channels** previews, a **Mixer** with 16 strips and a master strip (in a small window: one strip at a time, picked in a row of buttons on top; the faders of strips in the same link group A to D move together by the same number of dB), and a **view bar** to scroll and zoom the whole song. Playhead follow: Page, Smooth or Off.

**Sound**
- **CLAP effect plugins**: an aux bus can run a CLAP effect (Effects tab, type "Plugin"). Plugins are not bundled; see [PLUGINS.md](PLUGINS.md) for where they are found, what works and what was tested.
- **`fm80s.sf3`**: an 80s synthesizer General MIDI soundfont made from scratch by FM synthesis (a full and a lite size), with its own drum kits (80s, Power, Room, TR-808, SFX), built by the Python tools in `tools/fmsf`. It is not needed to run the program: the bundled `TimGM6mb.sf2` is the fallback.
- A per-channel **1-SHOT** switch (Mixer > Sound): letting go of a key does not cut a sound that does not loop, for sound effects and a soundboard.
- SoundFont (`.sf2`, `.sf3`) playback with a searchable instrument list; each channel remembers its instrument across soundfonts. A Sound panel per channel (Bright, Resonance, Release, Attack, BR TONE: breath darkens the sound) and a choice of two engines (WASTE or TinySoundFont).
- **Sampler tab**: a channel can play sounds of your own instead of a soundfont: up to 128 sounds per channel with key ranges, velocity layers, root key, fine tune, key scale, loop points, envelope, filter and pitch envelope, Pitch / Shift (smooth) modes with formant keeping, recording a sound from Rec 1 / Rec 2, and import of a SoundFont instrument (or export as `.sf2`).
- **Performance pads** (Numpad, three banks): drum notes, actions, or your own samples (one-shot, hold, loop, beat / bar sync, sends to the aux buses). Pad hits are recorded in the Pads channel and play with the song. A project saves the pad layout when it has pad hits or when the layout is not the default, so the pads and their samples move with the project and its package. A sample can be named by file name only: it is then looked for in `~/AverageSynthSoftware/samples`.
- **Effects** tab: four aux buses, each a reverb, chorus, delay, flanger, phaser, tremolo, drive, filter, compressor, bitcrusher, ring modulator, stereo widener, gate, tape saturator, pitch shifter, auto-wah, multi-tap delay, tilt filter, stereo ensemble, beat repeat, lo-fi / vinyl or reverse / shimmer, or a CLAP plugin (an amount per channel, set on its Mixer strip, pre or post fader).
- **Equalizer** tab: a parametric equalizer with a draggable curve, for the master output or for one channel on its own (both with a live spectrum) (off until switched on; the Mixer strip has an EQ bar that lights while it is on). Presets work for both.
- **Vocoder** unit under the four aux buses: a voice (a Rec channel) shapes a carrier (a channel, a saw, a pulse, whisper noise or its own synth) with a band display; pitch Keys / Voice / Snap, glide, level.
- Granular aux effect, and a **Visual** tab: spectrum, oscilloscope, waveform history, spectrogram, loudness history (BS.1770 / EBU R128) and phase meter.
- Master volume in dB with a safety limiter, level meters, and a GM or linear velocity response.

**Files**
- Projects (`.asproj`, optionally with the soundfont copied beside it; older files still open), packages (project, soundfont and samples in one zip), MIDI import / export (14-bit controller pairs included; the soft and sostenuto pedals, key pressure and bend range changes of a file are applied on import), and `.wav` / `.flac` / `.mp3` / `.ogg` export (16 / 24-bit, or 32-bit float for .wav, optional normalize, 44.1 / 48 / 88.2 / 96 kHz, silence before and after the song).
- Unsaved-changes warnings and crash recovery from a hidden autosave.

**Interface**
- SVG icons, smooth system font (a font per theme, your own .ttf files allowed, a text size per theme), UI scale 75% to 200%, render driver choice, its own title bar (the window manager's frame can be switched on), a one-line hint bar, and the `F1` help window with every key and mouse gesture.
- Low CPU use (redraws on input only; Power save and Keep CPU awake settings), single-instance guard.

Details of each feature are in the tooltips and the `F1` help window; every change is listed in [CHANGELOG.md](CHANGELOG.md).

## System requirements

These come from the machines the program was tested on (the playing test was Megalovania: 16 channels, 14 FluidR3 instruments, all four aux buses at full send):

| | PC B (the slowest tested) | PC A |
|---|---|---|
| CPU | Intel Core i5-2320 (4 cores, 3.0 - 3.3 GHz, 2011) | Ryzen 7 5700X3D |
| RAM | 6 GB DDR3 | 32 GB |
| Graphics | Radeon HD 5450 class (Mesa, OpenGL), 1366x768, 60 fps | RX 5700 XT, 1080p, 240 fps |
| System | Ubuntu 24.04 (PipeWire, X11) | CachyOS (PulseAudio API) |
| Audio load at buffer 256 | DSP about 40-50%, peak 60-65%, no stalls | DSP peak 25-28%, no late blocks |
| Export of the 2 min 36 s song to .wav | about 46 s | about 40 s |

- **CPU:** a 4-core CPU of about 3 GHz (Intel Core i5-2320 class or better) plays the heaviest test with about a third of the time to spare. Slower CPUs were not tested: raise the audio buffer, or use a lighter soundfont.
- **RAM:** about 250 MB with FluidR3_GM.sf2, about 145 MB with Low memory mode (Settings). The 6 GB machine had plenty to spare.
- **Graphics:** any OpenGL-capable GPU with the Mesa or a vendor driver; the old Radeon HD 5450 is enough. A frame-rate limit (V-Sync 60) keeps the CPU use of the window low.
- **Sound:** ALSA, PulseAudio or PipeWire (through its PulseAudio support). Recording the sound of one program needs `pactl` plus `parec` (PulseAudio), or `pw-dump`, `pw-record` and `pw-link` (PipeWire).
- **Recording while playing** (a program captured and a song with four sends at 100) used less DSP than the song alone on the PC B and had no late blocks at buffer 128.
- **Late blocks:** on the PC B 1 - 2 late blocks were counted in the second half of the heaviest test, where almost every channel plays at once. They happened at random moments (not at the start of playback), and no glitch was heard. On a CPU like this one use buffer 256. If the governor is `schedutil` or `powersave`, the best fix is the `performance` governor (Settings > Refresh rate has a button that copies the command): one song gave 988 stalls on schedutil, 191 with Keep CPU awake on all cores and 20 with `performance`.

## Dependencies & Prerequisites

You need a C++17 compiler, CMake and the SDL2 development library. For MIDI keyboard input also the ALSA development files (`libasound2-dev` on Debian / Ubuntu, `alsa-lib-devel` on Fedora, `alsa-lib` on Arch; optional: without them the program builds, just without MIDI input). Optional at run time: `libmp3lame` and `libvorbisenc` for `.mp3` / `.ogg` export. `miniaudio`, `stb_vorbis`, `Dear ImGui`, `nanosvg`, the CLAP headers and `RtMidi` are fetched by CMake during configuration, so the first build needs internet access. TinySoundFont is part of the sources (`src/audio/tsf.h`, a patched copy).

### Ubuntu / Debian
```bash
sudo apt update
sudo apt install build-essential cmake libsdl2-dev libasound2-dev libx11-dev
```

### Fedora / RHEL
```bash
sudo dnf groupinstall "Development Tools"
sudo dnf install cmake SDL2-devel alsa-lib-devel libX11-devel
```

### Arch
```bash
sudo pacman -S base-devel cmake sdl2 alsa-lib libx11
```

`libx11` (the X11 development files) is only used for the windows of CLAP plugins; the program builds without it, but plugins that can only draw inside a host window (Surge XT) then have no Window button. It is usually installed together with SDL anyway.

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
- System folders are searched first (`/usr/share/sounds/sf2`, `/usr/share/soundfonts`, `/usr/local/share/soundfonts`), then a `soundfonts` folder next to the source files (an older `sf2` folder is still searched if you have one). Drop your own `.sf2` / `.sf3` files there.
- Everything found appears in the soundfont dropdown.
- With no argument, the first one found is loaded.
- If none is found, the bundled `TimGM6mb.sf2` is used.

### Files the program creates
- `~/AverageSynthSoftware/`: default project folder, plus the hidden `.unsaved.autosave`, `.lock` and `.raise` files. Inside it: `samples/` (pad and Sampler sounds, recorded takes) and `pads/` (pad presets).
- `~/.config/average-synth-software/settings.conf`: your settings (respects `XDG_CONFIG_HOME`), with `chpresets/` and `mixpresets/` beside it for your channel and mixer presets.

## Controls

The window must have focus to receive the keyboard. The `F1` window shows the whole keyboard, the piano roll shortcuts (hold `Ctrl`) and the mouse gestures.

| Key(s) | Action |
| :--- | :--- |
| `A` `W` `S` `E` `D` `F` `T` `G` `Y` `H` `U` `J` `K` `O` `L` `P` `;` | Piano keys (C4 upward at octave 0) |
| `Z` / `X` | Octave down / up (-5 to +5) |
| `Enter` or `F5` | Play / Pause |
| `Backspace` or `F6` | Stop (back to the start position) |
| `R` or `F7` | Record / stop recording |
| `F8` | Tap tempo (the same as the Tap button: the tapped tempo shows on the Use button, and clicking Use sets the starting tempo, or while the song plays writes a tempo change from the next beat on; not while recording). A MIDI control can tap too: Settings > MIDI > Controls > Tap tempo > Learn |
| `Left` / `Right` | Previous / next instrument on the selected channel |
| `Up` / `Down` | Next / previous soundfont |
| `F11` | Fullscreen: the window takes the whole screen; press again to go back |
| `[` / `]` | Previous / next channel (1 goes round to 16 and back) |
| `-` / `=` | Master volume down / up (1 dB) |
| `M` | Master mute / unmute |
| `Numpad 1`-`9` / `Numpad 0` | Performance pads / next pad bank |
| `Tab` | Turn the computer-keyboard piano keys on / off |
| `Space` | Sustain pedal |
| `Esc` | Panic (stop all sound) |
| `F1` | Show / hide the help window |

In the piano roll and the Control tab: `Ctrl+Z` undo, `Ctrl+Shift+Z` / `Ctrl+Y` redo; in the piano roll also `Ctrl+C` / `Ctrl+X` / `Ctrl+V` copy / cut / paste, `Ctrl+A` / `Ctrl+D` select all / none and `Delete` remove the selected notes. Double-click a slider or knob to reset it; `Ctrl`+click a slider to type a value; `Ctrl`+wheel zooms the roll and the Control tab.

<details>
<summary><b>Project structure</b> (source files)</summary>

| File | Purpose |
| :--- | :--- |
| `src/app/synth_gui.cpp` | Start-up, window, main loop, quit handling |
| `src/audio/synth.h` / `src/audio/synth.cpp` | Channels, notes, instruments, volume, recording and playback state, loop region |
| `src/audio/audio.h` / `src/audio/audio.cpp` | soundfont instances, miniaudio device, audio callback, soundfont key and sample names |
| `src/audio/waste.h` / `src/audio/waste.cpp` | WASTE, our own soundfont player (also wraps TinySoundFont as the alternative engine) |
| `src/audio/tsf.h` | TinySoundFont, MIT, our patched copy (reads the soundfont's reverb / chorus sends and modulators); the only place that parses the soundfont file |
| `src/app/soundfonts.h` / `src/app/soundfonts.cpp` | Finding and loading `.sf2` files |
| `src/app/input.h` / `src/app/input.cpp` | Computer keyboard to notes and shortcuts |
| `src/ui/ui.h` / `src/ui/ui.cpp` | The window's frame: `draw_ui`, start-up screen, loading box, custom title bar |
| `src/ui/ui_internal.h` | What the `ui_*.cpp` files share (types, shared state, function declarations) |
| `src/ui/ui_common.cpp` | Shared drawing: level bars, playhead follow, icon buttons, view bar, ruler, loop band, markers |
| `src/ui/ui_channels.cpp` | Channels tab and Notes tab |
| `src/ui/ui_roll.cpp` | Piano Roll, velocity lane |
| `src/ui/ui_control.cpp` | Control tab, controller lanes, tempo points |
| `src/ui/ui_mixer.cpp` / `src/ui/ui_rack.cpp` / `src/ui/ui_pads.cpp` / `src/ui/ui_sampler.cpp` | Mixer, Rack, Pads and Sampler tabs |
| `src/audio/sampinst.h` | The sample instrument: one sound played on the keys (root key, loop, envelope), header-only, tested on its own |
| `src/ui/ui_effects.cpp` / `src/ui/ui_settings.cpp` | Effects (aux buses, equalizer) and Settings tabs |
| `src/ui/ui_visual.cpp` | The Visual tab: spectrum, oscilloscope, waveform history, spectrogram, loudness history, phase meter |
| `src/audio/loudness.h` | Loudness maths (BS.1770 / EBU R128): momentary, short-term and gated integrated loudness from 100 ms blocks; header-only |
| `src/ui/ui_project.cpp` | Project tab, file dialogs, export and import boxes, toast |
| `src/ui/ctl_edit.h` | Editing a controller lane: erase, put, replace, on/off bars and the shape generators |
| `src/io/export_audio.h` / `src/io/export_audio.cpp` | Export .wav / .flac / .mp3 / .ogg: offline renderer on a background thread, WAV writer |
| `src/io/lossy.h` | MP3 and Ogg Vorbis writers: loads libmp3lame / libvorbisenc from the system when first used (no build dependency; header-only) |
| `src/app/notenames.h` | How a note is written everywhere (C4 / Do4 / 60, middle C, sharps or flats) and the custom note names; header-only |
| `src/audio/timesig.h` | The time-signature map (which signature is in force where; bars, beats and ticks); header-only |
| `src/io/flacenc.h` | A small FLAC encoder (16 / 24 bit stereo, LPC and Rice coding, MD5, tags; header-only) |
| `src/audio/limiter.h` | The master safety limiter (look-ahead, header-only) |
| `src/audio/resample.h` | Sample-rate conversion for the .wav export (header-only) |
| `src/audio/underrun.h` | Detects real audio underruns for the status bar's stalls counter (header-only) |
| `src/audio/fx.h` | Reverb, chorus, delay, equalizer and spectrum analysis (header-only) |
| `src/io/package.h` / `src/io/zipstore.h` / `src/io/padsio.h` | Export / Import package: a store-only .zip writer and reader, the pad layout as text lines, and the background job that makes and opens a package (header-only) |
| `src/io/padpreset.h` | Pads presets: pad layouts saved in ~/AverageSynthSoftware/pads (header-only) |
| `src/io/samplefolder.h` | The samples folder (`~/AverageSynthSoftware/samples`): copies a sample there in the background, with progress and cancel; a bare file name means a file of this folder (header-only) |
| `src/io/eqpreset.h` | Equalizer presets: the built-in ones, the text format, the preset folder, save / load / import / export (header-only) |
| `src/ui/help.h` / `src/ui/help.cpp` | The keyboard and mouse help window |
| `src/ui/frame.h` | The window frame: globals shared by the window code and the custom title bar (hit test, bar size) |
| `src/io/midi_import.h` / `src/io/midi_import.cpp` | Reading a Standard MIDI File: the parser (header, testable on its own) and applying it to the song |
| `src/audio/pads.h` | Performance pads: the pad data (drum notes, actions and samples), the default General MIDI template, the names |
| `src/audio/sampler.h` | Sample playback for the pads (one-shot, hold, loop, beat / bar start; header-only) |
| `src/ui/hint.h` | The one-line hint for whatever the pointer is over (shown in the footer) |
| `src/ui/piano.h` / `src/ui/piano.cpp` | On-screen piano |
| `src/ui/theme.h` / `src/ui/theme.cpp` | Colour themes: the table of every themable colour, the theme files (`themes/*.theme`), the built in themes, the channel colours and the ImGui style |
| `src/io/project.h` / `src/io/project.cpp` | `.asproj` save/load (named, versioned format), MIDI export, dirty tracking, autosave |
| `src/audio/clap_host.h` / `src/audio/clap_host.cpp` | Hosting of CLAP effect plugins (the "Plugin" aux effect type): scanning, loading, processing, parameters, state |
| `src/io/midi_in.h` / `src/io/midi_in.cpp` | MIDI keyboard input (RtMidi): the device list, a queue between RtMidi's thread and the GUI, and what each message does |
| `src/ui/icons.h` / `src/ui/icons.cpp` | The button icons: the `icons/*.svg` files (compiled in by CMake) drawn with nanosvg into one texture at the UI scale |
| `src/ui/uifont.h` / `src/ui/uifont.cpp` | The interface font: finds a system font for Smooth text (built-in font as fallback) and builds the font atlas |
| `src/app/prefs.h` / `src/app/prefs.cpp` | Saved settings (`~/.config/average-synth-software/settings.conf`) |
| `src/app/instance.h` / `src/app/instance.cpp` | Single-instance guard |
| `src/app/version.h` | The name and version shown on the splash screen (the version comes from CMakeLists.txt) |
| `src/app/mixlink.h` | The mixer's fader link groups (A to D): which strips move together |
| `src/app/stats.h` | CPU, memory and FPS readout |
| `src/ui/knob.h` / `src/ui/toggle.h` / `src/ui/xypad.h` / `src/audio/bendmod.h` | Custom ImGui widgets: knob, glowing on/off switch, bend/mod pad, and the four bend/mod control looks |
| `src/ui/imfilebrowser.h` | File dialog for Dear ImGui |
| `src/app/cpu_awake.h` / `src/app/cpu_awake.cpp` | "Keep CPU awake": a low-priority helper thread that stops the frequency governor from clocking the cores down |
| `src/audio/audiotrack.h` | Playback of recorded audio takes on the song clock (header-only) |
| `src/audio/capture.h` / `src/audio/capture.cpp` / `src/audio/capture_prog.h` | Audio input: capture devices and the sound of one program (PulseAudio / PipeWire) |
| `src/io/audiorec.h` / `src/io/audiorec.cpp` | The audio channels Rec 1 / Rec 2: arming, recording takes beside the MIDI, what a project keeps of them |
| `src/audio/fx_more.h` | The extra aux effects (flanger, phaser, tremolo, drive, filter, compressor ... shimmer) behind one description table |
| `src/audio/tempo_detect.h` | Guesses the tempo from the notes you play by hand (the Use / Tap helper) |
| `src/io/chpreset.h` / `src/io/mixpreset.h` / `src/io/factory_presets.h` / `src/ui/preset_ui.h` | Channel and mixer presets: the text formats, the built-in factory presets and the shared preset list |
| `src/io/sf2read.h` / `src/io/sf2write.h` | Reading one SoundFont instrument as sampler sounds, and writing a sampler instrument as `.sf2` (header-only) |
| `src/ui/ui_takes.cpp` | The audio takes lanes (Rec 1 / Rec 2) |
| `src/ui/draw_data.h` | Draws ImGui's draw data with the SDL renderer using far fewer SDL calls (faster with Vulkan / sdl2-compat) |

</details>

## Tools

Helpers that are not part of the program (`tools/`):

| Folder / file | Purpose |
| :--- | :--- |
| `tools/fmsf/` | Makes the `fm80s.sf3` soundfont from FM patches (Python, numpy, scipy). See `tools/fmsf/README.md`. |
| `tools/headless/` | `headless_shot.sh` takes a picture of a tab with no screen, to check a layout change on a machine with no display. |
| `tools/midi_stress.py` | Sends a known number of MIDI messages to the program through a virtual port, to compare with what it counted (finds out whether a missing note-off happens before or after the computer). |
| `tools/clap_test/` | `test_effect.c`, a tiny CLAP effect (gain and low-pass) for trying the plugin host. |
| `tools/capture_test.cpp` | A small program that tries the audio input on its own (no synth, no window). |

## Credits & Links

This project is built on these open-source libraries and resources:

| Component | Used for | Link |
| :--- | :--- | :--- |
| SDL2 | Window and keyboard/mouse input | https://github.com/libsdl-org/SDL |
| Dear ImGui (v1.91.9) | User interface | https://github.com/ocornut/imgui |
| TinySoundFont | SoundFont (`.sf2` / `.sf3`) loading, and the alternative sound engine; a patched copy is in `src/audio/tsf.h` | https://github.com/schellingb/TinySoundFont |
| stb_vorbis | Ogg Vorbis decoding for compressed `.sf3` SoundFonts (public domain / MIT) | https://github.com/nothings/stb |
| miniaudio | Audio output | https://github.com/mackron/miniaudio |
| imgui-filebrowser (`imfilebrowser.h`) | File open/save dialog | https://github.com/AirGuanZ/imgui-filebrowser |
| nanosvg | Drawing the SVG icons | https://github.com/memononen/nanosvg |
| RtMidi | MIDI keyboard input | https://github.com/thestk/rtmidi |
| CLAP headers | hosting CLAP effect plugins | https://github.com/free-audio/clap |
| TimGM6mb.sf2 | Bundled fallback SoundFont | https://packages.debian.org/timgm6mb-soundfont |

Drop any `.sf2` or `.sf3` file into the `soundfonts` folder (or a system soundfont folder) and it shows up in the dropdown. On Debian/Ubuntu, `sudo apt install fluid-soundfont-gm` installs a full General MIDI soundfont into `/usr/share/sounds/sf2`.

## License

MIT License, see [LICENSE](LICENSE). Copyright (c) 2026 Average Synth Software contributors.

This licence covers only the code in this repository (and the SoundFont `fm80s.sf3` and the icons, which are our own work).
Third-party components keep their own licences: SDL2, Dear ImGui, miniaudio, TinySoundFont, stb_vorbis, nanosvg, RtMidi, the CLAP headers and
imgui-filebrowser, see [THIRD_PARTY.md](THIRD_PARTY.md) and the texts in [licenses/](licenses/).

The bundled fallback SoundFont `soundfonts/TimGM6mb.sf2` is **GPL-2** (Tim Brechbill, David Bolton), see
`soundfonts/TimGM6mb-LICENSE.txt`. The program only reads it as a data file, it is not part of the program, so it does not
change the licence of the code. If you pass the file on, pass its licence file with it.
