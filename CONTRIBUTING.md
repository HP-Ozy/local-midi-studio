# Contributing to RITMO

You don't need to be a programmer to help. A clear bug report, a better sentence in a guide or a preset you love all make RITMO better.

RITMO was previously known as Local MIDI Studio: the code, the program and the folders still use that name. Please don't rename them in a pull request.

## Report a problem

[Open an issue](https://github.com/HP-Ozy/local-midi-studio/issues) with:

- what you did, what you expected and what happened
- your Windows version and the version of the app (it is in the name of the file you downloaded)
- the lines shown by **Log**, at the bottom right of the window

## Suggest a feature

Open an issue and start from the music: what are you trying to make, and what stops you today?

## Share a preset or an instrument

- **Presets** are saved in `Documents\LocalMIDIStudio\Presets` as `.json` files. Paste one in an issue and say what it is good for.
- **Instruments** are `.sfz` files with their samples. Share only sounds you recorded or made yourself, or whose licence allows it, and name the licence.

## Change the code

1. Build the app and run the tests: [Building from source](docs/BUILD.md).
2. Read [How the app is built](docs/ENGINEERING.md). The rules for the sound are short and they matter: the audio thread never waits, levels never jump, recordings are never altered.
3. Keep each pull request about one thing. A change to the sound comes with a test in [`tests/RenderTest.cpp`](tests/RenderTest.cpp) that fails without it.
4. Songs and presets made with earlier versions must still open.

By contributing you agree that your work is released under the [GPL-3.0](LICENSE).

## Add an instrument or an effect

| You want to add | Where |
|---|---|
| A sampled instrument, for yourself | An `.sfz` file in your library: [Make your own instrument](docs/SOUND_DESIGN.md#make-your-own-instrument) |
| A built-in preset | One line in `factory()`, in [`src/Presets.h`](src/Presets.h) |
| A free library to download from the app | One line in `catalog()`, in [`src/Library.h`](src/Library.h): a ZIP with an `.sfz` inside, and a licence that allows it |
| An instrument computed from formulas | [`tools/instruments.py`](tools/instruments.py) |
| An effect | A `Device` and one entry: [Effects](docs/EFFECTS.md#how-it-works) |
| A synth control | The steps below |

For a new control:

1. In [`src/Synth.h`](src/Synth.h), add the parameter to `SynthParams` **and** to its `forEach`, with its range. Presets, songs and WAV export then include it.
2. Use it in `Voice` if it acts on each note, or in `SynthEngine::applyEffects` if it acts on the whole track. Allocate memory only in `prepare`.
3. In [`src/Main.cpp`](src/Main.cpp), add its knob with `addKnob` and its key to a group in `soundGroups`.
4. Choose a default that leaves existing sounds unchanged, and add a test.
