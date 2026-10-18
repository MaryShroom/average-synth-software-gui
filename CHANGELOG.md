# Changelog

All notable changes to this project are listed here. Newest version first.
The format follows https://keepachangelog.com and the version numbers follow https://semver.org.

## [Unreleased]
### Added
- Bend range, modulation and the sustain latch are now saved in projects.
- Keyboard help window (the "?" button or F1): the whole keyboard with every key's function, lighting up the keys you press.

### Changed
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
