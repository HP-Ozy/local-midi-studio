# How the app is built

For anyone who wants to change the code. To use the app, the [README](../README.md) is enough.

## The files

| File | What it does |
|---|---|
| `src/Main.cpp` | The whole window: buttons, tabs, editors, menus (texts in Italian) |
| `src/Look.h` | Colours, fonts, how buttons and sliders are drawn; `"..."_u` for texts with accents |
| `src/Synth.h` | The synth, the sample player and the effects of one track |
| `src/Song.h` | Up to 16 tracks played together: mute/solo, count-in, metronome, master, mixdown |
| `src/SongFile.h`, `src/Presets.h` | Songs (`.lmsong`) and presets: JSON, checked before it is used |
| `src/Patterns.h`, `src/Notes.h`, `src/Grid.h` | Patterns and playlist, note editing, the grid of the Note tab |
| `src/Recording.h` | Takes, audio clips, MIDI files, WAV export |
| `src/Autotune.h` | Finds the pitch of a voice (YIN) and moves it (TD-PSOLA) |
| `src/Separate.h`, `tools/separa.py` | Split: runs the separation models in a separate Python program |
| `src/Preview.h` | Plays one element in the Split tab |
| `src/Sfz.h`, `src/Library.h` | `.sfz` instruments and the free ones to download |
| `tools/instruments.py` | Computes the instrument packs: `cassa`, `buio`, `pista`, `phonk`, `flusso`, `caraibi`, `bisca` |
| `src/MidiQueue.h`, `src/MidiMap.h` | MIDI input to the audio thread, MIDI Learn |
| `tests/RenderTest.cpp` | Tests of the real engine, without audio hardware |

## Rules for the sound

1. **The audio thread never waits.** In the audio callback: no memory allocation, files, logging, window code or locks. Prepare everything first; pass data with atomics and lock-free queues.
2. **Clips change only while the transport is stopped.** Use `whileStopped()` or `setClip()`: they stop, change and resume from the same place.
3. **No clicks.** Every level that changes is smoothed, every start and stop is faded.
4. **Recordings are never altered.** Autotune writes a second copy; the original stays.
5. **Measure.** A change to the sound comes with a test in `tests/RenderTest.cpp` that fails without it.
6. **Song files stay compatible.** New fields are optional and checked when read.

Signal path of a track: oscillators or samples → envelope → filter → effects → drive, volume, pan. The tracks are then summed, scaled by the master volume and passed through a safety clip.

A comment starting with `shortcut:` marks a known limit and says when to lift it.

## Known limits

- No VST: the app neither loads nor exports plugins.
- Autotune works on one voice at a time and is heard on playback, not while singing.
- Split gives audio, not notes. Strings, synths and winds end up together in *Other*.
- Audio edits, the playlist and autotune are not in Undo.
- Windows only: other systems are not tested.
