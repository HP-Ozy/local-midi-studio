[← RITMO](../README.md)

# Building from source

Needs CMake ≥ 3.22, Ninja and MinGW-w64 GCC (tested with GCC 16.1). JUCE 7.0.12 is a git submodule (JUCE 8 refuses MinGW; with MSVC you can switch to JUCE 8).

```bash
git clone --recursive https://github.com/HP-Ozy/local-midi-studio.git
cd local-midi-studio
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The app lands in `build/LocalMIDIStudio_artefacts/Release/`. `tests/RenderTest.cpp` renders the real engine offline (notes, velocity, sustain, polyphony, voice stealing, clipping, tuning, determinism, CPU time), no hardware needed:

- `RenderTest <folder>` writes short WAVs to listen to
- `RenderTest --stress 30` runs a silent 30-minute real-time stress test on the default audio device
- `RenderTest --probe <file.sfz|file.mid>` checks that a library loads and plays, or lists the parts of a MIDI file
- `RenderTest --song <file.lmsong> <out.wav>` exports a song without opening the app
- `RenderTest --split <song> <new folder>` splits a song like the Split tab, the first-time download included

`RitmoFx --test` checks the [effects](EFFECTS.md): `ctest` runs it too.

On Windows build from PowerShell: from Git Bash `juceaide.exe` can stop with 0xc0000139, because it finds another DLL first.

How the code is organised, and the rules for changing the sound, are in [ENGINEERING.md](ENGINEERING.md).
