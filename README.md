<div align="center">
  <img width="700" src="assets/banner.svg" alt="Local MIDI Studio">

### 💸 Don't buy plugins. Make your own instruments and effects, free.
### 🎨 Don't adapt to the tool. Change the tool to fit your style.

**Play, record and mix music on your PC, completely offline.**<br>
A synthesizer, drum machine, multitrack recorder, **autotune** and **song splitter** in one Windows app: no account, no subscription.

<img alt="License GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-f0a030?style=for-the-badge">
<img alt="Windows" src="https://img.shields.io/badge/platform-Windows-3fa7d6?style=for-the-badge&logo=windows">
<img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-5ec27a?style=for-the-badge&logo=cplusplus">
<img alt="JUCE 7" src="https://img.shields.io/badge/JUCE-7.0.12-b07ee8?style=for-the-badge">

---

![Local MIDI Studio](assets/screenshot.png)

</div>

## 🎤 Free autotune, and you choose the notes

**Sing, press *Autotune*, and your voice is in tune.** No plugin to buy, no subscription, no upload: it is built into the app.

- 🌿 **Three characters**: *Natural* keeps your vibrato, *Strong* is clearly in tune, *Robot* is the famous effect.
- 🎯 **You decide the melody**: the **Voice** tab draws what you sang as notes. Drag one up or down and your voice sings the new note.
- 🎼 **In the key of your song**: major or minor, or simply the nearest note.
- 🔁 **Nothing to lose**: your original recording is always kept. Try, change your mind, switch it off.

![Autotune: your voice as notes you can drag](assets/screenshot-voice.png)

<div align="center"><sub>Grey: what was sung. White: what you hear. The orange note was moved by hand.</sub></div>

## 🪓 Take songs apart, and learn how hits are made

**How does that bass line go? What are the drums really doing under the voice?** Drop in a song you love and hear every part by itself: bass, guitar, piano, voice, kick, snare, toms, hi-hat, ride, crash.

- 👂 **Listen like a producer**: press ▶ on one part, or click its wave to jump to the moment that gives you chills.
- 🧱 **See the arrangement**: at a glance, when each part comes in, drops out and comes back.
- 🎹 **Practise with the band**: open the parts as a song, mute the bass or the voice and play it yourself.
- ✍️ **Then make your own**: use what you learned with the synth, the drum pads and the 16 tracks, in the same app.

![Split: every part of a song, each with its own Play button](assets/screenshot-split.png)

<div align="center"><sub>Free and on your own PC: no credits, no minutes to buy, your songs are never uploaded.<br>For learning and practice: splitting a song gives you no rights over it.</sub></div>

> **Autotune** and **Split** are newer than version 0.2.0 on the Releases page: for now, get them by [building from source](#building).

## 🔓 Free, and really yours

| | Local MIDI Studio | Typical paid plugin |
|---|---|---|
| 💸 **Price** | Free: every sound, knob and effect, no paid version | You pay for each one, or every month |
| 🎤 **Autotune** | Included, with every note editable by hand | Often a separate purchase |
| 🪓 **Splitting songs** | Included, as many songs as you like, on your PC | Often a separate service, with credits or limits |
| 🎛️ **Your own sounds** | Build them with the synth and its effects and save them as presets, or play your own recordings as an instrument | You start from what the maker decided |
| 🎨 **The tool itself** | All the code is here: change the colours, the knobs, the layout, or add the instrument or effect you are missing | Closed: you can't change how it works |
| 🔌 **Account and internet** | Never needed (internet only to download extra free instruments, and once for what *Split* needs) | Often needed to activate it |

**Make it yours:** without programming, save your presets, load your own samples, tie any knob to your keyboard (*MIDI Learn*) and choose what a new song starts with. With some C++, change anything: the synth and its effects are in [`src/Synth.h`](src/Synth.h), the whole window is in [`src/Main.cpp`](src/Main.cpp).

<sub>Instruments and effects live inside the app: it does not load or export VST plugins.</sub>

## 🎵 What it does

- 🎹 **Play sounds** with a USB-MIDI keyboard, the computer keyboard or the mouse: synths, pianos, strings, guitars and more.
- 🎛️ **Shape your own sounds**: two oscillators, filter, LFO, chorus, delay, reverb and saturation. Tie any knob to your keyboard.
- 🥁 **Make beats** with 16 drum pads or a step grid.
- 🎼 **Record songs** on up to 16 tracks, one instrument per track. Loop a few bars and add a layer at every pass.
- ✏️ **Fix and write notes** by hand: move, stretch, copy, change how hard they hit, put them in time with *Quantize*.
- 🧩 **Build the arrangement**: make patterns (loops) and place them on the playlist: intro, verse, drop.
- 🎤 **Add your voice** from a microphone, tune it with the built-in autotune and change its melody note by note.
- ✂️ **Use audio files** (WAV, MP3, FLAC...): drop them on a track, cut, move and duplicate them.
- 🪓 **Split a song** into its parts, hear each one alone and add the ones you want to your song.
- 📚 **Study the genres**: ready-made house, hip hop, rock, bossa nova and reggae loops to open and take apart (from the source code, `tools/genres.py`).
- 💾 **Save and share**: open MIDI files, save your songs, export the mix as a WAV file.

Everything runs on your computer. Nothing is sent anywhere.

## ✅ What you need

| | |
|---|---|
| 💻 **A PC** | Windows 10 or 11, 64-bit |
| 🎧 **Headphones or speakers** | any kind |
| 🎹 **A MIDI keyboard** | optional: any USB-MIDI keyboard works, without drivers. Without one, play with the computer keys or the on-screen piano. |
| 🎤 **A microphone** | optional, only to record your voice |
| 🪓 **For Split** | optional: about 4 GB of disk, downloaded the first time; an NVIDIA card makes it much faster |

## 🚀 Start in 4 steps

1. **Download** `LocalMIDIStudio-<version>-win64.exe` from the [Releases](../../releases/latest) page. It is a single file: no installation, put it anywhere.
2. **Open it.** If Windows SmartScreen warns about an unknown app, click *More info* → *Run anyway*.
3. **Pick your headphones:** **Audio settings** (top right) → *Output* → your headphones, then press **Test**: you should hear a tone.
4. **Play.** Plug in your keyboard (before or after opening the app), or use the computer keys `A W S E D F T G Y H U J K` (the `A` key is C). That's it.

Want to hear a full song first? **File** → *Open MIDI file...* and press **Play**.

> The latest release may be older than this page. To get everything described here, build from source (see below).

## 🖥️ The window at a glance

The window has three areas, top to bottom:

| Area | What's in it |
|---|---|
| **Top bar** | **Rec**, **Rec voice**, **Autotune**, **<<** (back one bar), **Play**, **Stop**, **>>** (forward one bar), tempo (BPM), metronome (**Click**), **Master** volume. On the right: **File** (new, open, save, MIDI files, WAV export) and **Audio settings**. |
| **SONG** | Your tracks. **Tracks** shows them all side by side; **Playlist** places patterns (loops) to build the song; **Notes** opens the selected track's notes to edit them; **Voice** shows its voice as notes and lets you change them; **Split** takes a song apart. |
| **Sound / Drums** | How the selected track sounds. **Sound**: instrument, presets and 7 main knobs (**All controls** shows every knob). **Drums**: the drum kit and its pads. |

At the bottom, **Keyboard** shows or hides the on-screen piano, and **Log** shows what the app is doing.

<table>
  <tr>
    <td width="33%"><img src="assets/screenshot-drums.png" alt="Drums panel"></td>
    <td width="33%"><img src="assets/screenshot-notes.png" alt="Notes editor"></td>
    <td width="33%"><img src="assets/screenshot-sound.png" alt="All controls"></td>
  </tr>
  <tr>
    <td align="center"><b>Drums</b>: select the drum track and the pads appear</td>
    <td align="center"><b>Notes</b>: drag notes to fix them, <b>Quantize</b> puts them in time</td>
    <td align="center"><b>All controls</b>: every knob, for shaping your own sounds</td>
  </tr>
</table>

## 🎙️ Record your first song

1. Click a track in **SONG** to select it (track 1 is for keys, track 2 for drums; **+ Track** adds more).
2. Choose its sound in the **Sound** panel: an *Instrument* or one of the *Presets*.
3. Press **Rec**, wait for the one-bar count-in, and play. Press **Stop** when done (or the **Space bar**).
4. Press **Play** to listen. Wrong notes? Open **Notes**, drag them, or press **Quantize**.
5. Select another track and record the next part while you hear the first one.
6. **File** → *Save song* to keep it, or *Export song as WAV* to share it.

## 📖 More details

<details>
<summary><h3 style="display: inline;">🎛️ Sounds and instruments [click to expand]</h3></summary>
<hr/>

- Every track has its own sound. The **Sound** panel always shows the selected track (its name is next to the tabs).
- **Instrument**: the built-in synth, or a sampled instrument from the library.
- **Presets**: 9 built-in sounds. **Save preset** stores the current sound as `Documents\LocalMIDIStudio\Presets\<name>.json`, listed under *Yours*.
- **The 7 main knobs**: *Volume* and *Pan* (the track's level and left/right position), *Cutoff* (brighter / darker), *Attack* (how fast the sound starts), *Release* (how long it rings after you let go), *Reverb mix* and *Delay mix* (space and echo).
- **All controls** shows every knob, grouped: Oscillator (with *Tune* in semitones and *Fine* in cents), Osc 2 (a second waveform; *Mix* blends it in), Envelope, Shape, Filter, LFO, Effects, Output (*Drive* pushes the track into saturation: 0 dB = clean, up to +36 dB = hard distortion, never louder than full scale). *LFO to* picks the target (Pitch = vibrato, Filter = wah, Volume = tremolo, Width = pulse width); the **mod wheel** adds to *LFO depth*.
- **MIDI Learn**: right-click any knob → *MIDI Learn*, then turn a knob or fader on your keyboard (saved in `%APPDATA%\LocalMIDIStudio\midi-map.json`). The sustain pedal is never learned.
- **Library...**: the installed `.sfz` instruments, plus free CC0 downloads (guitars, saxophones, cello, strings, tuba, double bass). *Choose library folder...* changes where they go.
- **Load instrument...** opens an `.sfz` or a single audio file (WAV/FLAC/OGG/AIFF, played from C4).
</details>

<details>
<summary><h3 style="display: inline;">🥁 Drums [click to expand]</h3></summary>
<hr/>

- Selecting the drum track opens the **Drums** panel by itself; you can also open it with the **Drums** tab.
- Pick the kit and its volume, then hit the pads with the mouse or with your keyboard's pads.
- **Learn pads**: hit the pad lit in blue on screen, 16 in order, so the screen matches your hardware. Right-click a pad to choose its sound. If your pads share notes with the keys, give them their own MIDI channel (e.g. 10).
- **Steps**: a 16-step grid, one row per pad sound. Click squares to build a one-bar beat, set how many bars it repeats, press **Play**.
</details>

<details>
<summary><h3 style="display: inline;">🎼 Songs and MIDI files [click to expand]</h3></summary>
<hr/>

- **Tracks**: up to 16. **M** / **S** = mute / solo. Right-click a track's name to clear it or delete it (tracks 3 and up).
- **Rec** records the selected track after a one-bar count-in while the others play; **Stop** keeps the take. **Space bar** = Play / Stop.
- **Play from any point**, while playing or stopped: click the bar numbers above **Tracks** or **Playlist**. The orange marker shows where **Play** starts; zoom in (Ctrl+wheel) to pick a single beat. **<<** / **>>** or the **Left** / **Right** arrows move one bar (hold to keep going); **Home**, or **Stop** when already stopped, goes back to the start. A long note that began before that point is not heard: the next ones are.
- **Loop**: tick it, pick the bars, press Rec. The bars repeat and every pass you play is added on top of the previous ones.
- **Notes**: click to add a note, drag to move or stretch it, right-click to delete it. **Undo** / **Redo** go through the last 50 changes (takes too).
  - **Select**: Ctrl+click notes or Ctrl+drag a box (Shift+click adds one); drag one selected note to move them all, or its right edge to stretch them all. **Ctrl+A** selects everything, **Del** deletes the selection.
  - **Ctrl+C** copies, **Ctrl+V** pastes at the bar under the mouse (another track or pattern too), **Ctrl+D** puts a copy right after the selection.
  - **Velocity**: drag over the strip at the bottom to set how hard each note hits (only the selected notes, if any are).
  - **Grid** (next to Quantize): 1/4, 1/8, 1/16, 1/32 or triplets; notes snap to it and **Quantize** moves them to it.
- **Mixing**: *Volume* and *Pan* belong to the selected track; **Master** (top bar) sets the level of the whole song, the export included. All are saved in the song.
- **File** menu:
  - *New song*, *Open song...*, *Save song...*: `.lmsong` files in `Documents\LocalMIDIStudio\Songs` (tempo, every track's sound, notes and audio). Every take is also saved to `Songs\autosave.lmsong`.
  - To start the app with a song already open: `"Local MIDI Studio.exe" "<path>\song.lmsong"` (a normal start opens no song).
  - *Open MIDI file...*: channel 10 goes to Drums, every other part to its own track, the file's tempo to BPM.
  - *Export song as WAV...*: the audible tracks as a 48 kHz / 24-bit WAV (metronome not included).
  - *Make the current sounds and tracks the default for New song*: a new song starts from them.
  - *Open the LocalMIDIStudio folder*: opens `Documents\LocalMIDIStudio` in Explorer.
- **Genre examples**: `python tools/genres.py` writes 8-bar house, hip hop, rock, bossa nova and reggae loops to `Documents\LocalMIDIStudio\Genres`. Open one, give each track a sound, Play, then mute/solo the tracks to hear how each style is built.
</details>

<details>
<summary><h3 style="display: inline;">🧩 Patterns and playlist [click to expand]</h3></summary>
<hr/>

A **pattern** is a loop of 1 to 16 bars that can hold notes on every track at once (drums + bass + lead). You make a few patterns and place them on the **Playlist** to build the song. Songs without patterns work as before.

- **Pattern...** (next to the SONG tabs): *New pattern*, *Clone this pattern*, *Rename...*, *Delete this pattern*, *Length* (1, 2, 4, 8 or 16 bars). The list next to it picks the current pattern. The first *New pattern* in a song that already has notes turns them into *Pattern 1*, placed at bar 1, so nothing is lost.
- **Notes**, **Steps** and **Rec** edit the current pattern, which loops while you play. Notes past its end are cut.
- **Tracks** and **Playlist** show and play the whole song.
- **Playlist**: 8 lanes, in bars. Click an empty place to put the current pattern there; drag a block to move it (whole bars, any lane); right-click a block for *Edit*, *Duplicate after it* (Ctrl+D) and *Delete* (Del); double-click to open it in Notes. Ctrl+wheel zooms, the wheel scrolls.
- Patterns follow the tempo: change the BPM and the whole song follows.
- Saved in the `.lmsong`. The tracks are saved already arranged too, so an older version of the app plays the same song.
- Limits: the playlist has no Undo (a deleted block comes back with one click); blocks can't be stretched (use Duplicate); a track's audio clips also loop while you edit a pattern; Undo is cleared when you switch between a pattern and the song.
</details>

<details>
<summary><h3 style="display: inline;">🎤 Voice and audio files [click to expand]</h3></summary>
<hr/>

- **Rec voice** (top bar): select a track, press it and sing after the count-in; press it again (or Stop) to finish. The first time it opens *Audio settings*: pick your microphone under *Input*.
- **Autotune** (top bar, next to Rec voice): puts the selected track's voice in tune, already recorded or still to record. *Natural* is gentle and keeps the vibrato, *Strong* is clearly in tune, *Robot* is the famous effect. If you know the key of the song pick it under *Key of the song*; otherwise leave *Any note*. The original voice is always kept: *Off* brings it back. It is saved with the song and is in the WAV export. For one voice at a time, not for choirs or whole songs; you hear it when you play back, not while you sing.
- **Voice** (tab in SONG, or *Autotune* → *See and change the notes...*): the selected track's voice as notes, a block for each one with the note autotune takes it to. The grey line is what you sang, the white one what you hear. **Drag a block up or down** to send that part of the voice to another note, even outside the key; it turns orange. *Double-click*: automatic again. *Right-click*: split it in two, to give each half its own note. At the top right it says what is sung and where it goes at the playhead. Best within about 5 semitones: further away the voice sounds artificial. Saved with the song.
- **Audio files**: drag WAV, MP3, FLAC, Ogg or AIFF files from Explorer onto a track; each plays from where you drop it (below the last track: a new track).
- **Editing**: drag a clip to move it (Shift: snap to 1/16), drag its edges to cut the start or the end. Right-click a clip: *Split here*, *Duplicate* (Ctrl+D), *Delete* (Del), *Untrim*.
- **Zoom**: Ctrl+wheel over SONG zooms around the mouse, the wheel scrolls in time, double-click on empty space shows the whole song.
- Voices and files use the track's Volume, Pan and effects, and are in the WAV export. *Save song* keeps them as WAVs in the `Audio` folder next to the song.
- Audio edits are not in Undo (the original files stay on disk). Up to 32 clips and 30 minutes of audio per track.
</details>

<details>
<summary><h3 style="display: inline;">🪓 Split a song into its elements [click to expand]</h3></summary>
<hr/>

**Split** (next to the SONG tabs): drop a song there, or *Choose a song...* (WAV, MP3, FLAC, Ogg, AIFF; up to 10 minutes). It tells apart **bass, guitar, piano, voice, other** and, in the drums, **kick, snare, toms, hi-hat, ride, crash**.

- Each element found gets a row: how loud it is and when it plays. What is not in the song is listed at the bottom.
- **Play** (the triangle on each row): hear that element by itself; press again, *Stop* or Space to stop. Click its wave to hear it from that point. The *Master* volume applies.
- **Already split...**: the songs split before, the latest first. Pick one and its elements are back, without splitting again.
- **Open as a new song**: every element on its own named track, to mute, solo, mix or play over. **+ Song** adds a single element to the song you have open.
- **Show files**: the WAVs, in `Documents\LocalMIDIStudio\Separated\<song>\Audio`. Splitting the same song again makes a new folder.
- **The first time** it asks, then downloads about 4 GB into the `separator` folder of your library: this needs [uv](https://docs.astral.sh/uv) (free) and some minutes. After that it works without internet, and your songs never leave the PC. To uninstall it, delete that folder.
- **Time**: a 3-minute song takes about 40 s with an NVIDIA card (RTX class, about 1.6 GB of its memory). Without one, or when its memory is full, it uses the processor: much slower.
- Limits: strings, accordions, synths, winds and everything else end up together in *Other*; two guitars stay together; an open hi-hat can be taken for a ride. It gives audio, not notes.
- The two models (BS-Roformer SW, MDX23C DrumSep) are not part of this app and their authors state no licence: keep them for your own use. Splitting a song gives you no rights over it.
</details>

<details>
<summary><h3 style="display: inline;">🩺 Problems and latency [click to expand]</h3></summary>
<hr/>

| Problem | Fix |
|---|---|
| No sound | **Audio settings** → *Output*: pick your headphones and press **Test**. Check that *Volume* and **Master** are not at 0. |
| The keyboard is not listed | Unplug and replug the USB cable. Close other music apps or browser pages using MIDI: on Windows only one app at a time can use a MIDI port. |
| The keyboard is listed but keys do nothing | Windows put the USB port to sleep: Power Options → Advanced → USB settings → USB selective suspend → Disabled, then restart. |
| Crackles | **Audio settings** → raise the buffer size. |
| Sound arrives late | With *Windows Audio* expect ~20 ms. For less: **Audio settings** → *Windows Audio (Exclusive Mode)* or *(Low Latency Mode)*, buffer 128–256 samples. |
</details>

<a id="building"></a>
<details>
<summary><h3 style="display: inline;">🕳️ Building from source [click to expand]</h3></summary>
<hr/>

Needs CMake ≥ 3.22, Ninja and MinGW-w64 GCC (tested with GCC 16.1). JUCE 7.0.12 is a git submodule (JUCE 8 refuses MinGW; with MSVC you can switch to JUCE 8).

```bash
git clone --recursive https://github.com/HP-Ozy/local-midi-studio.git
cd local-midi-studio
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The app lands in `build/LocalMIDIStudio_artefacts/Release/`. `tests/RenderTest.cpp` renders the real engine offline (notes, velocity, sustain, polyphony, voice stealing, clipping, tuning, determinism, CPU time), no hardware needed:

- `RenderTest <folder>` writes listening references (see `docs/measurements/p1-refs`)
- `RenderTest --stress 30` runs a silent 30-minute real-time stress test on the default audio device
- `RenderTest --probe <file.sfz|file.mid>` checks that a library loads and plays, or lists the parts of a MIDI file
- `RenderTest --song <file.lmsong> <out.wav>` exports a song without opening the app (no voice or audio-file tracks)
- `RenderTest --split <song> <new folder>` splits a song like the Split tab, the first-time download included

On Windows build from PowerShell: from Git Bash `juceaide.exe` can stop with 0xc0000139, because it finds another DLL first.

Engineering rules for changes to the audio engine are in [docs/ENGINEERING.md](docs/ENGINEERING.md).
</details>

## 🎹 Sample libraries

Recommended free sets: **Salamander Grand Piano V3** (CC BY 3.0) and **Salamander Drumkit** (CC BY-SA 3.0) by Alexander Holm. Load their `.sfz` with *Load instrument...* or put them in the library folder. Credit the author if you publish music made with them.

## 📜 License

Local MIDI Studio is free software under the [GNU General Public License v3.0](LICENSE). It is built on [JUCE](https://juce.com), used under its GPLv3 option.
