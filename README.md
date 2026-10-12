# Average Synth Software (GUI)

A graphical synthesizer application built using SDL2 for window management and input, Dear ImGui for the user interface, TinySoundFont for SoundFont rendering, and miniaudio for audio output.

## Features

- **Audio Engine**: Powered by TinySoundFont and miniaudio.
- **Multichannel Control**: Supports 16 independent channels, each with individual settings for instrument selection, volume, panning, and velocity.
- **Visual Piano**: Includes a clickable, scrollable on-screen piano keyboard that reacts to mouse position (playing lower on a key triggers higher velocity when "By height" is enabled).
- **Audio Controls**: Mono toggling (both speakers play the same signal) and channel slider resetting (via double-click).
- **Performance Optimized**: The window only redraws during user input or 10 times per second for data readouts (CPU/memory/FPS). The window does not draw at all when minimized. No special system user groups (like `evdev`) are required as SDL2 captures input via window focus.

## Project Structure

- `synth_gui.cpp`: Main application entry point, window management, and the core main loop.
- `synth.h`/`synth.cpp`: Core synthesizer logic handling channels, notes, instruments, and volume.
- `audio.h`/`audio.cpp`: Management of the TinySoundFont instance, miniaudio output device, and the audio callback.
- `soundfonts.h`/`soundfonts.cpp`: Logic for locating and loading `.sf2` files.
- `input.h`/`input.cpp`: Maps computer keyboard input to musical notes and application shortcuts.
- `ui.h`/`ui.cpp`, `piano.h`/`piano.cpp`: Dear ImGui interface implementation and visual piano rendering.
- `stats.h`: Utility for CPU, memory, and FPS readout tracking.

## Dependencies & Prerequisites

The build environment requires a C++ compiler, CMake, and the SDL2 development library. Other core dependencies (`miniaudio`, `TinySoundFont`, and `Dear ImGui`) are automatically fetched by CMake during the build configuration phase.

### Ubuntu / Debian
```bash
sudo apt update
sudo apt install build-essential cmake libsdl2-dev
```

### Fedora / RHEL
```bash
sudo dnf groupinstall "Development Tools"
sudo dnf install cmake sdl2-devel
```

### macOS (via Homebrew)
```bash
brew install cmake sdl2
```

## Build Instructions

Execute the following commands from the project root directory:

```bash
mkdir -p build && cd build
cmake ..
make
```

## Running the Application

Launch the executable from the build directory. You can optionally pass a soundfont path or a name fragment as an argument:

```bash
./build/AverageSynthSoftwareGUI [soundfont path or name fragment]
```

### SoundFont Resolution Rules
- The application searches system folders first, then scans an `sf2` folder located next to the application source files.
- All discovered files are populated into the UI dropdown menu.
- If no argument is provided, the first discovered SoundFont is loaded automatically.
- If no system or local SoundFonts are found, the application falls back to the bundled `TimGM6mb.sf2`.

## Controls

The application window must have active focus to register keyboard shortcuts.

### Keyboard Controls

| Key(s) | Action |
| :--- | :--- |
| `A` `W` `S` `E` `D` `F` `T` `G` `Y` `H` `U` `J` `K` `O` `L` `P` `;` | Piano keys (C4 upward at octave 0) |
| `Z` / `X` | Shift octave down / up (Range: -5 to +5) |
| `Left` / `Right` Arrow | Select previous / next instrument on the active channel |
| `Up` / `Down` Arrow | Select previous / next SoundFont |
| `-` / `=` | Decrease / increase master volume |
| `M` | Mute / unmute audio |
| `Space` | Panic button (Stop all active sounds immediately) |
| `Esc` | Quit application |

### Mouse Controls

- **Piano Interaction**: Click or drag across the on-screen piano to trigger notes. 
- **Piano Scrolling**: Use the mouse wheel to scroll horizontally across the piano keyboard.
- **Interface Toggles**: Use the UI buttons to hide or show the piano display.
- **Slider Shortcuts**: Double-click any channel slider to reset its value to default.

## License

Copyright (c) 2026. All rights reserved.

This software is proprietary and confidential. Unauthorized copying, modification, distribution, or sublicensing of this source code and its compiled binaries, via any medium, is strictly prohibited. The code is provided solely for private, individual evaluation unless explicit written permission is granted by the copyright holder.
