[← RITMO](../README.md)

# Effects

One effects engine for every sound: a recorded voice, an audio file, samples, the synth, a MIDI part. It works on a track, on a group, on the whole song, or only on a part of them.

> The buttons of the app are in **Italian**. Each name is given as you see it, with its meaning in English.

| Effect | In the app | What it does |
|---|---|---|
| `autopitch` | *Intonazione* | Puts a voice in tune, with doubles and harmonies |
| `graphiceq`, `eq3` | *Equalizzatore grafico*, *Equalizzatore a 3 bande* | Nine fixed bands, or three bands and a low cut |
| `compressor` | *Compressore* | Evens out the level; another track can drive it (sidechain) |
| `tape` | *Nastro* | Saturation, wobble and worn highs |
| `exciter` | *Eccitatore* | New harmonics above a frequency |
| `reverb` | *Riverbero da studio* | A room, from small to very long |
| `delay` | *Eco ritmico* | Echoes in time with the song, that step aside while the voice sings |

## Use them

Open the **Effetti** (effects) tab and choose where at the top left: a track, one of the groups A-D, or the master.

- **Aggiungi effetto** (add effect), then drag the rows to change the order. The green dot turns an effect on and off. The three dots open the rest: parallel, sidechain, same loudness, only on the audio clip selected in **Tracce**, duplicate, remove.
- **Originale (confronto)** (original, to compare): the sound without effects, at the same loudness, so the louder one doesn't win. With *su tutto il brano* (whole song) it applies to every track.
- **Nel tempo** (over time): draw how a knob changes along the song. Right-click a knob to move it by itself, with a wave or with the volume of a sound.
- **Preset**: ready-made and your own; export, import, or apply one to several files.
- **Migliora** (improve): measures the sound, tries 24 chains at the same loudness and proposes the best. *Mi piace / Non mi piace* (like / don't like) is remembered.

Undo and redo work here too, and everything is saved with the song. Songs without effects sound exactly as before.

## From the command line

`RitmoFx`, built with the app, does the same without the window, for scripts and AI agents. It answers in JSON; its commands are at the top of [`tools/RitmoFx.cpp`](../tools/RitmoFx.cpp). `RitmoFx --list` describes every effect: parameters with units, range and default, limits, latency and measured cost.

A chain is written the same way in presets, songs and commands. Times are in seconds; `sidechain` counts tracks from 1.

```json
[{"fx": "eq3", "params": {"low": -4, "cut": 80}},
 {"fx": "compressor", "params": {"threshold": -28}, "sidechain": 2},
 {"fx": "tape", "params": {"drive": 9}, "level": true, "parallel": true,
  "automation": [{"param": "drive", "points": [[0, 3], [8, 12]]}],
  "spans": [[4.0, 8.0]]}]
```

`level`: same loudness as before the effect. `parallel`: next to the effect above. `spans`: only there. In a song file, a track has `fx`, `output` and `sends`; the song has `buses` and `masterFx`.

## What it remembers

Everything **Migliora** learns stays on your PC, as readable text in `Documents\LocalMIDIStudio\Memoria effetti`: what was measured (`esperimenti.jsonl`), why it was tried (`ipotesi.jsonl`), what you said (`preferenze.jsonl`). A chain that worked is proposed for sounds that measure alike; it doesn't become a rule.

## How it works

| File | What it does |
|---|---|
| `src/FxDsp.h` | The algorithms, one `Device` per effect |
| `src/Fx.h` | The list of effects (`types()`), chains and presets, and the `Rack` that plays them |
| `src/FxLab.h` | Measuring, comparing at equal loudness, memory |
| `src/FxView.h` | The Effetti tab |
| `src/Song.h`, `src/SongFile.h` | Groups, sends, master, keeping tracks together, saving |

- **It never waits.** The window hands over a new chain through a pointer; the audio thread allocates nothing. Changes of order and switches are faded.
- **Tracks stay together.** Each effect declares its delay, and the song waits for the slowest one.
- **Little aliasing.** Saturation runs at 4x with antiderivative antialiasing.
- **What you hear is what you export**, sample for sample.

**To add an effect:** write a `Device` in `FxDsp.h` and an entry in `types()`. The menu, knobs, automation, presets, songs and command line pick it up from there. Then add a check to `testEffects` in `tools/RitmoFx.cpp` that measures what the effect promises.

## Known limits

- *Intonazione* is 50 ms late: made up for in the song, not while you play or sing live. Chords and drums pass almost untouched.
- With slow effects, the playhead runs ahead of the sound by their delay.
- While a single pattern plays, automation follows the time of the pattern.
- *Migliora* can freeze the window for a few seconds on a long song. It gets closer to numbers: it doesn't know what is beautiful.
