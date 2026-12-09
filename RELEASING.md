# Releasing a version

A checklist for one release (the example is 0.10.0). `RELEASING.md` is kept out of the source archives like `TODO.md`.

## Before the tag
1. `CHANGELOG.md`: rename `## [Unreleased]` to `## [X.Y.Z] - YYYY-MM-DD`, add a fresh empty `## [Unreleased]` above it, and keep the Added / Changed / Fixed headings in the usual order. Patch names (`audioNNN`) never go into the changelog.
2. Version: `project(... VERSION X.Y.Z ...)` in `CMakeLists.txt` and "Current version" in `README.md` (the About window and the splash screen take it from CMake).
3. `README.md`: the feature list, the project structure table, the Tools table and the System requirements still describe the program. Check `THIRD_PARTY.md` and `licenses/` if a library was added or updated (the About window lists them).
4. `TODO.md`: items finished in this release are ticked and moved to Done.
5. Clean build from nothing (`rm -rf build && mkdir build && cd build && cmake .. && make`), on both test PCs: start, play a song, export a `.wav`, open an old project.
6. If the MIDI input changed: the SMK-25 and KS49C-A checks (Settings > MIDI > Message log; `tools/midi_stress.py`).

## The soundfonts
`soundfonts/fm80s.sf3` (about 30.8 MB) and `fm80s-lite.sf3` (about 23.6 MB) are built with `tools/fmsf` and are not in the source zip. Needs Python 3 with numpy and scipy, and `ffmpeg` built with libvorbis (it makes the Ogg Vorbis samples; check with `ffmpeg -encoders | grep libvorbis`). Build them from the current patches, then copy both files into `soundfonts/`:

    cd tools/fmsf
    python3 build_sf2.py patches/*.json -o fm80s.sf3 --sf3 2.5 --cap-quality 2.5 --cap-quality-drums 5
    python3 build_sf2.py patches/*.json -o fm80s-lite.sf3 --sf3 2.5 --cap-quality 2.5 --cap-quality-drums 5 --lite

Each takes 6 to 7 minutes. Attach both to the GitHub release as assets (a release asset may be up to 2 GB), next to the source archive.

## Tag and publish
1. Commit, then `git tag -a vX.Y.Z -m "Average Synth Software X.Y.Z"` and `git push` and `git push --tags`.
2. GitHub > Releases > Draft a new release for the tag. The notes are the new `[X.Y.Z]` section of the changelog.
3. Attach `fm80s.sf3` and `fm80s-lite.sf3`. The source archive is made by GitHub (`git archive`; `.gitattributes` leaves `TODO.md` and `RELEASING.md` out).
