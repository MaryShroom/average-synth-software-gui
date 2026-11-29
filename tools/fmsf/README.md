# fmsf: FM sounds rendered into a SoundFont

Offline tools that make `.sf2` files from FM patches (sine operators, phase modulation). The program only plays the result,
so it works with every engine, the Sampler import, the effects and the export. Needs Python 3, numpy and scipy.

    python3 build_sf2.py patches/dx_epiano.json -o dx_epiano.sf2                 # one preset
    python3 build_sf2.py patches/*.json -o 80s_fm.sf2 --wav-dir wavs              # several presets, and every sample as a .wav to listen to

Put the `.sf2` / `.sf3` in the program's `soundfonts` folder (or any soundfont folder); it shows up in the soundfont dropdown.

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

`drum_kit_power.json` (`"kit": "power"`, bank 128, program 16 = the GM Power Kit) is a second kit that shares the 80s kit's samples: only the keys in the `_power()` table of `drumkit.py` are new, and every other key points at the same sample as the 80s kit, so the kit costs about 0.4 MB. The new ones: kicks 35, 36 (deep sub boom up to 1 s, hard click, heavy drive), snares 38, 40 (a gated reverb: a body, a room noise and a hard cut at 0.3-0.36 s, soft-clipped for weight), toms 41-50 (lower, ringing 1.4 s), the clap 39 (gated), the open hi-hat 46 (4.5 s) and the crashes 49, 57 (3.4-3.8 s). Kicks, snares and toms have soft and hard layers. The kicks, snares and toms also go through a made-up big room (`room()`: the hit convolved with decaying noise) and are soft-clipped harder (`sat`), which lowers the peaks and raises the body. Measured over the first 0.3 s of a hard hit: kicks +6.5 dB louder than the 80s kit, snares +6.5, toms +7, crashes +7. `drum_kit_80s.json` must be built first (its file name sorts first with `patches/*.json`); to build the power kit alone, put both files on the command line, the 80s one first.

`drum_kit_room.json` (`"kit": "room"`, bank 128, program 8 = the GM2 Room kit) works like the Power kit (shares the 80s samples, own kicks, side stick, snares, clap and toms from `_room()`), but with a natural room around the hits instead of gating and squashing. Patch option `"one_shot": true` makes a preset's release at least as long as its sample, so the key-up does not cut it (Gunshot, Fret Noise, Reverse Cymbal).

`drum_kit_808.json` (`"kit": "808"`, bank 128, program 25 = the GM TR-808 kit) is an analog drum machine kit made of its own sounds (nothing shared with the 80s kit, 0.37 MB, 29 samples on 22 keys, the `_808()` table of `drumkit.py`): kicks 35 and 36 are an almost pure sine (46-52 Hz, ringing 0.7-1.3 s) with a small pitch drop and a soft-clipped body, the snares 38 and 40 a pair of tones and noise, toms 41-50 and congas 62-64 clean sine sweeps, hi-hats 42, 44, 46 / the crashes 49, 57 / the rides 51, 59 / the cowbell 56 (two squares at 540 and 800 Hz) the six-square-wave metal, plus the rim shot 37, the clap 39, the maracas 70 and the claves 75. Kicks, toms and snares are normalized hotter than the other kits (a pure sine has far more energy at the same peak). Keys with no 808 sound are silent.

Kicks, snares and toms have two velocity layers (soft 1-84: darker, less click and drive; hard 85-127). The open hi-hat (46) rings for 4-4.5 s in all three kits (about -11 dB per half second, like TimGM6mb's); only a closed or pedal hi-hat cuts it. A drum is not stopped by the key: the release is 12 times the sample length (at least 2 s), so a hit that is let go at once still plays to its end; only the exclusive classes cut a sound (a closed hi-hat cuts an open one).

## Small files: .sf3 (Ogg Vorbis)
**Brightness, air and the player's filter (audio239).** FM sounds with a few sidebands have almost no energy above 3 kHz (-75 to -90 dB of the whole, against -15 to -55 dB for TimGM6mb), and a treble boost cannot raise what is not there. So the renderer makes the highs: a *harmonic exciter* (the part of the sound above 1.2 kHz is soft-clipped by a tanh whose level follows the sound's own loudness, which gives new harmonics of every partial; only 3-10 kHz of that is kept) is added after the patch's own `lowpass_hz`, scaled so the energy above 3 kHz is `bright_db` of the whole (measured on a windowed spectrum, after the first 0.15 s). `DEFAULT_BRIGHT_DB` in `fmrender.py` is -36 dB; a patch sets its own (`"bright_db": -28` for a brass, `-46` for a bass, `false` for none, the sine lead). A decaying note keeps the same share of highs while it fades (the exciter follows the loudness). `"air_db": -38` adds a soft hiss between 5 and 11 kHz that follows the loudness of the sound, in dB relative to the sound (breath: the voices, the chiff and the calliope lead; noise does not compress, so each costs 60-300 KB). Highs are also what costs file size: the same soundfont went from 10.3 to 13.4 MB. `--cap-quality 4` stops a patch from asking for more than Vorbis quality 4 (a patch may ask for 7 or 8): the soundfont (audio248, 135 presets) is 29.0 MB at `--sf3 4 --cap-quality 4`. Add `--lite` for a smaller one for RAM (21.4 MB file, about 160 MB in memory instead of about 225 MB; one touch layer for most patches, see the changelog of audio247) and name it `fm80s-lite.sf3`.

Every instrument now also carries a low-pass of its own (the instrument's `initialFilterFc` generator, `filter_fc` in a patch, default 11700 cents = 7 kHz; `false` for none). A soundfont without it has a cutoff of 13500 cents, which means *no filter*, and then the player's Brightness (CC 74) and Resonance (CC 71) have nothing to move (that is why they did nothing on this soundfont and worked on FluidR3). With it: Brightness down darkens, Brightness up opens the 3-10 kHz highs, Resonance gives a peak at the cutoff, and a soft note is darker (the standard's velocity-to-cutoff modulator). The drum kits have no filter.

`python3 build_sf2.py patches/*.json -o 80s_fm.sf3 --sf3 4 --cap-quality 4` writes every sample as an Ogg Vorbis stream (libvorbis quality 5; needs `ffmpeg` with libvorbis: `ffmpeg -encoders | grep libvorbis`). The whole soundfont (14 presets, 574 samples) goes from 36.0 MB (.sf2) to 3.7 MB (.sf3); the build takes about 45 s instead of 16 s. The program reads .sf3 like .sf2 (both engines, the dropdown lists `.sf3` files too); after loading the samples are 16-bit in memory as with a .sf2, so the memory use is the same and the load takes about 0.4 s longer. A patch file can ask for its own quality with `"vorbis_quality": 8` (the drum kit does: noise is the hardest thing for Vorbis). Quality 3 gives 2.9 MB, 5 gives 3.5 MB. Measured against the .sf2 (waveform signal-to-noise ratio, both velocities, five keys per preset): tonal presets 31-38 dB (about 28-35 dB at quality 3), the drum kit 28 dB on average (kit at quality 8; the noise is not copied wave for wave, so the number is low, not the sound). Loops are unchanged: the biggest sample-to-sample step of a held brass note is 0.266 in the .sf3 and 0.263 in the .sf2, and every preset passes the pitch sweep in both engines.

Vowels and ensembles (the string machine and the choirs): a patch can have `"formants": [[centre Hz, width Hz, gain], ...]` (and `"formant_floor"`); a stack with `"formant": true` then gets its gain multiplied by the vowel's response at the frequency of its harmonic, in Hz, so the vowel stays where it is when the key changes. With `loop.snap_detune`, a `detune_cents` is turned into Hz at each key and rounded to a whole number of beats per loop; when it would be less than one beat per loop it is left out (a detune that slow only moves the pitch of the low notes). Keep the levels of detuned copies unequal and their sum balanced (gain x cents about equal on both sides) so the mean pitch does not move.

`"drive": 3.0` (patch key): distortion, a tanh waveshaper on the mix at the oversampled rate, before the low-pass (a guitar lead: the charang). Higher is heavier; the loudness rule still sets the level afterwards.

`loop.cycle_multiple` (2): the loop holds an even number of cycles, so partials at a ratio like 1.5 (a fifth) or 0.5 (an octave below) are periodic too and the loop has no seam step (the fifths lead and the bass-and-lead).
