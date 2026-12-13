"""Splits a song into its elements: bass, guitar, piano, voice, the rest, and the drums piece by piece (cymbals included).

    python separa.py <song> <output folder> <models folder>
    python separa.py                                           checks itself, no models needed

The Split tab of the app runs it (src/Separate.h says with which packages). It writes Audio/<element>.wav, a song with one
track per element found, and elements.json for the tab, last: if it is there, everything is.
Output for the app: "@ <0..1> <what it is doing>"; if it fails, the last line says why.
"""
import json
import logging
import pathlib
import sys
import traceback

import numpy as np

SR = 44100  # what both models were trained at
MAX_MINUTES = 10  # as much audio as a track of the app takes in one go
BAND, DRUMS = "BS-Roformer-SW.ckpt", "MDX23C-DrumSep-aufr33-jarredou.ckpt"
NAMES = {  # in the order of the tracks; the second track is the app's drum track
    "bass": "Bass", "kick": "Kick", "snare": "Snare", "toms": "Toms", "hh": "Hi-hat", "ride": "Ride", "crash": "Crash",
    "guitar": "Guitar", "piano": "Piano", "vocals": "Voice", "other": "Other",
}
FOUND_DB = -30.0  # an element is there if its loudest second is above this, from the level of the whole song. In six songs whose instruments we know the quietest real one was at -24, the absent ones below -70; but open hi-hats can leave a false ride at -22
STRIP = 400  # points of the activity drawn in the tab


def say(part, text):
    print(f"@ {part:.3f} {text}", flush=True)


def db(power):
    return 10 * np.log10(power + 1e-12)


def describe(x, song_power):
    """(samples, 2) -> is it there, its level from the whole song's (dB), its peaks over time (0..1 of its own loudest)."""
    power = (x ** 2).mean(1)
    loudest = max(power[i:i + SR].sum() / SR for i in range(0, len(power), SR // 2))
    peaks = np.array([np.abs(p).max(initial=0) for p in np.array_split(x, STRIP)])
    return {"found": bool(db(loudest) - db(song_power) > FOUND_DB), "db": round(float(db(power.mean()) - db(song_power)), 1),
            "peaks": [round(float(p), 3) for p in peaks / max(peaks.max(), 1e-9)]}


def split(model, x, models, start, end, text):
    """{element: (samples, 2)} as the model names them, at the level they have in x."""
    import torch
    from audio_separator.separator import Separator
    from audio_separator.separator.architectures import mdxc_separator

    def progress(steps):  # in place of the library's progress bar
        for i, step in enumerate(steps):
            say(start + (end - start) * i / len(steps), text)
            yield step

    mdxc_separator.tqdm = progress
    gain = 0.5 / max(np.abs(x).max(), 1e-9)  # the library lowers each element above full scale by itself: leave it room
    for processor in (False, True):
        separator = Separator(model_file_dir=str(models), log_level=logging.ERROR, normalization_threshold=1.0, use_autocast=True)
        if processor:
            separator.torch_device = torch.device("cpu")
        try:
            separator.load_model(model)
            return {name: y / gain for name, y in separator.separate_numpy((x * gain).astype(np.float32), SR).items()}
        except (Exception, SystemExit):  # the library hides torch's own error behind others, or just leaves
            if processor or "out of memory" not in traceback.format_exc():
                raise
            text += " (the graphics card is full: using the processor, much slower)"
            say(start, text)


def main(song, out, models):
    import librosa
    import soundfile

    say(0.0, "Reading the song")
    try:
        seconds = soundfile.info(song).duration
    except soundfile.LibsndfileError:
        sys.exit("it can't be read as WAV, MP3, FLAC, Ogg or AIFF")
    if seconds > MAX_MINUTES * 60:
        sys.exit(f"the song lasts {seconds / 60:.0f} minutes: the most is {MAX_MINUTES}")
    x = np.atleast_2d(librosa.load(song, sr=SR, mono=False)[0])
    x = (x[:2] if len(x) > 1 else np.repeat(x, 2, 0)).T
    power = float((x ** 2).mean())
    if power < 1e-10:
        sys.exit("the song is silent")

    models.mkdir(parents=True, exist_ok=True)
    if not all((models / m).exists() for m in (BAND, DRUMS)):
        say(0.0, "Downloading the two models (1.1 GB, only this time)")
    say(0.02, "Loading")
    parts = split(BAND, x, models, 0.05, 0.65, "Separating the instruments")
    parts |= split(DRUMS, parts.pop("drums"), models, 0.7, 0.95, "Separating the drums")

    say(0.95, "Saving")
    gain = min(1.0, 0.98 / max(np.abs(p).max() for p in parts.values()))  # one for all: together they still make the song
    (out / "Audio").mkdir(parents=True)
    elements = []
    for key, name in NAMES.items():
        e = {"name": name, "file": f"{key}.wav", **describe(parts[key], power)}
        if e["found"]:
            soundfile.write(out / "Audio" / e["file"], parts[key] * gain, SR, subtype="PCM_24")
        elements.append(e)
    tracks = [{"name": e["name"], "audio": e["file"]} for e in elements if e["found"]]
    (out / f"{out.name}.lmsong").write_text(json.dumps({"format": "LocalMIDIStudio.song", "version": 1, "metronome": False, "tracks": tracks}), "utf-8")
    (out / "elements.json").write_text(json.dumps({"elements": elements}), "utf-8")
    say(1.0, "Done")


def check():
    t = np.arange(4 * SR) / SR
    tone = np.sin(2 * np.pi * 440 * t)[:, None].repeat(2, 1)
    song = float((tone ** 2).mean())
    assert describe(tone, song)["found"] and abs(describe(tone, song)["db"]) < 0.01
    once = tone * (t < 0.5)[:, None] * 0.1  # one crash in a whole song still counts...
    assert describe(once, song)["found"] and describe(once, song)["peaks"][-1] == 0
    assert not describe(tone * 0.005, song)["found"] and not describe(tone * 0, song)["found"]  # ...a leak or silence doesn't
    print("ok")


if __name__ == "__main__":
    if len(sys.argv) == 1:
        check()
    else:
        main(sys.argv[1], *map(pathlib.Path, sys.argv[2:4]))
