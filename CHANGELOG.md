# Changelog

All notable changes to this project are listed here. Newest version first.
The format follows https://keepachangelog.com and the version numbers follow https://semver.org.

## [Unreleased]
### Added
- Keys `[` and `]` select the previous / next channel (going round from 1 to 16 and back). They are marked on the keyboard in the help window (F1).
- FLAC export: the Project tab has a file type box (.wav / .flac) above the sample format. A .flac is lossless, 16 or 24 bit (32-bit float is .wav only), at 44.1 / 48 / 88.2 / 96 kHz, with the same normalize and delay start / end. It is written by a small encoder built into the program (no library needed): linear prediction gives files about as small as `flac -8` (roughly half the .wav for music), the header carries the checksum of the audio, and the tags TITLE (the file name), ENCODER and DATE are written. Typing .flac or .wav at the end of the file name in the save box picks the type too.
- Playback speed: a box next to the BPM (25%, 50%, 75%, 90%, 100%, 125%, 150%, 200%) plays the song slower or faster for practising. The tempo in the song is not changed and files (WAV, MIDI) always use the real tempo; the speed is not saved and goes back to 100% at the next start. It can be changed while playing (the song carries on from the same place) and is locked while recording. The time readout shows song time. Pad samples and soundfont pitch are not stretched.
- Settings > Refresh rate: Frame rate limit (30 fps, 60 fps as before, Unlimited), V-sync (off by default) and Power save (on by default: when nothing is happening the window is redrawn 10 times a second; off = it keeps drawing at the limit). Saved as `fps_mode`, `vsync` and `power_save`. The audio is not affected.
- Samples folder: a sample put on a pad (file browser or drag and drop) is copied into `~/AverageSynthSoftware/samples/` and the pad uses the copy, so the sound stays even when the original is moved or deleted. The copy runs in the background; a progress box with Cancel appears when it takes more than a moment. A file with the same name is never overwritten: the new one is called `name (2)`. A file already in the folder is used as it is. Settings > Sample pads has a switch (`smp_copy`, on by default); pads set up before keep their paths.
- Channel names show wherever a channel is mentioned: the instrument popup, the Piano Roll header ("Channel 3 (Lead): 12 notes"), the Mixer status line, the Control tab hint, the missing-instruments list, the pad "Notes sound on" box and its list, and the keyboard bar's channel button ("Ch 4 Bass") and channel list.
- The master level meter in the header has the same peak lines as the level bars (one per side, holds about a second, then falls).
- Level bars (Mixer strips, master, Channels tab): a thin peak line holds the highest recent level of each bar for about a second, then falls slowly, like the meter in Audacity.
- Equalizer graph: a Curves box next to Spectrum with Total curve (as before), Each band (every band's own curve in its colour, the selected one thicker) or Total + bands, to see what each band contributes. Saved as `eq_curve`.
- Equalizer: built-in presets at the top of the Presets... popup (Flat, Bass boost, Treble boost, Warm, Bright and clear, Less mud, Vocal presence, Loudness (smile), Small speakers, Telephone, Muffled, Hum remover 50 Hz and 60 Hz). Click one to load it; change it and Save to keep your own version.
- Equalizer: five more band types next to Peak, Low shelf, High shelf, Low cut and High cut: Notch (a narrow cut, for hum), Band pass, All pass, and steeper Low cut 24 dB / High cut 24 dB (two filters in a row, fixed Butterworth shape, so Q does not apply). Hover a type in the list for what it does. The two existing cuts are now called "Low cut 12 dB" / "High cut 12 dB"; nothing about them changed. Presets and projects that use the new types need this version (an older version shows them as a different type).
- Equalizer presets: a Presets... button next to the equalizer's Reset. Save the bands under a name, click a saved preset to load it (the equalizer switches on), x deletes it (asks once more). Presets are plain text files (`<name>.eq`, readable and editable by hand) in `~/.config/average-synth-software/eq/`; a preset holds the bands only, not the on / off switch. Import reads a preset file from anywhere (and keeps a copy in the list, under a free name), Export writes the current bands to a file you choose. Values from a hand-written file are limited to what the equalizer allows.
- Channel names: double-click or right-click a channel's label in the Channels tab (or its number on the Mixer strip) to rename it; empty = "Channel N". Names are saved in the project (`chname` lines), written as the track name when exporting .mid format 1, and read back when importing a .mid whose track holds a single channel. Format 0 files have no per-channel track, so they carry no names. Names are cut at 32 characters.
- Mixer strips: a Bend lock button under the bend / mod control keeps the pitch bend where you leave it (you can play with both hands); it can still be moved while locked, and switching it off lets the bend spring back.
- Settings > Mixer > Bend / mod control (saved as `bm_type`): Pad: bend sideways (bend left / right, mod up; as before), Pad: bend up/down (bend up / down, mod left / right), Sliders: upright or Sliders: flat.
- Export .mid ends after the last note plus Delay end (Project tab), so a player keeps the reverb tail instead of cutting it off. With Delay end at 0 nothing changes.
- The loop region goes into an exported .mid as `loopStart` / `loopEnd` markers (only while the loop is on), and importing a .mid with those markers marks the region (the loop stays off). Works in format 0 and format 1.
- Export .mid: a format box under the button (saved as `mid_format`). Format 1 (the default, as before) writes a tempo track and one track per channel, with names and instruments: what DAWs and editors expect. Format 0 writes everything in a single track, in time order, which the oldest players, some hardware keyboards, ringtone / karaoke players and game engines need. The two files play and import identically.
- Settings: the Latency compensation and Max voices per channel sliders have - and + buttons (one step, hold to repeat); Ctrl+click on a slider types a number.
- The footer shows Voices: now (recent peak), after Memory, with the same numbers as Settings > Performance.
- MIDI import reads the reverb and chorus send (CC91 / CC93) of each channel into its Rev / Cho bars (the value at the channel's first note; none = 0), and the tuning (RPN 1 fine tune into TUNE, RPN 2 coarse tune into TRN, drums excluded). The status message now lists what the file asks for and this synth cannot play (filter cutoff, resonance, attack / release, vibrato settings, portamento, sostenuto, soft pedal, NRPN, aftertouch, SysEx) and tells when sends or tuning change inside the song (only the first value is used).
- MIDI export writes the Rev / Cho send of each channel as CC91 / CC93 (always, as 0 when the effect is off or the send is 0, because players start with a reverb send of their own) and the TUNE as RPN 1.
- Sample pads: a pad can play a WAV, FLAC or MP3 file (120 seconds at most). Right-click a pad > Sample > Choose file, or drop a file on the pad. Modes: One-shot, Hold (plays while the key is down) and Loop (press to start, again to stop); a sample can start at once, on the next beat or on the next bar of the playing song; each has its own volume. The pad shows the waveform, a progress line while it plays, a blink while it waits for its beat, and red "missing" when the file is gone (Try again in the pad's menu). Samples are saved with the pads in the program settings, go through the master volume, EQ and limiter, and are not recorded or in the WAV export.
- Sample pads can use reverb and chorus: the pad's menu has Rev and Cho send bars (like the Mixer strips). They are saved with the pad in the program settings, follow live while a loop plays, and only sound when Reverb / Chorus is switched on in the Effects tab.
- Project tab: a "with soundfont" box under Save / Save As (off by default, remembered as `proj_font`). When it is on, a successful Save also copies the soundfont (.sf2) next to the .asproj, on a background thread so a big file does not freeze the program; a toast tells when it is done. Nothing is copied when a file of the same name and size is already there. Opening a project whose soundfont is not installed now looks next to the project (and in an `sf2` folder there) before falling back to the current soundfont, so a project and its soundfont can be moved to another computer together. Older projects open as before.
- Export .wav: a sample rate box (44.1, 48, 88.2 or 96 kHz; saved in the settings as `wav_rate`). The song is rendered at 44.1 kHz and converted when the file is written, with a high-quality filter (new `resample.h`: about -90 dB aliasing, nothing shifted, exact length); Normalize measures the peak at the chosen rate.
- Project tab, under Export .wav: Delay start and Delay end (0 to 30 seconds, default 0). The exported file gets that much silence before the first note and after the last note and its reverb tail. Saved in the project (`delay` line); playing is not affected.
- Effects tab: the Reverb box shows how long the tail rings ("Tail: about 1.4 s"), worked out from SIZE and PRE.
- Mixer: small dB numbers (0, -6, -12, -20, -40) beside every fader, and the master's.
- Effects tab with a parametric equalizer on the master output (before the master volume): 5 bands to start with (low shelf, three peaks, high shelf; Add band / Remove band make it 3 to 8), drag the dots on the graph for frequency and gain, wheel over a dot for Q, or type values in the table below. Behind the curve, a live spectrum of the final output. Saved in the project and used by the WAV export.
- Effects tab: Reverb (size, damping, width, pre-delay, mix) and Chorus (rate, depth, mix), each with an on/off box. They are send effects: every Mixer strip has a Rev and a Cho bar (0 to 100 %, drag, wheel, double-click = 0) that sets how much of that channel goes into them. Nothing is heard until a channel sends. Saved in the project and used by the WAV export.
- A Numpad button in the keyboard bar, next to By height, switches the Numpad pads on / off (the same switch as in the Pads tab).
- Settings > Output > Audio buffer (128 to 2048 frames, default 256): a bigger buffer survives CPU spikes without crackle, a smaller one plays with less delay. Takes effect at the next start.
- The status bar counts "stalls" next to "late blocks": callbacks that came much later than the buffer lasts (the system did not run the audio in time, for example while another program starts).

### Changed
- Settings > Output > Audio buffer: shows "Restart required" (in amber) as soon as you pick a size other than the one in use, and "(restart to apply)" otherwise.
- The status bar's "stalls" now counts real underruns: a callback only counts when it came later than the audio already queued in the device (new `underrun.h`), so a late callback followed by quick ones that catch up is no longer counted. Expect fewer, more meaningful stalls than before.
- Mixer: a strip has the same width whether its settings are shown or hidden (only the height changes), and Hide / Show settings no longer changes the master strip's height.
- Mixer strips: the bend range (RNG) is now a thin bar under the bend / mod pad, Sustain and Mono sit side by side, and Expression moved up beside Tune. "Hide knobs" still folds all of them away.
- The level meter behind the master volume slider is now two bars, left on top and right below, so you see both channels like in Audacity.
- The bottom line shows only the hint for whatever the mouse is over; status messages ("Channel 3: muted", "Pasted 4 notes", "Master volume -6 dB", ...) now appear as a notification instead, red for a refusal or a failure. The transport messages ("Playing...", "Recording...") are left out: the Play and Rec buttons show them.
- The keyboard bar label is now just "Octave", with a smaller gap before the octave-down button.
- The channel and instrument selector moved into the keyboard bar, left of the piano button; the Panic button moved to the right end of the bottom row, next to CPU and Memory.

### Fixed
- Importing a .mid no longer keeps the Rev / Cho sends (and the export delays) of the song that was open before: a song starts from its own sends. The effect settings (reverb, chorus, EQ) still stay as they are.
- Mixer: the wheel over a Rev / Cho / RNG bar now changes the bar at once instead of first scrolling the tab to its end. Same for the wheel over an equalizer dot (Q). A long sample name no longer triggers a compiler warning in the help window.
- Mixer: the master and the channel strips are two separate viewports. The sideways scrollbar stays at the bottom of the channels viewport (no more scrolling down to reach it), and a window too short for a strip scrolls only the channels up and down. The smallest fader height is 80 px.
- The bottom line (channel, instrument and Panic) no longer overlaps the keyboard bar when the mouse is not over anything with a hint.

## [0.6.0] - 2026-10-28
### Added
- View bar: a thin grey line inside the box marks where Follow keeps the playhead ("playhead at N%"); hidden when Follow is off.
- View bar: the playhead is also shown while stopped, as a grey line (red while playing), in the Channels, Rack, Piano Roll and Control bars.
- Bottom bar: the selected channel and its instrument ("Ch 4  Piano 1 ▾") next to Panic. Click "Ch 4" for the channel list, the name for the instrument list.
- Rack: the instrument name on each channel row is a dropdown, like in the Mixer.
- Rack: a drum row has an x (on hover) that removes the row; "+ Add a drum" brings it back. A drum that has notes keeps its row (clear its steps first).
- Time signature button: the `time_signature.svg` icon with the current value (4/4) beside it.
- Mixer and Channels tab: the instrument name (of every Mixer strip, and in the corner of every channel preview) is a dropdown (click it, type to search, pick): it changes that channel's instrument (and selects the channel).
- Piano Roll strip: a Tempo lane (the last name in the column), the same graph as the Control tab's Tempo lane: draw with the pencil while stopped, right-drag erases, Ctrl+Z over it undoes tempo edits. The strip is taller for the seventh name.
- Window / taskbar icon: `icons/app.svg` is drawn in its own colours at start and set as the window icon (the window class is `average-synth-software`, so a `.desktop` file with `StartupWMClass=average-synth-software` and `Icon=average-synth-software` gives the launcher and the Wayland taskbar the same icon).
- SVG icons instead of text buttons (no background or hover plate, only the icon changes: grey, white under the mouse, coloured while on, faded when off). The `icons/*.svg` files are compiled into the program (CMake writes `icons_data.cpp` from the folder; nanosvg draws them at the UI scale, so they stay sharp). Used for: Play / Stop and Rec / Stop as one pill (Play left, Rec right), Metronome, Loop, Mark loop / Mark end / Clear loop, master Mute, octave -/+, Show / Hide piano, Panic, Follow (Page / Smooth / Off / paused), the Piano Roll toolbar (Undo, Redo, Cut, Copy, Paste, Delete, Repeat, Loop it, All, Deselect, Quantize, Ghost notes, Control, Pencil, Cursor, Drum grid), Undo / Redo in the Control tab, Hide / Show knobs in the Mixer, the Mute / Solo switches (Channels, Mixer strips, Rack) and the Mixer's master Mute, and the Project tab (icon with its label). A missing or empty icon falls back to the old text button, so the program works without the folder. Every icon has a tooltip with its name.
- Expression (MIDI CC 11) as a channel knob (EXP in every Mixer strip): a second volume that multiplies the channel volume, saved in projects, used by the .wav export and written to a .mid export as CC 11 when it is below full. It is not recorded as a lane (the Volume lane is still the one that moves with the song).
- Control tab: a Velocity lane (the first button of the toolbar): one bar per note of the channel, the full height of the tab, the same data as the Velocity strip under the Piano Roll. Pencil: drag a bar to set that note (selected notes move together), or drag over empty space to set every note you pass. The shape tools (Line, Sine, Triangle, Saw, Ramp, Square, Random, with Rate and Depth) stamp their curve over the notes they cover (a crescendo, an accent pattern, a random humanise). Velocities stay 1-127. Undo / Redo and Ctrl+Z are the notes' own undo on this lane; Clear lane is off (every note needs a velocity). Editing only while stopped.
- Smooth text (Settings > Graphics): the interface is drawn with a smooth system font (DejaVu Sans, Noto Sans, Liberation Sans or Ubuntu, whichever is found first in the usual font folders) instead of the built-in pixel font. It is on by default, the checkbox switches it back at once, it follows the UI scale, and when no such font is found (or one fails to load) the built-in font is used and the checkbox says so. Saved as `smooth_text` in settings.conf. The font file is read once at start (about 0.7 MB stays in memory so a change of scale can rebuild the text).
- Control strip under the Piano Roll (checkbox "Control" in the toolbar): one strip with six lanes, picked by clicking a name in the column on its left: Velocity (one bar per note, as before), Bend, Mod, Sustain, Volume and Pan. A controller lane is a mini Control tab: draw with the pencil, right-drag erases, Sustain is drawn as On bars; it is the same data as the Control tab, and a dot marks the lanes that have data on the channel. It scrolls and zooms with the roll. Ctrl+Z / Ctrl+Y over a controller lane undo controller edits, over Velocity they undo notes. The tempo lane stays in the Control tab.
- MIDI keyboard input (Settings > MIDI keyboard, RtMidi): note on / off with velocity on the selected channel, recorded like the computer keyboard; pitch bend, modulation (CC 1), volume (CC 7) and the sustain pedal (CC 64). The universal "master volume" SysEx message (a keyboard's volume slider) moves the master volume. MIDI learn (Settings > MIDI keyboard > Controls): Learn, Default and None per function (master volume, channel volume, pan, modulation, pitch bend, sustain), saved in the settings file. The device is remembered and connected again when it is plugged in, and the settings show the last message received, with a message log. Building needs the ALSA development files (Debian / Ubuntu: sudo apt install libasound2-dev, Fedora: alsa-lib-devel, Arch: alsa-lib); without them the program builds without MIDI input.
- Rack tab: a step grid for all 16 channels (FL Studio style). One row per channel with its instrument, a pitch box, Mute and Solo; one button per step of the shown bar, resolution 1/8, 1/16 or 1/32, grouped by beat. Click to add or remove a note, drag to paint across steps and rows, one undo step per channel and gesture. It edits the real notes (the Piano Roll shows the same), only while stopped. The row pitch is not saved in the project (a row starts with the pitch of its channel's first note, else C4, or a kick on a drum channel).
- Rack: a drum channel folds out (arrow left of its name) into one row per drum of its kit, with the same step buttons: click adds or removes that drum's note, drag paints across drums, click on the drum's name plays it. The rows start with the usual General MIDI drums the kit has, plus every drum that already has notes; "+ Add a drum" opens another one.
- Mixer tab: 16 vertical channel strips (select, instrument, pan knob, the channel's knobs, volume fader with a level meter and dB readout, Mute / Solo) and a master strip (fader, peak or limiter readout, Mute) that stays on the left; the channel strips scroll sideways in a narrow window. It edits the same volume, pan, Mute and Solo as the other tabs (a fader move is recorded like the volume knob).
- In a short window the strip hides, so the roll keeps at least 90 px.

### Changed
- Removed the unused channel / instrument selector code and the old master meter helpers (no change on screen).
- Piano Roll toolbar: separators between Snap, Zoom and Height.
- More icons: Add / Remove in the tempo list, the Tempo points toggle, the Numpad pads toggle (Pads tab), and Keys on / By height in the keyboard bar (the last two light green / amber while on).
- Snap, Zoom, Height and Resolution are icons (with a tooltip) instead of text labels in the Piano Roll, Control, Channels and Rack toolbars.
- Master box (top): SoundFont, master volume and mute share one row, so the box is about half as high. The volume slider is also the level meter (green, amber, red behind it); an amber outline means the limiter is working, red a level near clipping, and hovering it shows the peak. The dB numbers and the Peak text are gone.
- Rack: the Follow button has no Smooth (the Rack shows one bar at a time, so it was the same as Page): it toggles Page and Off.
- Control tab: the lane buttons (Velocity, Bend, Mod, ...) are plain text without a button plate; the lane on show is blue with a line under it.
- Toolbars: the "(?)" notes use the help icon, and the "|" separators are thin lines centred on the buttons.
- The Channel / Channel Instrument selectors moved from above the tabs into the Piano Roll (above Snap), Control and Notes tabs.
- More icons: `sustain` and `mono` (Mixer strips), `prev` / `next` (Rack bar buttons), `clear` (Notes tab Clear, Control tab Clear lane, Rack Clear bar). A missing icon falls back to the text button.
- Project tab icons: one `project_file` icon for New / Open / Save / Save As, `mid_file` for Import / Export .mid, `wav_file` for Export .wav (the earlier per-action file icons are no longer used).
- Play / Rec pill is taller (the icon keeps its size); the time and bar.beat readout is drawn in a larger font as tall as the pill, and the rest of the transport row is centred on it.
- Project tab: the buttons are one under the other (the options of Export .mid and Export .wav sit indented under them).
- Drum grid: the note number has a column of its own; a long drum name is cut before it. The name column is wider (150 px).
- Channels tab: the Mute / Solo icons sit fully inside their rounded box.
- The note names in the Piano Roll sit in the top-left corner of the note (they were centred vertically), which looks the same at any row height.
- The bend / mod pad in every Mixer strip is bigger (as wide as the strip, up to 76 px) and has a row of its own, labelled BEND / MOD; Sus and Mono moved next to the EXP knob. In a window shorter than about 900 px the Mixer tab scrolls vertically.
- Row heights: a Height slider in the Piano Roll toolbar (10-80 px per key, the drum grid follows) and one in the Channels tab (56-400 px per channel row; the notes in the previews get thicker with it, up to 40 px). Both are saved.
- The Channels previews' view bar, Shift+wheel and dragging a preview now work while the song plays (before, they were locked): scrolling by hand pauses Follow, the Follow button resumes it, like the Piano Roll and the Control tab.
- Velocity response (Settings > Output): GM (new default; the amplitude follows the velocity squared, like fluidsynth and the SoundFont standard) or Linear (as before). A soft note is now clearly softer, which is also what a .mid sounds like in other players; a note of velocity 100 is about 2 dB quieter than before (and a loud song reaches the safety limiter less often). It applies to playing, recording and the .wav export. Saved as vel_curve.
- The playhead position for Page / Smooth follow (Settings > playhead at N%) now goes from 0 to 100% of the width (it was 10-90%): 0% keeps the playhead at the left edge, 100% at the right edge.
- Snap Off in the Control tab and the Control strip now draws one point per pixel at the current zoom (about 12 ticks at 80 px/beat, 3 at 300 px/beat, never below 1 tick) instead of stopping at 1/32, so zooming in draws finer without writing a point per tick. The snaps 1/4 to 1/32 are unchanged (1/32 is still the finest of those).
- The channel knobs moved from the main window into the Mixer tab, and every channel strip has its own: VEL (velocity), TRN (transpose), TUNE, RNG (bend range), EXP (expression), the B/M pad (pitch bend / modulation), and Sus / Mono buttons, so all 16 channels can be set without selecting them. "Hide knobs" folds them away for narrower, shorter strips. Volume, pan, Mute and Solo are only in the strips now. The "Show mix" button is gone, which gives the other tabs more room. In a short window the Mixer tab scrolls.
- The note previews in the Channels tab give each channel its own note thickness: only a channel with a wide pitch range gets thin notes (before, every preview used the thinnest one that any channel needed). Notes are a whole number of pixels thick, so every note in a preview has the same thickness (before, a fractional height drew some notes 1 px and some 2 px thick).
- The Velocity lane under the Piano Roll is now the first lane of the Control strip: the "Velocity" checkbox is gone, and "Control" shows the strip (it is on by default, with Velocity picked). The strip is a little taller (six lane names). Velocity also has a lane in the Control tab now (see Added).
- The keyboard column of the Piano Roll and the Control tab is wider, so the lane names fit.
- The toolbars of the Piano Roll, the Control tab and the Pads tab wrap onto more lines in a narrow window instead of being cut off (before, the Control checkbox and the right part of the Control tab's toolbar were out of sight at the minimum width). The two grey notes at the bottom of the Pads tab wrap too.
- The tempo range is now 10-400 BPM (it was 20-300). The Tempo lane scale grows with it (half-BPM steps, 780 steps), and so do the BPM boxes. A tempo in an imported .mid is only limited when it is outside 10-400 BPM.
- Import .mid now reads expression (CC11): it is merged into the Volume lane (volume x expression / 127), so a file that fades with CC11 fades here too. Export still writes the Volume lane as CC7 only.
- The Export .mid tooltip and the README explain that a .mid has no master volume: a player sets the loudness itself (fluidsynth starts about 14 dB quieter than this program).

### Fixed
- The help button in the header no longer runs off the right edge (its width was measured as the old "?" text button).
- The long help tooltips of the Piano Roll and Control tabs wrap inside the window instead of running off a small one.
- Build: an icon SVG that was edited (not added) was not picked up until the build folder was cleaned; CMake now re-runs the icon generation when any icons/*.svg changes.
- Follow no longer pauses by itself while recording or playing: in the Piano Roll and Control tab only the wheel, the view bar or a drag at the edge pauses it (and the playhead stays in view).
- The notification popup was drawn below the footer; it is now drawn on top of everything.
- Rack: pressing a drum name now sounds the drum while the mouse is held (it started and stopped in the same frame, so short or soft drums were not heard).
- The notes in the Channels previews now follow the Height slider smoothly: they were a whole number of pixels thick, so they jumped by one pixel at a time. Notes thicker than 4 px have edges at fractional heights now (the edge pixel rows are blended), thinner ones stay whole pixels so they all look the same.
- Crackle in the exported .wav (and, less, in playback): the sound engine (TinySoundFont) recomputes its envelopes once per 64 samples and holds them in between, so every fast fade or release became a staircase of small clicks. The playback block is now 16 samples, and the .wav export renders in steps of 8, which brings the result much closer to a per-sample render (in a test song the difference to a per-sample render dropped from -24 dB to about -37 dB for the .wav). The export is slower (about 8x real time instead of 30x) and playback uses a few per cent more CPU.
- The mouse wheel over a Rack pitch box, a Mixer fader or a knob no longer also scrolls the tab behind it.
- The playhead at "50%" was not in the middle in the Piano Roll and the Control tab: the percentage was measured over the time area only, which starts after the key column. It now covers the whole width, keys included (the drum grid's wide name column is allowed for, within limits).
- With the custom title bar (Native window frame off), Shift+wheel could slide the interface sideways in any tab but the Piano Roll. Every area that is not meant to scroll sideways (the tab bodies, the main area, the master box, the tempo list) now stays put.

## [0.5.0] - 2026-10-23
### Added
- The window opens at the size it had when the program was closed (and maximised again if it was).
- UI scale (Settings > Graphics): 75% to 200%, or Auto from the display's DPI. It takes effect at once and the text stays sharp; the smallest window size grows with it.
- Velocity lane under the Piano Roll (checkbox "Velocity" in the toolbar): one bar per note, as high as its velocity. Drag a bar to change it (selected notes move together), or drag over empty space to draw one velocity across the notes you pass. It scrolls and zooms with the roll; one undo step per drag.

- Import .mid (Project tab): replaces the song with a Standard MIDI File (format 0 or 1). It reads the notes, the tempo map (every tempo change), the time signature, the instruments (program and bank changes, looked up in the loaded soundfont), volume (CC7), pan (CC10), pitch bend with its range, modulation and sustain. MIDI channels keep their number, and drums (MIDI channel 10, or a drum bank) get a drum kit from the soundfont. When one MIDI channel changes instrument during the song, the later parts go to a free channel so every instrument keeps its own sound. Asks before replacing unsaved work, and the result counts as unsaved until you save it. Not read: expression (CC11), later time-signature changes, SMPTE-timed files and format 2; the status line says what was left out.
- Performance pads (new Pads tab): Numpad 1-9 play pads (7 8 9 on top, like the keys) and Numpad 0 switches between three banks (A, B, C). Bank A and B are a General MIDI drum template (kick, snare, hats, toms, crash, ride, clap, side stick, cowbell, ...), bank C holds actions: Play / Stop, Record, Metronome, Mark loop, Loop on/off, Undo and Master mute / Panic. Every pad can be changed: right-click it and choose a drum or note, an action, or empty. Left-click plays a pad with the mouse. Drum pads sound on the first channel that has a drum kit (or channel 10, the selected channel, or any channel you pick) at that channel's velocity, and are recorded onto it. The pads, the bank and the channel are saved with the program settings; "Reset pads" restores the template. The Numpad keys show their pad in the F1 help.
- Mark loop button (next to Loop): press at the start of the loop, again at the end, and the loop is marked and starts; a third press clears it. The marks snap to the nearest beat of the playhead (4.1.400 becomes 4.1), while playing or stopped.
- Tempo lane (Control tab, sixth lane "Tempo"): the tempo of the whole song as a graph, drawn and edited with the same tools as the controllers (pencil, line, shapes, move points, erase). 20-300 BPM in half steps; the start point can only move up and down. Editable while stopped, with its own undo (Ctrl+Z / Ctrl+Y) that also covers the Tempo points list and the BPM box. Tempos that you do not touch keep their exact value.
- Loop overdub: while recording in a loop you now hear the notes and controller moves of the earlier passes, starting with the next pass (before, they were silent until you stopped). Record a drum pattern, then play a bass line over it, and so on.
- Tempo at the playhead: when the song has tempo changes, the transport shows "now 144.7" next to the starting-tempo box and follows the playhead.
- Tempo points list under the Tempo lane (Control tab): the exact tempo changes with their BPM, Remove and Add, as the old Tempo tab had.
- View bar: a strip with the whole song and a box for the part on screen, in the Channels tab (replacing the "View" slider), the Piano Roll and the Control tab. The box is as wide as the view is (a wider window or less zoom gives a wider box). Drag the box to scroll, click on the strip to jump there, drag an edge of the box to zoom. The red line is the playhead and the yellow band the loop. The Piano Roll and the Control tab share the scroll and zoom, as before.
- Instruments are remembered as a MIDI bank + program per channel (the "wished" instrument). Changing the soundfont now looks each one up in the new font instead of putting every channel on the first instrument; one the font lacks gets the nearest (same program in bank 0, or any drum kit) or the default piano, and the wish is kept, so switching back to a font that has it brings it back. The status line says how many channels were affected. Projects save the wish (older versions of the program ignore it), the MIDI import keeps what the file asked for even when the font lacks it, and MIDI export writes the wished instrument.
- "Instruments missing" box: when you change the soundfont and it lacks instruments some channels are meant to have, a box lists them (channel, the instrument now, and what will sound instead: the nearest one or the first instrument) before anything is loaded. Apply loads the soundfont and gives those channels the substitute; Cancel changes nothing. The check reads only the instrument list of the .sf2 file, so it is quick even for large soundfonts. Opening a project or importing a MIDI file does not ask: it reports the count in the status line.
- Custom title bar (experimental; Settings > Graphics > "Native window frame", on by default): switch it off and the window loses its frame; the program draws its own title bar with the project name, the render driver in use (for example "| opengl"), FPS, the help button and Minimize / Maximize / Close. Drag the bar to move the window, the outer edges to resize it. Closing asks about unsaved changes like the normal close. It takes effect at once and can be switched back at any time.

### Changed
- The Piano Roll and the Control tab no longer have a horizontal scroll bar at the bottom: the view bar above them does that job (the wheel and Follow still scroll).
- The zoom of the channel previews goes up to 160 px/beat (was 80).
- The Tempo tab is gone: its list moved into the Control tab, under the Tempo lane ("Tempo points", can be folded away).
- The master section (SoundFont, master volume, Master Mute and meter) sits in its own tinted box, apart from the channel controls.
- Every dialog box is centred in the window, also after the window is resized.

### Fixed
- Resizing the window at a UI scale other than 100% no longer cuts the interface off or shifts the mouse.
- Scrolling in the Settings, Project, Notes and Channels tabs no longer moves the header with it.
- Changing the soundfont while a song plays no longer lets a note sound with the wrong instrument for a moment: the channels' instruments are set inside the same step that swaps the soundfont.
- The Loop tooltip no longer says that notes from earlier passes are not heard until you stop.
- A compiler warning about a too-small text buffer in the Pads tab (seen with newer GCC).

## [0.4.0] - 2026-10-21
### Added
- Export .wav (Project tab): renders the whole song to an audio file, much faster than it plays, on a background thread with a progress box and a Cancel button. 16-bit (dithered), 24-bit or 32-bit float, 44.1 kHz stereo, optionally normalized to -1 dB. It sounds like playback: channel settings, mute and solo, master volume and the limiter; the metronome is not included. A latched sustain pedal's ring-out is cut after 10 seconds.
- Toast messages: a small message in the corner for a few seconds. Used for the MIDI and audio exports (errors stay longer and are red).
- Safety limiter on the master output: a look-ahead limiter that holds the level just under full scale, so many notes or a high master volume don't clip. The readout under the master volume shows "Limit -x dB" while it works. It can be turned off in the Settings tab.
- Max voices per channel (Settings tab, 32..1024, default 256) with a live "sounding now" count. A note that finds its channel full takes over the voice that has been fading the longest. It also keeps the CPU load in check when playing very fast or holding the pedal.
- Time signature: the button next to Metronome (for example 4/4) opens a menu with common signatures (2/4 to 12/8) and a custom numerator (1-16) and beat note (2, 4, 8, 16). The metronome accents the first beat of each bar and clicks on every beat of the signature; the bar lines, bar numbers, position readout, Tempo tab and the Control tab's Rate options follow it. It is saved in the project and written into the MIDI file. Locked while playing or recording. Older projects open in 4/4.
- Loop region: right-drag on the ruler of the Piano Roll or Control tab marks a region (snapped to beats) and turns the loop on; right-click on the ruler clears it. The Loop checkbox next to the time signature turns it on and off (with no region it takes 4 bars from the start position), and Loop it in the Piano Roll toolbar loops the bars of the selected notes. While playing or recording the song jumps back from the end to the start of the region with no gap, notes still sounding are released and the bend, modulation and pedal are set as the song has them at the start. Recording across the loop end keeps adding takes: notes held across it are split at the loop end and go on from its start. The region and the on/off state are saved in the project. Notes recorded in an earlier pass are not heard until you stop.
- Repeat... (Piano Roll toolbar): copies the selected notes N times (1-64), one copy after another, as real notes. Spacing: whole bars (a phrase stays on the bar lines), beats or the exact length. The copies are selected and green like a paste, and one Undo removes them all.
- Playhead follow modes: Page (the view jumps when the playhead reaches the right edge), Smooth (steady scrolling) or Off, with an adjustable playhead position (10-90% of the width). One setting for the Channels previews, the Piano Roll and the Control tab; a Follow button next to each Zoom slider cycles the mode, and the Settings tab has the mode and the position. Scrolling by hand while the song plays pauses following (the button shows "paused"); Play, Stop, a click on the ruler or on the Follow button follow the playhead again. Saved with the other preferences. Before, the previews scrolled smoothly and the roll jumped; both now start in Page mode.
- Render driver (Settings > Graphics): choose how the window is drawn: Auto (a GPU driver first, the default), any driver SDL offers (opengl, opengles2, vulkan, ...) or software (CPU). Used at the next start; if the chosen driver cannot start the program falls back to Auto, then to the software renderer, and says so. The driver in use is shown in Settings and printed to the terminal.
- Mouse section in the F1 help, and a hint line in the footer that explains whatever the pointer is over (piano roll, ruler, Control tab, knobs, pad, piano, channel previews).

### Changed
- Panic now ends every voice with a short fade and leaves the channels as they are (it no longer resets and rebuilds them).
- The master volume is now in dB (-inf to +6 dB, default -4 dB) instead of a percentage. The `-` and `=` keys move it 1 dB; right-click the slider to reset it. A saved volume from an older version is converted.
- Channel volume is shown in dB (0 dB = full), the same scale as the master: on the knob, in its tooltip and in the Control tab's Volume lane. Saved projects are unchanged.
- Master Mute glows and pulses while it is on, so a silent program is hard to miss.
- The Settings tab is split into headed sections: Recording, Metronome, Output, Graphics, Playback view, Performance.

## [0.3.0] - 2026-10-19
### Added
- Controllers are now recorded with the notes: pitch bend, modulation, the sustain pedal, and the channel's volume and pan knobs. They play back with the song, are saved in projects and are exported to MIDI (pitch bend, CC 1, CC 7, CC 10, CC 64, and the bend range). While the song plays, the pad and the volume and pan knobs follow it.
- Control tab: one lane of the selected channel as a graph (Bend, Mod, Sustain, Volume, Pan). Draw points, drag them, erase with the right mouse button; sustain is drawn as bars. It shares zoom, scroll and playhead with the piano roll and has its own undo (Ctrl+Z there only undoes controller edits).
- Shape tools in the Control tab: Line, Sine, Triangle, Saw, Ramp, Square and Random, with Rate and Depth.
- Velocity line along the bottom of every piano-roll note.
- The piano roll's keys light up in the channel's colour while that channel sounds a note (played back or held).
- Bend range, modulation and the sustain latch are now saved in projects.
- Keyboard help window (the "?" button or F1): the whole keyboard with every key's function, lighting up the keys you press. Hold Ctrl to see the piano roll shortcuts.

### Changed
- The mix row is grouped in boxes: Volume with Mute, Pan with Mono / Stereo, Velocity with Transpose and Tune, and Bend / Mod with its Range. Solo and Sustain stand on their own.
- Every note in the channel previews is now drawn at the same height (the smallest that fits all channels).
- MIDI export now writes each channel's volume and pan at the start, so the file sounds like the song does here.
- Project files are now saved as `ASSPROJ 2`, with named settings per channel. Files from earlier versions still open; files saved by 0.3.0 can't be opened by 0.2.0.

## [0.2.0] - 2026-10-18
### Added
- Knob controls for channel volume, pan and velocity, replacing the sliders.
- Per-channel Transpose (−24..+24 semitones) and Tune (−100..+100 cents), saved in projects.
- Pitch bend and modulation (vibrato) on a joystick pad, with a bend range knob (1..12 semitones). Live only for now.
- Mute and Solo per channel, in the mix row and the Channels tab. Mute is saved in projects; Solo is not.
- Sustain pedal: hold Space, or latch it with the new Sustain switch (per channel). Live only for now.
- Master level meter with a dB scale and a peak readout.

### Changed
- Panic is now the Esc key (Space is the sustain pedal).
- Mono, By height and Keys are now glowing on/off switches, and By height moved next to Keys.
- The top Mute button is now "Master Mute" / "Master Unmute", to tell it apart from per-channel Mute.
- Window size: default 640×640, minimum 640×620.

### Fixed
- The piano-roll preview note now locks against the audio thread.

## [0.1.0] - 2026-10-17
### Added
- 16 channels with per-channel instrument, volume, pan, velocity and mono/stereo.
- Recording and playback with metronome and tempo changes.
- Piano roll and drum grid with snap, copy/paste, undo/redo and quantize.
- Projects (`.asproj`), MIDI export, unsaved-changes warnings and autosave recovery.
- Splash screen and a "Loading ..." box when changing soundfonts or opening a project.
- Single-instance guard.
