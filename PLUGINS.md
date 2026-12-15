# Plugins (CLAP effects)

Average Synth Software can run **CLAP effects** on its aux buses. Open the Effects tab, set an aux bus to the type **Plugin**,
click the plugin picker and choose one. The plugin's output is the aux return, like the built-in reverb, chorus and delay:
the channels send some of themselves to it with the send bars on the Mixer strips.

No plugin is bundled and the program never downloads one. Plugins are not part of this project; each one keeps its own licence.
Only the code that hosts them is ours.

## Where plugins are found

`~/.clap`, `/usr/lib/clap`, `/usr/local/lib/clap`, and the folders in the environment variable `CLAP_PATH` (separated by `:`).
Subfolders are searched two levels deep. The list is made in the background the first time the picker opens, and again with **Scan**: the picker shows "Scanning... n of m files" and fills in. Each file is read by a short helper process (this program started again), so a plugin that crashes or hangs while loading (10 seconds) costs only its own file, which is named in the message at the end. A search box at the top of the list filters it (name, vendor or id; several words must all match).
Only plugins that are audio effects (not instruments) are listed.

## What works

- The plugin's own window, on X11: the **Window** button next to Remove (it shows only for a plugin that has one) opens it, **Close** shuts it. A plugin with a floating window opens it itself; one that can only draw inside a window of the program's (Surge XT) gets a plain separate window made for it, sized to what the plugin asks for, with the window manager's title bar and its close button. This needs the X11 development files when building (`libx11-dev`); without them only plugins with a floating window get the button. It stays above this program's window, and what you change in it moves the sliders here (and the other way round). On Wayland this program runs on XWayland, which has X11, so it works there too; a Wayland session without XWayland has no way to show it.
- Stereo effects (mono ports are handled: the input is mixed to mono, the output is copied to both sides).
- The plugin's parameters as sliders in the aux panel (double-click: back to the default, the tooltip says which). Hidden parameters are not shown; an unused slot a plugin names "-" is an empty row, so the others stay where they are. A parameter that picks an effect or a mode (Surge XT's FX Type) is a slider too; dragging it runs every effect on the way, so click the slider where you want it.
- Plugins that change their effect (Surge XT Effects: FX Type) may take a moment, or a short rise in the DSP load, when the choice changes: the plugin builds the new effect.
- The plugin's saved state and its parameter values are stored in the project (`.asproj`) and loaded again with it.
  A project whose plugin is missing still keeps the plugin's name and state, so saving it again does not lose them.
  That aux is silent until the plugin is installed again.
- The song tempo and position are passed to plugins that follow the tempo.
- The `.wav` / `.flac` / `.mp3` / `.ogg` export runs the plugin too, on its own copy with the same state.
- The plugin's tail is waited for at the end of an export, and when the aux goes quiet while playing.
- Your own presets: the **Presets...** button in the plugin's panel saves the plugin's settings under a name and loads them again, in any project and on any aux that holds that plugin. They are plain text files in `~/.config/average-synth-software/plugin_presets/<plugin id>/` (a preset only shows for its plugin).
- Side-chain: a plugin with a second audio input gets a **Side-chain** list in its panel (None, a channel, Rec 1 / 2, Pads, everything, or what is sent to another aux), also in the export. The source stays in the mix; the plugin only listens to it. Turn the plugin's own side-chain switch on as well (an LSP compressor has one). Inputs after the second get silence.
- Latency compensation: a plugin that delays the sound (a look-ahead limiter) has its latency shown in the panel, and the rest of the mix (the dry sound and the other effects, also in the export) waits as long, so everything lines up (the panel's Compensate box turns it off). The price: what you play is heard that much later while such a plugin is on. The playhead and the recorded-note compensation (Settings > Recording) do not count it.
- MIDI learn for plugin parameters works (right-click a slider); with Settings > MIDI > Soft takeover (on by default) a knob only takes over when it reaches the value.

## What does not work yet

- **The plugin's window inside the main window.** The **Window** button opens a separate window; it never sits inside the main window. Plugins with only a Wayland window, or none, have just the sliders. (A plugin's window needs X11; on Wayland this program runs through XWayland.)
- Parameter automation from the song (the Control tab).
- The plugin's own factory presets (the preset-load extension) are not read; your own presets are (see above).
- LV2 and VST3 plugins (planned).

A plugin runs inside this program. One that crashes takes the program with it; save before trying a new plugin. Plugins are
only loaded when you pick one, or when a project that uses one is opened (and Scan has every file read briefly by a helper process to find its plugins).

## Tips

A send effect should return only the effect: set the plugin's own **dry / wet** (or mix) to 100 % wet, otherwise the dry sound
is added a second time. The aux bus has its own return mute, balance and equalizer.

## Tested plugins

Please add a line when you try one. "Works" means: it loads, the sound is processed, the parameters move it, a saved project
brings it back with the same settings, and the export has it.

| Plugin | Version | Result | Notes |
|---|---|---|---|
| Surge XT Effects (Surge Synth Team) | 1.3.4 | works | loads, processes, saves and loads its state in the project; changing FX Type raises the DSP load for a moment; the other sliders follow the chosen effect; its own window (only an embedded one) opens in a window made by this program, and changes in it and in the sliders follow each other |
| LSP Plugins, CLAP build: Limiter Stereo, Compressor Stereo, Graphic Equalizer x32 Stereo, Latency Meter | 1.2.14 | works | loads, processes, parameters respond; the limiter's look-ahead latency is shown in the panel. Its own window floats; changes in it and in the sliders follow each other. Saving a project and opening it again brings the values back. Export applies the plugins (also Slapback Delay Stereo). With Tempo sync on, LSP delays follow the song tempo (the plugin's own tempo display keeps showing its manual 120 bpm, that is the plugin's display). Side-chain inputs get silence |
| ASS Test Effect (`tools/clap_test/test_effect.c`) | 1.0 | works | gain and low-pass; build it with the command at the top of the file |

## Trying the host with the test plugin

    gcc -shared -fPIC -O2 -I<clap>/include tools/clap_test/test_effect.c -o ~/.clap/ASSTestEffect.clap -lm

(`<clap>` is a checkout of https://github.com/free-audio/clap; CMake fetches the same headers into the build folder.)
