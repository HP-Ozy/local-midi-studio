[← RITMO](../README.md)

# User guide

Everything you can do in the window, tab by tab. New here? The [Quick Start](../README.md#quick-start) gets you to your first sound.

> The buttons of the app are in **Italian**. Each name is given as you see it, with its meaning in English.

- [What you need](#what-you-need)
- [The window at a glance](#the-window-at-a-glance)
- [Record a song, step by step](#record-a-song-step-by-step)
- [Drums](#drums)
- [Songs, notes and MIDI files](#songs-notes-and-midi-files)
- [Patterns and playlist](#patterns-and-playlist)
- [Audio files](#audio-files)
- [Keyboard shortcuts](#keyboard-shortcuts)
- [Where your files are](#where-your-files-are)
- [Problems and latency](#problems-and-latency)

More guides: [Sound design](SOUND_DESIGN.md) · [Vocals](VOCALS.md) · [Effects](EFFECTS.md) · [Stem separation](STEM_SEPARATION.md)

## What you need

| You need | Details |
|---|---|
| **A PC** | Windows 10 or 11, 64-bit |
| **Headphones or speakers** | any kind |
| **A MIDI keyboard** | optional: any USB-MIDI keyboard works, without drivers. Without one, play with the computer keys or the on-screen piano. |
| **A microphone** | optional, only to record your voice |
| **For Split** | optional: about 4 GB of disk, downloaded the first time; an NVIDIA card makes it much faster |

## The window at a glance

| Area | What's in it |
|---|---|
| **Top bar** | **File**, undo and redo, back / **Ascolta** (play; **Pausa** while playing) / stop / forward, the place in the song (bar . beat), **Registra** (record) with its source, **Tastiera** (keyboard) or **Voce** (voice), and **Volume generale** (master volume). |
| **Tabs** | **Tracce** (tracks), **Playlist** (loops arranged into a song), **Note** (the notes of the selected track), **Voce** (voice and autotune), **Effetti** ([effects](EFFECTS.md)), **Split** (take a song apart). On the right: **Velocità (BPM)** (tempo), **Battute** (bars), **Metronomo** and **Ripeti in loop** (loop). |
| **Sound panel** | The selected track's instrument, presets and 7 main controls, each with what it does written under it. **Tutti i controlli** shows every knob. Below: the piano, or the pads if the drum track is selected. |
| **Bottom bar** | Whether the sound is working, the headphones and microphone in use, the delay, the last message. **Dettagli tecnici** adds the numbers, **Log** shows every message. |

## Record a song, step by step

1. In **Tracce** click a track to select it (the first is for keys, the second for drums; **+ Aggiungi traccia** adds more).
2. Choose its sound in the panel below: a *Strumento* (instrument) or a *Preset*.
3. Press **Registra**, wait for the one-bar count-in, and play. Press it again when done (or the **Space bar**).
4. Press **Ascolta** to listen. Wrong notes? Open **Note** and click them away.
5. Select another track and record the next part while you hear the first one.
6. **File** → *Salva brano* (save song) to keep it, or *Esporta il brano in WAV* to share it.

## Drums

**The app comes without drum samples.** Until you load a kit, the drum track plays the built-in synth: [get a drum kit](SOUND_DESIGN.md#get-a-drum-kit) first. The app remembers it from then on.

- Select the drum track and the pads take the place of the piano. Hit them with the mouse or with your keyboard's pads.
- **Tutti i pad** (all pads) shows 16 instead of 4. Right-click a pad to choose its sound.
- **Collega i pad** (link the pads, with all 16 shown): hit on your controller the pad lit in blue on screen, 16 in order, so the screen matches your hardware. If your pads share notes with the keys, give them their own MIDI channel (e.g. 10).
- **Note**, or **Crea un ritmo** (make a beat) on an empty drum track: a grid with a row per sound and 16 squares per bar. Click to add or remove a hit; **Ripeti battuta** (repeat bar) copies the bar you see over all the next ones.

![The note grid on the drum track, with the pads below](../assets/screenshot-drums.png)

## Songs, notes and MIDI files

- **Tracce** (tracks): up to 16. **Muto** / **Solo** = mute / solo. Right-click a track's name to clear it or delete it (tracks 3 and up).
- **Registra** records the selected track after a one-bar count-in while the others play; press it again to keep the take. **Space bar** = play / stop.
- **Pausa** stops and remembers the place; the stop button goes back to where you started from, and pressed again to the beginning.
- **Play from any point**, while playing or stopped: click the bar numbers above **Tracce** or **Playlist**; zoom in (Ctrl+wheel) to pick a single beat. The back / forward buttons or the **Left** / **Right** arrows move one bar (hold to keep going); **Home** goes back to the start. A long note that began before that point is not heard: the next ones are.
- **Ripeti in loop**: the bars chosen in **Battute** repeat, marked by a blue line. While recording, every pass you play is added on top of the previous ones.
- **Velocità (BPM)**: change the tempo at any time, the notes stay in their bars. Recorded audio does not stretch.
- **Note**: one bar at a time. Click a square to add or remove a note, drag to the right to make it longer, wheel to go up or down. *Battuta 1, 2, 3...* picks the bar. **Undo** / **redo** go through the last 50 changes (takes too).
- **Piano roll** (button in **Note**) is the full editor: click to add a note, drag to move or stretch it, right-click to delete it.
  - **Select**: Ctrl+click notes or Ctrl+drag a box (Shift+click adds one); drag one selected note to move them all, or its right edge to stretch them all. **Ctrl+A** selects everything, **Del** deletes the selection.
  - **Ctrl+C** copies, **Ctrl+V** pastes at the bar under the mouse (another track or pattern too), **Ctrl+D** puts a copy right after the selection.
  - **Forza** (velocity): drag over the strip at the bottom to set how hard each note hits (only the selected notes, if any are).
  - **Metti a tempo** (quantize) moves the notes to the grid chosen next to it: 1/4, 1/8, 1/16, 1/32 or triplets. **Griglia** goes back to the squares.
- **Mixing**: *Volume* and *Pan* belong to the selected track; **Volume generale** sets the level of the whole song, the export included. All are saved in the song.
- **File** menu:
  - *Nuovo brano*, *Apri brano...*, *Salva brano...* (new, open, save): `.lmsong` files in `Documents\LocalMIDIStudio\Songs` (tempo, every track's sound, notes and audio). Every take is also saved to `Songs\autosave.lmsong`.
  - To start the app with a song already open: `"Local MIDI Studio.exe" "<path>\song.lmsong"` (a normal start opens no song).
  - *Apri file MIDI...*: channel 10 goes to the drums, every other part to its own track, the file's tempo to BPM.
  - *Esporta il brano in WAV*: the audible tracks as a 48 kHz / 24-bit WAV (metronome not included).
  - *Usa i suoni e le tracce attuali per ogni nuovo brano*: new songs start from the current sounds and tracks.
  - *Apri la cartella LocalMIDIStudio*: opens `Documents\LocalMIDIStudio` in Explorer.
- **Genre examples**: `python tools/genres.py` writes 8-bar house, hip hop, rock, bossa nova and reggae loops to `Documents\LocalMIDIStudio\Genres`. Open one, give each track a sound, press **Ascolta**, then mute/solo the tracks to hear how each style is built.

![The note grid on the keyboard track](../assets/screenshot-notes.png)

![The piano roll, with the strength of each note at the bottom](../assets/screenshot-piano-roll.png)

## Patterns and playlist

A **pattern** is a loop of 1 to 16 bars that can hold notes on every track at once (drums + bass + lead). You make a few patterns and place them on the **Playlist** to build the song. Songs without patterns work as before.

- **Pattern** (in **Playlist** and **Note**): *Nuovo pattern* (new), *Copia questo pattern* (copy), *Rinomina...* (rename), *Elimina questo pattern* (delete), *Durata* (length; **Battute** at the top changes it too). The list next to it picks the current pattern. The first *Nuovo pattern* in a song that already has notes turns them into *Pattern 1*, placed at bar 1, so nothing is lost.
- **Note** and **Registra** edit the current pattern, which loops while you play. Notes past its end are cut.
- **Tracce** and **Playlist** show and play the whole song.
- **Playlist**: 8 lanes, in bars. Click an empty place to put the current pattern there; drag a block to move it (whole bars, any lane); right-click a block for *Modifica* (edit), *Duplica subito dopo* (duplicate, Ctrl+D) and *Elimina* (delete, Del); double-click to open it in **Note**. Ctrl+wheel zooms, the wheel scrolls.
- Patterns follow the tempo: change the BPM and the whole song follows.
- Saved in the `.lmsong`. The tracks are saved already arranged too, so an older version of the app plays the same song.
- Limits: the playlist has no Undo (a deleted block comes back with one click); blocks can't be stretched (use *Duplica*); a track's audio clips also loop while you edit a pattern; Undo is cleared when you switch between a pattern and the song.

![The playlist: five patterns arranged into a song](../assets/screenshot-playlist.png)

## Audio files

- **Audio files**: drag WAV, MP3, FLAC, Ogg or AIFF files from Explorer onto a track; each plays from where you drop it (below the last track: a new track).
- **Editing**: drag a clip to move it (Shift: snap to 1/16), drag its edges to cut the start or the end. Right-click a clip: *Dividi qui* (split here), *Duplica* (Ctrl+D), *Elimina* (Del), *Riporta alla lunghezza intera* (untrim).
- **Zoom**: Ctrl+wheel over **Tracce** zooms around the mouse, the wheel scrolls in time, double-click on empty space shows the whole song.
- Voices and files use the track's Volume, Pan and effects, and are in the WAV export. *Salva brano* keeps them as WAVs in the `Audio` folder next to the song.
- Audio edits are not in Undo (the original files stay on disk). Up to 32 clips and 30 minutes of audio per track.

## Keyboard shortcuts

| Key | What it does |
|---|---|
| `A W S E D F T G Y H U J K` | Play notes: `A` is C |
| `Space` | Play / stop |
| `Left` / `Right` | Back / forward one bar |
| `Home` | Back to the start |
| `Del` | Delete the selected notes, clip or block |
| `Ctrl+D` | Duplicate the selected notes, clip or block |
| `Ctrl+A`, `Ctrl+C`, `Ctrl+V` | Select all, copy, paste (piano roll) |
| `Ctrl` + wheel | Zoom |

## Where your files are

The folders keep the app's earlier name, *LocalMIDIStudio*, so existing songs go on working.

| What | Where |
|---|---|
| Songs (`.lmsong`) and the last take | `Documents\LocalMIDIStudio\Songs` |
| Exported songs (`song-<date>.wav`) | `Documents\LocalMIDIStudio` |
| Your presets | `Documents\LocalMIDIStudio\Presets` |
| Instruments | `Documents\LocalMIDIStudio\Instruments`, or the folder you choose in **Libreria suoni** |
| Separated songs | `Documents\LocalMIDIStudio\Separated` |
| Settings (audio, pads, MIDI Learn) | `%APPDATA%\LocalMIDIStudio` |

## Problems and latency

| Problem | Fix |
|---|---|
| No sound | **Impostazioni audio** → *Uscita*: pick your headphones and press **Prova**. Check that *Volume* and **Volume generale** are not at 0. |
| The keyboard is not listed | Unplug and replug the USB cable. Close other music apps or browser pages using MIDI: on Windows only one app at a time can use a MIDI port. |
| The keyboard is listed but keys do nothing | Windows put the USB port to sleep: Power Options → Advanced → USB settings → USB selective suspend → Disabled, then restart. |
| Crackles | **Impostazioni audio** → raise *Blocco audio*. |
| Sound arrives late | With *Windows Audio* expect ~20 ms. For less: **Impostazioni audio** → *Tipo di audio* → *Windows Audio (Exclusive Mode)* or *(Low Latency Mode)*, *Blocco audio* 128–256 samples. |

Something else? [Open an issue](https://github.com/HP-Ozy/local-midi-studio/issues) and copy the lines shown by **Log**.
