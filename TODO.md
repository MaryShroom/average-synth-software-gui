# TODO

Replaces `todo-list.txt`. `[x]` done, `[ ]` open. Newest decisions are at the top of each section.
Soundfont and app work done so far is listed in [CHANGELOG.md](CHANGELOG.md).

## Open

- [ ] Release 0.10.0 (everything since 0.9.0): the SMK-25 checks are done (see the second port item); the power-off reconnect they found is fixed in the next patch and needs a re-test (`RELEASING.md` is the checklist). Still to do: the changelog tidy-up and rename to `[0.10.0]` (not yet), a clean build on both PCs, build `fm80s.sf3` / `fm80s-lite.sf3` for the release assets. README checked against the program in audio296
- [ ] Plugin effects as an aux effect type, planned for 0.11.0 (0.10.0 is the release of everything since 0.9.0): host CLAP and LV2 effects (CLAP first: MIT headers only, no library to link; LV2 through `lilv`). A new aux type "Plugin" that loads one effect into an Aux 1-4 slot, stereo in / out on the existing aux bus and sends, with a generic panel (a slider per parameter, from the plugin's own list) and the plugin's state saved in the project (and the package). Plan: (1) scan the usual folders (`~/.clap`, `/usr/lib/clap`, `~/.lv2`, `/usr/lib/lv2`) off the audio thread and list them; (2) load and activate off the audio thread, process in the aux callback, report the plugin's latency; (3) parameters and state in the project; (4) a plugin that fails to load, or is missing when a project opens, is skipped with a message (a crash inside a plugin takes the program with it, so load only on request and write the project first). VST3 later or never (a large SDK, C++ vtables, little Linux benefit). Open questions: delay compensation across aux buses, plugin GUIs (generic panel only at first), automation of plugin parameters in the Control tab
- [ ] Performance and the knob: draw the knob arcs as cached images, or without anti-aliasing, and redraw only the changed parts (future version)
- [ ] MIDI second port, log only so far. SMK-25 test (2026-12-10, `midi.log`): the three ports 28:0 (Private) and 28:1 (Master) send every message twice (identical, so open only one of them); 28:2 (SINCO) is a Mackie Control port: Play 94, Stop 93, Record 95 (note on 127 then off, no repeat), pad bank B = notes 96, 97, 91, 92 (pads 1-4: cursor up, cursor down, rewind, fast forward) and 0, 1, 2, 3 (pads 5-8: Rec/Rdy 1-4), always velocity 127 and no aftertouch; knob bank B = pitch bend on MIDI channels 1-8 (value = knob 0-127 x 128 - 8192, so 128 steps) with a touch note 104-111 before each move. Bank A knobs are CC 20-27 on MIDI channel 1, the pads of bank A are notes 36-43 on channel 10 with channel aftertouch, the keys have no aftertouch, the mod stripe is CC 1, the pitch stripe pitch bend on channel 1. Every note-on had its note-off in all 24 rows (999 / 999 on each keys port, 238 / 238 on SINCO). Done: Play / Stop / Record (notes 94 / 93 / 95) and knob bank B as the volume of channels 1-8, all mappable in Settings > MIDI. Not done: Rewind (91) to the start, the other Mackie buttons, pads of bank B (a knob that starts elsewhere makes the first move jump)
- [ ] Vulkan render driver: 91 fps against about 450 for OpenGL on PC A (1080p, Mixer tab, after the audio173 batching); find why (a texture upload or sync per frame?) and decide whether the software-renderer glitches (anti-aliasing) are worth fixing. OpenGL / OpenGL ES stay the default
- [ ] MIDI import / export gaps, what is left: CC 126 / 127 (mono / poly), CC 64 half-pedal (the engines only know pedal on / off, down from 64), CC 76-78 vibrato settings, CC 92-95 are not read from files (91 / 93 are); export checked in audio292 (round trip is clean; sostenuto and soft pedal are written as note lengths and velocities, no CC 66 / 67)
- [ ] Program capture: the PulseAudio path (`parec`) is tested only against fake tools; PipeWire (`pw-record`) is tested on Ubuntu 24.04 on both PCs
- [ ] Minor bugs and issues, one by one (you list them); listen to more MIDI and project files and report instruments that sound off (render channel by channel against FluidR3_GM)
- [ ] App preferences: add options together with the feature that needs them (ongoing)

## Later

- [ ] Move pads fully into projects: the samples folder next to the project (`<project folder>/samples/`)
- [ ] More aux effect types (no candidates left; you pick if more are wanted): formant-preserving shifting would be the next step of the pitch shifter
- [ ] Sampler: everything planned is done (see CHANGELOG.md); add ideas here
- [ ] Use the `up.svg` arrow somewhere (it is drawn by `draw_arrow(ARROW_UP)` but no panel uses it)
- [ ] MIDI import of format 2 files (not planned; the importer says "MIDI format 2 ... is not supported")
- [ ] Goblin (GM 101): a slow-swell sample like FluidR3's (closed for now)
- [ ] Seashore (GM 122): FluidR3's random wave pattern (closed for now)
- [ ] 808 kit keys 70 (maracas, at the clip limit), 73 and 76 (2-3 dB loud) (closed for now)
- [ ] Very short pad and string notes are louder than FluidR3's because pads are fitted on held notes (closed for now)

## Done: app
- [x] DSP idle spike (audio110 / 111): no spike seen on PC A (Ryzen) or PC B (Intel) since; closed 2026-12-09, reopen if the DSP bar jumps again with nothing armed (read its tooltip)
- [x] `icons/knob.svg`: the file in the repo is the final knob drawing (confirmed 2026-12-09)
- [x] PC B late blocks (schedutil): Keep CPU awake was tested on PC B (see the CHANGELOG, Cores choice): one song gave 988 stalls on schedutil, 191 with Keep CPU awake at 100 % on all cores, 20 with the governor on performance. It helps only part of the way; the governor on performance is the fix (Settings > Refresh rate has the copy-command button). Closed 2026-12-09
- [x] MIDI: lost note-offs (about 1-3% on dense chords) on the Worlde KS49C-A: closed 2026-12-09 as the keyboard itself, not the program. The program and the Linux MIDI path lost nothing (`tools/midi_stress.py`: 4000 messages/s, a 20000 message burst), the loss stayed on two USB ports and through a phone with an OTG hub, and an M-Vave SMK-25 on the front USB port lost none (Smart Chord, aftertouch, normal playing)
- [x] MIDI import: soft pedal and sostenuto applied to the notes, key pressure as channel pressure, bend range changes inside a song (audio290)

- [x] Own soundfont player WASTE (velocity curve, controllers, modulators, reverb and chorus sends), TinySoundFont kept as the second engine
- [x] Aux sends and returns: four aux buses (reverb, chorus, delay and more), per-channel sends, return EQ, tempo sync, fold-out panels with on / off and Mute per aux, Vocoder unit
- [x] Adjustable metronome: time signature menu (2/4 to 12/8 and custom, up to 32 beats per bar, denominators 1 to 32), changes from a chosen bar, several signatures in one song, metronome sounds
- [x] Tempo changes inside a song, tap tempo, playhead follow (Page, Smooth, Off) with an adjustable playhead position
- [x] Rec 1 and Rec 2 audio channels: takes with waveform lanes, cutting, Mixer strips with M and S, Audio arm button, latency compensation, program-output bounce, "Sound of one application" capture
- [x] Performance pads (Numpad, three banks): notes, actions, samples (one-shot, hold, loop, beat / bar sync), pad hits recorded in the Pads channel, saved in the project together with the layout when hits exist, carried by package export with their samples
- [x] The pad layout is saved in the project whenever it is not the default, with or without pad hits (audio289)
- [x] Rack (step grid for all 16 channels), piano roll and drum grid, Control tab with lanes and custom CC lanes, Mixer with linked faders
- [x] MIDI import (format 0 and 1) and export (14-bit pairs, tempo map, reverb / chorus sends), live MIDI input with MIDI learn, stuck-note timeout, GM / GS / XG system-on reset
- [x] Sampler tab, projects and packages, WAV / FLAC / MP3 / OGG export, autosave and crash recovery
- [x] Visual tab: spectrum, scope, spectrogram, loudness (true peak in dBTP), phase meter, Source box for one channel
- [x] Licence work: `licenses/` holds the text of every library (imgui-filebrowser added in audio243), `THIRD_PARTY.md` lists them with the real copyright lines, `soundfonts/TimGM6mb-LICENSE.txt`, and an About window with the licence line (audio242); source archives (`git archive`) carry all of them. Binary release builds, if you make them: check they include `THIRD_PARTY.md`, `licenses/` and the TimGM6mb licence
- [x] Themes, own title bar as the default, SVG icons (the down and next arrows are used; the up arrow is supported by `draw_arrow` but used nowhere yet), UI scale

## Done: soundfont (tools/fmsf)

- [x] FM 80s soundfont `fm80s.sf3` (full) and `fm80s-lite.sf3`, built with `build_sf2.py`
- [x] Levels, release tails, pans and drum kits matched to FluidR3_GM through audio288c (winds, strings, pads, Rain FX, Goblin, Synth Drum, 808 kit)
- [x] `tools/fmsf/sfxkit.py` and `tools/fmsf/patches/drum_kit_sfx.json` (`vorbis_quality` 6) are in the repository, so `build_sf2.py` builds the whole soundfont from a clean checkout
- [x] Sample shape work (audio287): Schroeder phases for the Alto Sax, soft clip for the Taiko

## Decided against

- [x] Patching TinySoundFont for modulators or a better filter (WASTE reads the modulators now)
- [x] Switching the Effects tab to one-panel-at-a-time Aux 1-4 buttons (the fold-out panels with on / off and Mute cover it)
- [x] A compressor as a per-channel insert (a COMP knob on the strip): not needed, the aux Compressor (send, with MIX for parallel compression) is enough
- [x] MIDI: CC 122 (local control), CC 124 / 125 (omni on / off), NRPN, and importing CC 92-95 (the aux slots are user-chosen effects, so a file cannot say which one it means)

## Ideas (you decide later)

- [ ] The synth itself as a CLAP instrument (and later LV2) for use inside a DAW. Feasible but a large refactor: the engine (WASTE, the soundfont, the aux effects) would have to leave the program's global state (`g_mutex`, `g_ch_send`, the single Synth) so several instances can exist in one process, and render into the host's buffers instead of miniaudio's callback (`tools` already renders headless, so the engine itself can run without a device). The SDL window would not be the plugin's GUI at first (parameters through the host only). Do after the plugin hosting above, which shares the same dlopen / state / parameter work
- [ ] Custom soundfont as a soundboard (one-shot sounds on keys, no loops): by hand in Polyphone (WAV per key, loop mode off, a long release, exclusive classes), or a Python script that builds the SF2 from a folder of WAV files with a small mapping file (a standalone tool, not part of the app)
