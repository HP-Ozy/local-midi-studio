<div align="center">

<img src="assets/branding/banner.svg" width="100%" alt="RITMO. Your Sound. Your Rules. The Open Music Production Studio.">

<h1>RITMO</h1>

**Free, open source music production software for Windows.**<br>
Design sounds, make beats, record and tune your voice, take songs apart, arrange and mix.<br>
All on your own PC, with no account and no subscription.

<a href="https://github.com/HP-Ozy/local-midi-studio/releases/latest"><img src="assets/branding/download.svg" height="56" alt="Download for Windows"></a>

Windows 10 and 11, 64-bit · one 17 MB file, nothing to install

[Quick Start](#quick-start) · [Documentation](#documentation) · [Contributing](CONTRIBUTING.md)

[![Latest release](https://img.shields.io/github/v/release/HP-Ozy/local-midi-studio?label=release&color=FF5722&labelColor=18181B)](https://github.com/HP-Ozy/local-midi-studio/releases/latest)
[![License: GPL-3.0](https://img.shields.io/github/license/HP-Ozy/local-midi-studio?color=FF5722&labelColor=18181B)](LICENSE)
![Platform: Windows](https://img.shields.io/badge/platform-Windows-FF5722?labelColor=18181B)
[![Downloads](https://img.shields.io/github/downloads/HP-Ozy/local-midi-studio/total?color=FF5722&labelColor=18181B)](https://github.com/HP-Ozy/local-midi-studio/releases)
[![GitHub stars](https://img.shields.io/github/stars/HP-Ozy/local-midi-studio?style=flat&color=FF5722&labelColor=18181B)](https://github.com/HP-Ozy/local-midi-studio)

</div>

![RITMO with a five-track song open: chords, drums, bass, lead and arpeggio](assets/screenshot.png)

> **RITMO was previously known as Local MIDI Studio.** The program, its window and its folders still carry that name, and your songs work as before. The buttons are in Italian for now: these pages give every name in both languages.

## Why RITMO

- **Free, all of it.** Every sound, effect and tool is included. There is no paid version.
- **Yours to change.** Build your own instruments, or open the code and change the studio itself.
- **Private by design.** Your music is processed on your PC and never uploaded. No account, ever.
- **Offline music production.** Once downloaded, the studio needs no internet. Two extras use it once, and only if you want them: free sample instruments and stem separation.
- **AI that stays home.** Stem separation runs its neural networks on your computer: no credits, no upload.

## Features

### Sound Design & Synthesis

**Start from a wave and end with a sound nobody else has.**
A software synthesizer on every track: two oscillators with six waveforms, a resonant filter, envelope, LFO and 32 voices. Begin with 9 presets and save your own. [Sound design guide](docs/SOUND_DESIGN.md)

![Every control of the synth: oscillators, envelope, filter, LFO, effects and output](assets/screenshot-sound.png)

### Drum Machine

**Click a square, hear a hit.**
Build beats on a 16-step grid, or play them on 4 or 16 pads with the mouse or your controller. Drum samples are not included: here is [how to get a free kit](docs/SOUND_DESIGN.md#get-a-drum-kit).

![The drum grid with its pads](assets/screenshot-drums.png)

### MIDI & Piano Roll

**Play it, or draw it. Then make it right.**
A MIDI sequencer with a simple note grid and a full piano roll: move, stretch, copy, set how hard each note hits, and quantize down to 1/32 or triplets. Opens standard MIDI files.

![The piano roll, with the strength of each note at the bottom](assets/screenshot-piano-roll.png)

### Multitrack Recording

**Record one part while you hear the others.**
Up to 16 tracks for instruments and voices, with count-in, metronome and loop recording that adds a layer at every pass. Drop in WAV, MP3, FLAC, Ogg and AIFF files, then cut, move and duplicate them.

### Vocal Processing

**Sing, and keep every take.**
Record from any microphone, then add chorus, delay, reverb and saturation. Your original recording is never altered.

### Pitch Correction

**Your voice, on the notes you choose.**
Three characters, from natural to robot, in the key of your song. See what you sang as notes and drag any of them to rewrite the melody. It works on recorded takes, one voice at a time. [Vocals guide](docs/VOCALS.md)

![A voice drawn as notes: one was dragged to a new pitch](assets/screenshot-voice.png)

### AI-powered Stem Separation

**Hear what the bass is really doing.**
Split a song into bass, guitar, piano, voice and other, and the drums into kick, snare, toms, hi-hat, ride and crash. Listen to each part alone, or open them all as tracks and play along. Needs a one-time download of about 4 GB. [Stem separation guide](docs/STEM_SEPARATION.md)

![A song split into ten parts, each with its own Play button](assets/screenshot-split.png)

### Patterns & Arrangement

**Turn a loop into a song.**
Make patterns of 1 to 16 bars and place them on an 8-lane playlist: intro, verse, drop.

![The playlist: five patterns arranged over 24 bars](assets/screenshot-playlist.png)

### And everything around it

| Tool | What it does for you |
|---|---|
| **Mixing & Audio Effects** | Give each part its place: volume, pan, mute, solo, chorus, delay, reverb and drive on every track, and a master volume |
| **Sample Libraries** | Play real instruments: load `.sfz` files or your own recordings, or download free CC0 guitars, saxophones, strings and tuba from inside the app. Seven more packs, from house to phonk, are [computed by a script](docs/SOUND_DESIGN.md#sample-libraries) |
| **MIDI Learn** | Put any sound control on a knob of your keyboard: right-click it, turn the knob, done |
| **Audio Export** | Share your song as a 48 kHz, 24-bit WAV |

## Quick Start

From download to first sound. All you need is a PC and headphones or speakers.

1. **Download** `LocalMIDIStudio-<version>-win64.exe` from the [latest release](https://github.com/HP-Ozy/local-midi-studio/releases/latest).
2. **Open it.** The file is not signed, so Windows may warn you: choose *More info*, then *Run anyway*.
3. **Choose your output.** Press **Impostazioni audio** (audio settings) at the bottom right, pick your headphones under **Uscita** (output), and press **Prova** (test).
4. **Play.** Use the computer keys `A S D F G H J K` for the white notes and `W E T Y U` for the black ones, or click the piano. A USB MIDI keyboard works too, as soon as you plug it in.

Then, in a couple more clicks:

- **Hear an example.** In an empty song press **Apri un brano di esempio** (open an example song), then **Ascolta** (play). Its drums sound right once you [load a drum kit](docs/SOUND_DESIGN.md#get-a-drum-kit); until then the synth plays them.
- **Record.** Select a track, press **Registra** (record), wait for the one-bar count-in and play. Press it again to stop.
- **Export.** **File** → **Esporta il brano in WAV** (export the song as WAV). The file goes to `Documents\LocalMIDIStudio`.

No sound, or sound that arrives late? See [Problems and latency](docs/USER_GUIDE.md#problems-and-latency).

## Creative workflows

<details>
<summary><b>Create your first beat</b></summary>

1. [Load a drum kit](docs/SOUND_DESIGN.md#get-a-drum-kit) on the drum track, **Batteria**.
2. Press **Crea un ritmo** (make a beat) on that track.
3. Click squares: kick on 1 and 9, snare on 5 and 13, hi-hat on every other square.
4. Press **Ripeti battuta** (repeat bar) to fill the song, then **Ascolta** (play).

</details>

<details>
<summary><b>Design your own synthesizer sound</b></summary>

1. Select a track whose **Strumento** (instrument) is *Synth* and pick a **Preset**.
2. Press **Tutti i controlli** (all controls).
3. Raise **Miscela** (mix) to bring in the second oscillator, and turn **Fine 2** a little to make it wider.
4. Lower **Cutoff** for a darker sound; set **LFO su** (LFO to) to *Filtro* (filter) and raise **Profondità** (depth) to make it move.
5. Press **Salva preset** (save preset).

</details>

<details>
<summary><b>Record and tune your vocals</b></summary>

1. Put on headphones, add a track with **+ Aggiungi traccia** and open **Voce** (voice).
2. Press **Registra la voce** (record the voice), sing after the count-in, and press it again to stop.
3. Press **Autotune**, choose *Naturale*, *Deciso* or *Robot* and, if you know it, the key.
4. Drag any note up or down to change the melody.

</details>

<details>
<summary><b>Separate a song into stems</b></summary>

1. Install [uv](https://docs.astral.sh/uv) (free) and restart the app. You need it only once.
2. Open **Split** and drop a song of up to 10 minutes there. The first time, about 4 GB are downloaded.
3. Press ▶ on a part to hear it alone.
4. Press **Apri come nuovo brano** (open as a new song) to get one track per part.

Use it to learn and practise: splitting a song gives you no rights over it.

</details>

<details>
<summary><b>Build a complete arrangement</b></summary>

1. Open **Playlist** and choose **Pattern** → **Nuovo pattern** (new pattern).
2. Write its notes in **Note**. Make a few: drums, bass, melody.
3. Back in **Playlist**, pick a pattern and click where it should play.
4. Drag blocks to move them; right-click one to duplicate or delete it.

</details>

<details>
<summary><b>Export your first track</b></summary>

1. Balance the tracks with **Volume** and **Pan**, and mute what you don't want.
2. **File** → **Salva brano...** (save song), so you can come back to it.
3. **File** → **Esporta il brano in WAV** (export as WAV). The metronome is left out.

</details>

## What works today

| Status | Features |
|---|---|
| **Works offline, out of the box** | Synth, effects, sequencer, recording, pitch correction, arrangement, export |
| **Needs one download first** | Sampled instruments, drum kits, stem separation |
| **Uses AI** | Stem separation only. Pitch correction is signal processing |
| **Not available** | VST plugins, macOS and Linux versions, an English interface, pitch correction while you sing |

## Open by principle

Your instruments shape your music, so you should be able to look inside them.

With RITMO you can study how a sound is made, change it, and share what you made. The synth, the effects and the pitch correction are readable C++ in this repository. Songs and presets are plain JSON files on your disk. No server can switch your studio off.

**Where we want to go:** a global open source standard for making music, for beginners, producers, musicians, sound designers, developers and researchers. We would like RITMO to become for music production what Blender is for 3D graphics. It is an ambition, not a claim: RITMO is a young project, and this is a good moment to help shape it.

## Developers

RITMO is a small open source DAW with its own **C++ audio engine**, built with **C++20**, **JUCE 7.0.12** and **CMake**. Stem separation runs in a separate **Python** process with PyTorch.

```text
MIDI, notes ─► synth or sampler ─┐
                                 ├─► chorus ► delay ► reverb ► drive, volume, pan ─┐
voice, audio files ──────────────┘                                                 │
                                                    up to 16 tracks ─► master ─► output or WAV
```

You need Windows, Git, CMake 3.22 or later, Ninja and MinGW-w64 GCC. From PowerShell:

```powershell
git clone --recursive https://github.com/HP-Ozy/local-midi-studio.git
cd local-midi-studio
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The tests render the real engine without audio hardware and check tuning, clicks, clipping, polyphony and timing.

| Start here | What you'll find |
|---|---|
| [Building](docs/BUILD.md) | Requirements, build, tests and command-line tools |
| [Engineering](docs/ENGINEERING.md) | What each file does, and the rules for changing the sound |
| [Add an instrument or an effect](CONTRIBUTING.md#add-an-instrument-or-an-effect) | From a text file to C++ |

## Documentation

| Guide | What's in it |
|---|---|
| [User guide](docs/USER_GUIDE.md) | The window, songs, MIDI, patterns, shortcuts, troubleshooting |
| [Sound design](docs/SOUND_DESIGN.md) | The synth, presets, drum kits, sample libraries, MIDI Learn |
| [Vocals](docs/VOCALS.md) | Recording a voice and correcting its pitch |
| [Effects](docs/EFFECTS.md) | Chains, groups, comparing with the original, the command line |
| [Stem separation](docs/STEM_SEPARATION.md) | Setup, use, speed and limits |

## Community

- **Try it.** [Download RITMO](https://github.com/HP-Ozy/local-midi-studio/releases/latest) and make eight bars.
- **Star it.** A [star](https://github.com/HP-Ozy/local-midi-studio) helps other musicians find it.
- **Tell us.** [Report a problem or suggest a feature](https://github.com/HP-Ozy/local-midi-studio/issues).
- **Share a sound.** Presets and instruments you made are welcome.
- **Build it with us.** Code, documentation and translations: see [Contributing](CONTRIBUTING.md).

## License

RITMO is free software under the [GNU General Public License v3.0](LICENSE). The music you make with it is yours.

- **[JUCE](https://juce.com)** is used under its GPLv3 option.
- **Instruments in the sound library** are CC0, from [sfzinstruments](https://github.com/sfzinstruments).
- **Salamander Grand Piano V3** (CC BY 3.0) and **Salamander Drumkit** (CC BY-SA 3.0), by Alexander Holm, are recommended but not included. Credit the author if you publish music made with them.
- **The separation models** (BS-Roformer SW and MDX23C DrumSep) are not part of RITMO. Their authors state no licence: keep them for your own use.
