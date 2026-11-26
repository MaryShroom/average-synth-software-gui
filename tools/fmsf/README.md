# fmsf: FM sounds rendered into a SoundFont

Offline tools that make `.sf2` files from FM patches (sine operators, phase modulation). The program only plays the result,
so it works with every engine, the Sampler import, the effects and the export. Needs Python 3, numpy and scipy.

    python3 build_sf2.py patches/dx_epiano.json -o dx_epiano.sf2                 # one preset
    python3 build_sf2.py patches/*.json -o 80s_fm.sf2 --wav-dir wavs              # several presets, and every sample as a .wav to listen to

Put the `.sf2` in the program's `sf2` folder (or any soundfont folder); it shows up in the soundfont dropdown.

## Files

- `fmrender.py`: renders one note of a patch (4x oversampled, filtered down; equal loudness between notes).
- `sf2write.py`: a small SoundFont 2 writer (mono 16 bit samples, key / velocity zones, presets, banks).
- `build_sf2.py`: reads patch files, renders a sample for every (root key, velocity layer), writes the soundfont.
- `patches/*.json`: one file per sound.

## A patch file

    "name", "bank", "program"        the preset (GM numbers: program 4 = Electric Piano 1 (GM 5); drums are bank 128)
    "sample_rate"                    32000 is enough for an e-piano; 44100 for bright sounds
    "keys": first, last, step        a sample every `step` semitones; a zone goes to the middle between two root keys
    "velocity_layers"                a list of {velocity rendered, lo, hi}: the touch changes the index, so the timbre follows
    "length": at_60, halve_per_semitones, min, max     seconds of the sample at key 60; shorter for higher keys
    "release"                        seconds of the soundfont release after the key is let go
    "target_rms_db"                  loudness of every sample (first 250 ms); -13 matches the loudness of TimGM6mb
    "stacks"                         the voice = the sum of stacks (a modulator that phase-modulates a carrier):
        gain, car_ratio, mod_ratio, detune_cents or detune_hz (carrier; two stacks of equal level detuned against each other beat and, when the beat is as deep as 100 %, the note goes silent for a moment: keep their levels different, and use Hz so the beat is as slow on high keys as on low ones), index [base, velocity part] (index = base + part * (velocity/127)^2),
        mod_feedback, car_decay, mod_decay (seconds to -40 dB), decay_per_octave (decays x this per octave up),
        key_scale {slope, min, max} (index x clamp(1 - (key - 60) * slope))

Sounds that sustain (pads, organs, brass) are not made yet: they need integer ratios and a loop at a whole number of cycles.
The size of a soundfont is the sum of the sample lengths: more keys, velocity layers or seconds make it bigger.

More patch keys: `loop` {min_loop, floor_db} (the natural decay is rendered up to `length`, then a steady loop of whole cycles follows; the soundfont holds the level for the natural part and decays at 2.5 x the slowest carrier decay down to floor_db, so a held key keeps ringing), `attack_ms` (fade-in against clicks), `lowpass_hz` (gentle 2-pole low-pass, takes the edge off a harsh attack). Without `loop` the sample ends with `fade_out`.

For pads: `mod_attack` (seconds; the modulation index swells in as 1 - e^(-3 t / mod_attack)), `rms_span` [from, to] in seconds (where the equal-loudness RMS is measured, default [0, 0.25]; after the attack for a pad), `loop.snap_detune` (true: every detune_hz is rounded to a whole number of beats per loop, so the beat has no jump at the loop seam; use it with a long `min_loop`, 2 s or more, and keep the levels of detuned stacks unequal). `floor_db` 0 means the looped tail never decays (sustain). Decay times in the soundfont are limited to 100 s.

## The drum kit (drumkit.py, patches/drum_kit_80s.json)
`drum_kit_80s.json` (`"kit": true`, bank 128, program 0) builds a General MIDI drum kit with all 47 percussion keys (35-81) from `drumkit.py`: sine sweeps for kicks, toms and congas, seeded noise for snares, claps and shakers, the six-square-wave metallic sound (the 80s hi-hat and cymbal recipe) for hats, cymbals and the cowbell, and a few inharmonic sines for bells, agogos, triangles and wood. One sample per key (32 kHz, 2.1 MB for the kit), `scaleTuning` 0 so the key never changes the pitch, and the usual exclusive classes: closed / pedal / open hi-hat cut each other, and so do the two whistles, guiros, cuicas and triangles. The noise is seeded per key, so the same command makes the same sounds. To change a sound edit its function or its line in `_kit()` (name, function, exclusive class, loudness in dB, an optional soft-hit function). Build only the kit: `python3 build_sf2.py patches/drum_kit_80s.json -o kit.sf2 --wav-dir wavs` (the .wav files are named `drum_036_Bass_Drum_1.wav` and so on).

Kicks, snares and toms have two velocity layers (soft 1-84: darker, less click and drive; hard 85-127). A drum is not stopped by the key: the release is 12 times the sample length (at least 2 s), so a hit that is let go at once still plays to its end; only the exclusive classes cut a sound (a closed hi-hat cuts an open one).
