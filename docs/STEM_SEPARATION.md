[← RITMO](../README.md)

# Stem separation

Take a song apart and hear every part by itself. This is the one part of the app that uses AI: two neural networks that run **on your PC**. Your songs are never uploaded.

> The buttons of the app are in **Italian**. Each name is given as you see it, with its meaning in English.

![A song split into its elements, each with its own Play button](../assets/screenshot-split.png)

## Before the first split

| Step | Details |
|---|---|
| **Install** | [uv](https://docs.astral.sh/uv), a free program that sets up the Python environment. Restart the app afterwards |
| **Download** | About 4 GB, once: the separator (about 3 GB) and its two models (1.1 GB) |
| **Graphics card** | Optional. An NVIDIA card makes it much faster |
| **Internet** | Only for that first download |

## Split a song

**Split** (the last tab): drop a song there, or *Scegli una canzone...* (choose a song) (WAV, MP3, FLAC, Ogg, AIFF; up to 10 minutes). It tells apart **bass, guitar, piano, voice, other** and, in the drums, **kick, snare, toms, hi-hat, ride, crash**.

- Each element found gets a row: how loud it is and when it plays. What is not in the song is listed at the bottom.
- **Play** (the triangle on each row): hear that element by itself; press again, or Space, to stop. Click its wave to hear it from that point. *Volume generale* applies.
- **Divise prima...** (split before): the songs split before, the latest first. Pick one and its elements are back, without splitting again.
- **Apri come nuovo brano** (open as a new song): every element on its own named track, to mute, solo, mix or play over. **+ Brano** adds a single element to the song you have open.
- **Mostra i file** (show files): the WAVs, in `Documents\LocalMIDIStudio\Separated\<song>\Audio`. Splitting the same song again makes a new folder.
- **The first time** it asks, then downloads about 4 GB into the `separator` folder of your library: this needs [uv](https://docs.astral.sh/uv) (free) and some minutes. After that it works without internet, and your songs never leave the PC. To uninstall it, delete that folder.
- **Time**: a 3-minute song takes about 40 s with an NVIDIA card (RTX class, about 1.6 GB of its memory). Without one, or when its memory is full, it uses the processor: much slower.
- Limits: strings, accordions, synths, winds and everything else end up together in *Other*; two guitars stay together; an open hi-hat can be taken for a ride. It gives audio, not notes.
- The two models (BS-Roformer SW, MDX23C DrumSep) are not part of this app and their authors state no licence: keep them for your own use. Splitting a song gives you no rights over it.

## The models

The separation runs in its own Python program, through [audio-separator](https://github.com/nomadkaraoke/python-audio-separator) and PyTorch. Neither they nor the models are inside the app's `.exe`: they are downloaded only if you use Split.
