[← RITMO](../README.md)

# Vocals and pitch correction

Record a voice, put it in tune, and rewrite its melody note by note. Everything runs on your PC, inside the app.

> The buttons of the app are in **Italian**. Each name is given as you see it, with its meaning in English.

![A voice drawn as notes, one of them moved by hand](../assets/screenshot-voice.png)

*Grey: what was sung. White: what you hear. The yellow note was moved by hand.*

## Record, tune, change

- **Record**: select a track, open **Voce** and press **Registra la voce**; sing after the count-in and press it again to finish. Wear headphones, so the microphone doesn't pick up the music. If no microphone is connected a red strip says so: **Scegli il microfono** opens the settings, pick it under *Ingresso* (input).
- **Autotune**: puts the selected track's voice in tune, already recorded or still to record. *Naturale* is gentle and keeps the vibrato, *Deciso* is clearly in tune, *Robot* is the famous effect, *Spento* turns it off and brings the original back: it is always kept. If you know the key of the song pick it under *Tonalità del brano*; otherwise leave *Qualsiasi nota* (any note). It is saved with the song and is in the WAV export. For one voice at a time, not for choirs or whole songs; you hear it when you play back, not while you sing.
- **Change the melody**: once a track has a voice, **Voce** shows it as notes, a block for each one with the note autotune takes it to. The grey line is what you sang, the white one what you hear. **Drag a block up or down** to send that part of the voice to another note, even outside the key; it turns yellow. *Double-click*: automatic again. *Right-click*: split it in two, to give each half its own note. At the top right it says what is sung and where it goes at the playhead. Best within about 5 semitones: further away the voice sounds artificial. Saved with the song.

Voices are audio clips: how to cut, move and duplicate them is in [Audio files](USER_GUIDE.md#audio-files).

## How it works

It is signal processing, not AI, and it needs no download. The app finds the pitch every 5 ms (YIN), pulls it to the nearest note of the key, and rebuilds the voice from its own periods (TD-PSOLA), so length and timbre stay. Breaths, consonants and silence are left untouched. The code is in [`src/Autotune.h`](../src/Autotune.h).

| Character | Time to reach the note | Good for |
|---|---|---|
| *Naturale* (natural) | 80 ms | Keeping vibrato and slides |
| *Deciso* (strong) | 25 ms | A voice clearly in tune |
| *Robot* | Immediate | The famous effect |
