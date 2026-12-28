[← RITMO](../README.md)

# Sound design

Shape the synth, load your own samples, and put any control under your fingers.

> The buttons of the app are in **Italian**. Each name is given as you see it, with its meaning in English.

- [Sounds and instruments](#sounds-and-instruments)
- [Inside the synth](#inside-the-synth)
- [Get a drum kit](#get-a-drum-kit)
- [Sample libraries](#sample-libraries)
- [Make your own instrument](#make-your-own-instrument)

![Every sound control of a track](../assets/screenshot-sound.png)

## Sounds and instruments

- Every track has its own sound and its own colour. The panel at the bottom always shows the selected track.
- **Strumento** (instrument): the built-in synth, a drum kit, or a sampled instrument from the library.
- **Preset**: 9 built-in sounds. **Salva preset** stores the current sound as `Documents\LocalMIDIStudio\Presets\<name>.json`, listed under *I tuoi* (yours).
- **The 7 main controls**: *Volume* and *Pan* (the track's level and left/right position), *Cutoff* (darker / brighter), *Attacco* (how fast the sound starts), *Rilascio* (how long it rings after you let go), *Riverbero* (reverb) and *Eco* (delay).
- **Tutti i controlli** (all controls) shows every knob, grouped: two oscillators (*Semitoni* and *Fine* tune them, *Miscela* blends the second in), envelope, shape, filter, LFO, effects, output (*Distorsione* pushes the track into saturation: 0 dB = clean, up to +36 dB = hard distortion, never louder than full scale). *LFO su* picks the target (Intonazione = vibrato, Filtro = wah, Volume = tremolo, Larghezza = pulse width); the **mod wheel** adds to the LFO depth.
- **MIDI Learn**: right-click any control → *Collega a una manopola della tastiera MIDI*, then turn a knob or fader on your keyboard (saved in `%APPDATA%\LocalMIDIStudio\midi-map.json`). The sustain pedal is never learned.
- **Libreria suoni** (sound library): the installed `.sfz` instruments, plus free CC0 downloads (guitars, saxophones, cello, strings, tuba, double bass). *Scegli la cartella dei suoni...* changes where they go.
- **Carica strumento** (load instrument) opens an `.sfz` or a single audio file (WAV/FLAC/OGG/AIFF, played from C4).
- **Più acuto** / **Più grave** move the on-screen piano an octave up or down. Notes have Italian names: Do Re Mi Fa Sol La Si = C D E F G A B, and Do3 is middle C.

## Inside the synth

Every track has its own complete synth.

| Section | What's in it |
|---|---|
| Two oscillators | Sine, saw, square, triangle, noise and pulse, each with its own waveform; band-limited, so high notes stay clean |
| Filter | Low-pass, high-pass or band-pass, 20 Hz to 20 kHz, with resonance |
| Envelope | Attack, decay, sustain, release |
| LFO | 0.1 to 20 Hz, to pitch, filter, volume or pulse width |
| Effects | Chorus, then delay, then reverb |
| Output | Drive (0 to +36 dB), volume, pan |
| Voices | 32 per track |

A sampled instrument uses the same effects and output.

## Get a drum kit

The app comes without drum samples, and **Libreria suoni** has none to download. Two free ways:

- **Salamander Drumkit**, a recorded acoustic kit: [download it](https://sfzinstruments.github.io/drums/salamander) and extract it. Then select the drum track, press **Carica strumento** (load instrument) and pick its `.sfz` file.
- **The packs made for this app**, such as `cassa`, `buio` or `flusso`: electronic and dance kits computed by a script. See below.

The app loads the last kit you used every time it starts.

## Sample libraries

**Seven packs made for this app**, computed from formulas, with no recordings inside. From the source code, with Python, numpy and scipy, run `python tools/instruments.py` (a few minutes, about 320 MB; add the names of the packs to build only those, e.g. `python tools/instruments.py bisca`): they land in your library folder and appear under **Strumento** and **Libreria suoni**.

| Pack | What's in it |
|---|---|
| `cassa` | Four-on-the-floor pop: drum kit, bass, wide synth, lead, pluck, a sung "ah" |
| `buio` | Dark hip hop: a dry drum kit and a growl for low riffs |
| `pista` | Racing hip hop: an engine that plays notes, a harder kick and snare, the noises of a circuit (made for 104, 110 and 107 BPM) |
| `phonk` | Drift phonk: a short clean kick, a far clap, a long bass |
| `flusso` | Deep house: a soft drum kit with a finger snap, a bass and a lead that slide, dark chords |
| `caraibi` | Caribbean: congas, clave, shaker and guiro, steel pan, nylon guitar, trumpets, trombones |
| `bisca` | Half-time trap: two drum kits, two 808s that slide, electric piano, muted trumpet, clarinet, pipe organ, distorted power chords, plucked strings |

Recommended free sets: **Salamander Grand Piano V3** (CC BY 3.0) and **Salamander Drumkit** (CC BY-SA 3.0) by Alexander Holm. Load their `.sfz` with *Carica strumento* or put them in the library folder. Credit the author if you publish music made with them.

The instruments in **Libreria suoni** are all CC0 and come from [sfzinstruments](https://github.com/sfzinstruments): Emilyguitar, Shinyguitar, Weresax, Bear Sax, Bigcat Cello, String Cyborgs, War Tuba and D. Smolken Double Bass, 60 to 360 MB each.

## Make your own instrument

No code needed: an `.sfz` file is plain text that says which sample plays on which key. Put it in a folder inside your library and it appears under **Strumento**.

```
<region> sample=low.wav  lokey=36 hikey=59 pitch_keycenter=48
<region> sample=high.wav lokey=60 hikey=84 pitch_keycenter=72
```

The app reads a subset of SFZ: key and velocity ranges, tuning, volume, loops, release, round robin, random layers and choke groups. One region plays per note. The full list is at the top of [`src/Sfz.h`](../src/Sfz.h).

To generate instruments with code, start from [`tools/instruments.py`](../tools/instruments.py). To add a new control or effect to the synth, see [Contributing](../CONTRIBUTING.md#add-an-instrument-or-an-effect).
