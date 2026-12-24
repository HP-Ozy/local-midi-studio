"""Three packs of instruments computed from formulas: no recordings, no samples, nothing to download.

    python tools/instruments.py                 builds them all
    python tools/instruments.py cassa pista     only these

cassa   four-on-the-floor pop: drum kit, bass, wide synth, lead, pluck, a sung "ah" without words
buio    dark hip hop: dry drum kit, a growl for low riffs
pista   racing hip hop: an engine that plays notes, a harder kick and snare, the noises of a circuit
        (starter, gears, limiter, cars going by, brakes, wheel gun, starting lights, crowd)

They go in the app's library folder as .sfz: Strumento > the pack's name, or Carica strumento. Needs numpy and scipy.
"""
import os
import pathlib
import sys
import wave

import numpy as np
from scipy.signal import butter, resample_poly, sosfilt

SR = 48000
tau = 2 * np.pi
START, LOOP = 1.0, 2.0


def library():
    """The app's library folder (same rule as Library::folder)."""
    saved = pathlib.Path(os.environ["APPDATA"]) / "LocalMIDIStudio" / "library-folder.txt"
    folder = pathlib.Path(saved.read_text("utf-8").strip()) if saved.is_file() else pathlib.Path()
    return folder if folder.is_absolute() and folder.is_dir() else pathlib.Path.home() / "Documents/LocalMIDIStudio/Instruments"


OUT = library()  # the folder of the pack being built

# ---------------------------------------------------------------- tools


def hz(n):
    return 440 * 2 ** ((n - 69) / 12)


def secs(d):
    return np.arange(int(d * SR)) / SR


def ramp(t, a):
    """0 -> 1 in a seconds, without corners."""
    return 0.5 - 0.5 * np.cos(np.pi * np.clip(t / a, 0, 1))


def per(f):
    """The nearest frequency that fits LOOP a whole number of times."""
    return round(f * LOOP) / LOOP


def drift(t, rng, depth):
    """Slow human unsteadiness around 1."""
    return 1 + depth * sum(np.sin(tau * k / LOOP * t + rng.uniform(0, tau)) for k in range(1, 8)) / 3


def stereo(x, pan):
    return np.stack([x * np.cos((pan + 1) * np.pi / 4), x * np.sin((pan + 1) * np.pi / 4)])


def noise(n, rng, lo, hi):
    return sosfilt(butter(2, [lo, min(hi, 21000)], "band", fs=SR, output="sos"), rng.standard_normal(n))


def save(name, x):
    """16-bit WAV, peak -1 dBFS."""
    x = np.atleast_2d(x)
    x = x / np.max(np.abs(x)) * 0.89
    path = OUT / name
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(len(x)); w.setsampwidth(2); w.setframerate(SR)
        w.writeframes((x.T * 32767).round().astype("<i2").tobytes())


def instrument(name, layers, lo, hi, step, release, takes=1, veltrack=100, loop=True):
    """layers: [(lovel, hivel, sound, dB)]. One recording every `step` keys, `takes` alternate ones (played in turn)."""
    sfz = [f"// {name}: made by tools/instruments.py", f"<global> ampeg_release={release} amp_veltrack={veltrack}"
           + (f" loop_mode=loop_continuous loop_start={int(START * SR)} loop_end={int((START + LOOP) * SR) - 1}" if loop else "")]
    for li, (lovel, hivel, sound, db) in enumerate(layers):
        for root in range(lo, hi + 1, step):
            for k in range(takes):
                wav = f"{name}/{root}-{li}{k}.wav"
                save(wav, sound(root, np.random.default_rng([root, li, k])))
                sfz.append(f"<region> sample={wav} pitch_keycenter={root} lokey={root - step // 2} hikey={root + (step - 1) // 2} lovel={lovel} hivel={hivel} volume={db}"
                           + (f" seq_length={takes} seq_position={k + 1}" if takes > 1 else ""))
    return sfz


def write(name, sfz):
    (OUT / f"{name}.sfz").write_text("\n".join(sfz) + "\n", "utf-8")
    print(f"{OUT.name}/{name}")


# ---------------------------------------------------------------- drums: kick, snare and hat are functions of a few numbers


def kick(p, rng, dur=0.5):
    """A falling sine: f is where it settles; two falls (a thump and a click), an envelope that holds and then closes."""
    f, thump, t_thump, click, t_click, hold, close, drive, hiss_, t_hiss = p
    t = secs(dur)
    freq = f + thump * np.exp(-t / t_thump) + click * np.exp(-t / t_click)
    env = np.where(t < hold, 1 - 0.15 * t / hold, 0.85 * np.exp(-(np.maximum(0, t - hold) / close) ** 1.3))
    y = np.tanh(10 ** (drive / 20) * np.sin(tau * np.cumsum(freq) / SR) * env)
    return y + 10 ** (hiss_ / 20) * noise(len(t), rng, 3000, 14000) * np.exp(-t / t_hiss)


def snare(p, rng, dur=0.5):
    """A rim-like knock with a clap around it: ringing modes, and two or three bursts of noise a few milliseconds apart."""
    ring, t_ring, ring2, body_f, body_db, centre, width, air_db, gap, t_noise, hold, noise_db = p
    t = secs(dur)
    y = np.exp(-t / t_ring) * (np.sin(tau * ring * t) + 0.6 * np.sin(tau * ring * ring2 * t + 1)) + 10 ** (body_db / 20) * np.exp(-t / 0.03) * np.sin(tau * body_f * t * (1 + 0.1 * np.exp(-t / 0.01)))
    env = sum(g * (t >= k * gap) * np.exp(-np.maximum(0, t - k * gap) / (0.006 if k < 2 else t_noise)) for k, g in ((0, 0.8), (1, 0.8), (2, 1)))
    gate = 1 / (1 + np.exp((t - hold) / 0.008))
    n = noise(len(t), rng, centre / 2 ** width, centre * 2 ** width) + 10 ** (air_db / 20) * noise(len(t), rng, 5000, 16000)
    return (y + 10 ** (noise_db / 20) * n * env) * gate


def hat(p, rng, dur=0.5):
    """Six square waves that never agree (the old drum machine's trick) and noise, through a narrow high band."""
    base, centre, width, t_fast, t_slow, slow_db, noise_db = p
    t = secs(dur)
    metal = sum(np.sign(np.sin(tau * base * k * t + rng.uniform(0, tau))) for k in (1, 1.342, 1.2312, 1.6532, 1.9523, 2.1523))
    x = metal + 10 ** (noise_db / 20) * rng.standard_normal(len(t))
    x = sosfilt(butter(3, [centre / 2 ** width, min(21500, centre * 2 ** width)], "band", fs=SR, output="sos"), x)
    return x * (np.exp(-t / t_fast) + 10 ** (slow_db / 20) * np.exp(-t / t_slow)) * ramp(t, 0.0006)


def open_hat(p, rng):
    q = list(p)
    q[3], q[4], q[5] = 0.06, 0.16, -3
    return hat(q, rng, 0.6)


def rim(rng):
    t = secs(0.2)
    return np.exp(-t / 0.012) * (np.sin(tau * 1720 * t) + 0.7 * np.sin(tau * 2630 * t)) + 0.3 * noise(len(t), rng, 2000, 9000) * np.exp(-t / 0.004)


def impact(rng):
    t = secs(4)
    low = np.sin(tau * np.cumsum(34 + 60 * np.exp(-t / 0.12)) / SR) * np.exp(-t / 0.9)
    dust = np.stack([noise(len(t), rng, 80, 2500) for _ in "LR"]) * np.exp(-t / 0.7)
    return (np.tanh(2 * low) + 0.5 * dust) * np.clip((4 - t) / 1, 0, 1)


def riser(rng, dur=4.0):
    """Noise whose band climbs two octaves and a half; the last moment is silence, so what follows hits harder."""
    t, out = secs(dur), []
    for _ in "LR":
        x, y, step = rng.standard_normal(len(t)), [], 2400
        zi = np.zeros((1, 2))
        for i in range(0, len(t), step):
            c = 500 * 2 ** (3.2 * i / len(t))
            part, zi = sosfilt(butter(1, [c / 1.5, c * 1.5], "band", fs=SR, output="sos"), x[i:i + step], zi=zi)
            y.append(part)
        out.append(np.concatenate(y))
    return np.stack(out) * (t / dur) ** 2.2 * np.clip((dur - 0.06 - t) / 0.02, 0, 1)


def reverse(rng):  # a cymbal breathed in
    t = secs(1.6)
    return (np.stack([noise(len(t), rng, 2500, 14000) for _ in "LR"]) * np.exp(-t / 0.35))[:, ::-1]


KEYS = {"kick": 36, "rim": 37, "snare": 38, "hat": 42, "open": 46, "impact": 49, "riser": 51, "reverse": 53,
        "tom_lo": 43, "tom_mid": 45, "tom_hi": 47, "ride": 52, "crash": 55}

# ---------------------------------------------------------------- cassa

CASSA_KICK = [41.63, 142.46, 0.0208, 386.65, 0.0023, 0.0349, 0.0485, 13.55, -19.92, 0.0167]
CLAP = [900.0, 0.006, 1.6, 205.0, -3.0, 1700.0, 1.1, 2.0, 0.009, 0.055, 0.12, 4.0]  # a deep drum under a clap
CASSA_HAT = [337.36475, 7278.30609, 0.46971, 0.01574, 0.11847, -26.49928, -8.10822]


def saws(n, rng, voices, cents, bright):
    """Detuned saws spread between the ears; bright: Hz where the high harmonics start to fade."""
    t, y = secs(START + LOOP), 0
    for v in np.linspace(-1, 1, voices):
        f, x = per(hz(n) * 2 ** (v * cents / 1200)), 0
        for k in range(1, int(min(9000, 6 * bright) / f) + 1):
            x = x + np.sin(tau * k * f * t + rng.uniform(0, tau)) / k / np.sqrt(1 + (k * f / bright) ** 4)
        y = y + stereo(x, 0.9 * v)
    return y


def synth(n, rng):  # the chords
    return saws(n, rng, 7, 14, 1500) * ramp(secs(START + LOOP), 0.008)


def solo(n, rng):  # doubles the tune in the choruses
    return saws(n, rng, 5, 10, 3200) * ramp(secs(START + LOOP), 0.004)


def pizzico(n, rng):
    """A synth pluck: the filter shuts at once, so every harmonic dies sooner than the one below."""
    t, y = secs(1.6), 0
    for side in (-1, 1):
        f = hz(n) * 2 ** (side * 5 / 1200)
        y = y + stereo(sum(np.sin(tau * k * f * t + rng.uniform(0, tau)) / k * np.exp(-t * (2.2 + 1.5 * k)) for k in range(1, int(min(14000 / f, 40)) + 1)), 0.6 * side)
    return y * ramp(t, 0.002)


def basso(n, rng):
    """One saw, nearly all in its first two harmonics, that bites and then darkens."""
    t = secs(START + LOOP)
    f = per(hz(n))
    y = sum(10 ** (d / 20) * np.sin(tau * k * f * t) * (1 + (k > 2) * 1.6 * np.exp(-t / 0.07)) for k, d in enumerate((0, 0, -9, -17, -24, -29, -34, -38), 1))
    return np.tanh(1.2 * y / np.max(np.abs(y))) * ramp(t, 0.004)


def voce(n, rng):
    """A sung 'ah' without words: a bright source through a mouth, that slides into the note and trembles when it is held."""
    t, y = secs(START + LOOP), 0
    rate = 5.5
    dep = 0.009 * np.clip((t - 0.25) / 0.4, 0, 1)
    for cents, pan, gain in ((0, 0, 1), (-9, -0.8, 0.4), (9, 0.8, 0.4)):
        f = per(hz(n) * 2 ** (cents / 1200))
        phase = tau * (f * t - f * 0.05 * 0.025 * (1 - np.exp(-t / 0.025))) + f * dep / rate * np.sin(tau * rate * t + cents)
        x = 0
        for k in range(1, int(8000 / f) + 1):
            fk = k * f
            mouth = 0.3 + sum(a * np.exp(-(np.log2(fk / c) / w) ** 2) for c, w, a in ((480, 0.6, 0.9), (1050, 0.35, 0.4), (2700, 0.25, 0.35), (3600, 0.25, 0.2)))
            x = x + mouth * k ** -0.8 * np.sin(k * phase + rng.uniform(0, tau))
        y = y + stereo(x * drift(t, rng, 0.05), pan) * gain
    return y * ramp(t, 0.018)


def tom(f):
    def sound(rng):
        t = secs(0.6)
        return np.tanh(1.5 * np.sin(tau * np.cumsum(f * (1 + 0.6 * np.exp(-t / 0.03))) / SR) * np.exp(-t / 0.13)) + 0.15 * noise(len(t), rng, 800, 6000) * np.exp(-t / 0.01)
    return sound


def cymbal(dur, close, lo):
    def sound(rng):
        t = secs(dur)
        metal = sum(np.sin(tau * f * t + rng.uniform(0, tau)) for f in rng.uniform(lo, 11000, 60)) / 8
        return np.stack([metal + noise(len(t), rng, lo, 15000) for _ in "LR"]) * np.exp(-t / close) * ramp(t, 0.001) * np.clip((dur - t) / 0.1, 0, 1)
    return sound


def cassa():
    kit = {"kick": lambda r: kick(CASSA_KICK, r), "snare": lambda r: snare(CLAP, r), "hat": lambda r: hat(CASSA_HAT, r), "open": lambda r: open_hat(CASSA_HAT, r), "impact": impact, "riser": riser,
           "reverse": reverse, "tom_lo": tom(82), "tom_mid": tom(110), "tom_hi": tom(147), "ride": cymbal(0.5, 0.09, 4500), "crash": cymbal(2.4, 0.6, 2500)}
    sfz = ["// batteria: made by tools/instruments.py", "<global> loop_mode=one_shot"]
    for name, sound in kit.items():
        takes = 1 if name == "kick" else 4 if name in ("hat", "open", "snare", "ride") else 2
        for k in range(takes):
            save(f"batteria/{name}-{k}.wav", sound(np.random.default_rng([KEYS[name], k])))
            sfz.append(f"<region> sample=batteria/{name}-{k}.wav key={KEYS[name]} seq_length={takes} seq_position={k + 1}" + (" group=1 off_by=1" if name in ("hat", "open") else ""))
    write("batteria", sfz)
    write("basso", instrument("basso", [(1, 127, basso, 0)], 26, 53, 3, 0.03, veltrack=60))
    write("synth", instrument("synth", [(1, 127, synth, 0)], 46, 82, 3, 0.12, veltrack=60))
    write("solo", instrument("solo", [(1, 127, solo, 0)], 55, 94, 3, 0.12, veltrack=60))
    write("pizzico", instrument("pizzico", [(1, 127, pizzico, 0)], 52, 94, 3, 0.15, veltrack=80, loop=False))
    write("voce", instrument("voce", [(1, 127, voce, 0)], 47, 89, 3, 0.09, veltrack=60))


# ---------------------------------------------------------------- buio

BUIO_KICK = [53.8, 155.18, 0.0153, 166.82, 0.0047, 0.0308, 0.0476, 14.01, -14.94, 0.0184]
BUIO_SNARE = [1244.6, 0.0194, 1.664, 274.88, -10.12, 944.02, 1.581, -10.72, 0.0085, 0.0796, 0.1226, 9.83]
BUIO_HAT = [410.0, 11800.0, 0.55, 0.012, 0.05, -14.0, 8.0]  # short and very high, so the rest can stay dark


def ringhio(n, rng):
    """A growl for low riffs: narrow saws crushed together, then a filter that shuts like a mouth."""
    t = secs(START + LOOP)
    x = np.tanh(1.6 * saws(n, rng, 3, 9, 900))
    dull = np.tanh(1.6 * saws(n, np.random.default_rng(n), 3, 9, 260))
    bite = 0.25 + 0.75 * np.exp(-t / 0.16)
    return (x * bite + dull * (1 - bite)) * ramp(t, 0.005)


def buio():
    kit = {"kick": lambda r: kick(BUIO_KICK, r), "snare": lambda r: snare(BUIO_SNARE, r), "hat": lambda r: hat(BUIO_HAT, r), "open": lambda r: open_hat(BUIO_HAT, r), "rim": rim,
           "impact": impact, "riser": riser, "reverse": reverse}
    sfz = ["// batteria: made by tools/instruments.py", "<global> loop_mode=one_shot"]
    for name, sound in kit.items():
        takes = {"kick": 1, "hat": 6, "snare": 4}.get(name, 2)
        for k in range(takes):
            save(f"batteria/{name}-{k}.wav", sound(np.random.default_rng([KEYS[name], k])))
            sfz.append(f"<region> sample=batteria/{name}-{k}.wav key={KEYS[name]} seq_length={takes} seq_position={k + 1}" + (" group=1 off_by=1" if name in ("hat", "open") else ""))
    write("batteria", sfz)
    write("ringhio", instrument("ringhio", [(1, 127, ringhio, 0)], 38, 71, 3, 0.06, veltrack=70))


# ---------------------------------------------------------------- pista: the engine

FX = {"griglia": 36, "lancio": 38, "sgasata": 40, "limitatore": 41, "passa_dx": 43, "passa_sx": 45,
      "minimo": 46, "frenata": 47, "pistola": 48, "luce": 50, "via": 52, "folla": 53, "urlo": 55}
CIRCUITS = ((104, 43), (110, 42), (107, 40))  # one set of noises for each tempo (BPM) and key (the note of its second octave: G, F#, E)


def exhaust(f):
    """How loud the pipe lets each frequency out."""
    return 0.12 + sum(a * np.exp(-(np.log2(np.maximum(f, 1) / c) / w) ** 2) for c, w, a in ((230, 0.8, 1.0), (720, 0.5, 0.8), (1600, 0.45, 0.55), (3300, 0.5, 0.3)))


def engine(f, load, rng):
    """f: explosions per second, load: how open the throttle is (0-1), both sample by sample. Cylinders are never equal: that is the half orders."""
    phase, y = tau * np.cumsum(f) / SR, 0
    for k in np.concatenate([[0.25, 0.5, 0.75, 1.5, 2.5, 3.5], np.arange(1, 41)]):
        fk = k * f
        if fk.min() > 12000:
            break
        gain = (0.45 if k % 1 else 1) * k ** -0.6 * exhaust(fk) * (0.25 + 0.75 * load ** (1 + fk / 2500)) * np.clip((13000 - fk) / 2000, 0, 1)
        y = y + gain * np.sin(k * phase + rng.uniform(0, tau))
    y = y + 0.5 * noise(len(f), rng, 400, 7000) * (0.5 + 0.5 * np.sin(phase)) ** 2 * load
    return np.tanh(1.3 * y) * (0.35 + 0.65 * load)


def curve(points, beat, beats):
    """[(beat, value)] -> sample by sample, straight lines in between."""
    return np.interp(secs(beats * beat) / beat, *zip(*points))


def both(f, load, seed):
    """The same engine heard by two ears a little apart."""
    return np.stack([engine(f, load, np.random.default_rng([seed, ear])) for ear in (0, 1)])


def shake(n, rng, depth):
    """Uneven running: slow random steps, joined."""
    k = n // 1500 + 2
    return 1 + depth * np.interp(np.arange(n), np.arange(k) * 1500, rng.standard_normal(k))


def motore(n, rng):
    """The riff's instrument: a throttle opened on every note, through an amplifier that cannot take it. It loops, so every order has to fit."""
    t = np.arange(int(4 * SR * (START + LOOP + 0.05))) / (4 * SR)  # four times finer, or the distortion whistles; the bit too much is cut after
    f, half = per(hz(n)), per(hz(n) / 2)
    rise = -0.03 * f * 0.03 * np.exp(-t / 0.03)  # it arrives from just below
    y = 0
    for cents, pan in ((0, 0), (-8, -0.9), (8, 0.9)):
        g = per(f * 2 ** (cents / 1200))
        x = 0
        for k in range(1, int(min(40, 9000 / g)) + 1):
            x = x + k ** -0.7 * exhaust(k * g) * (0.5 + 0.5 * np.exp(-t * k * g / 900)) * np.sin(tau * k * (g * t + rise) + rng.uniform(0, tau))
        y = y + stereo(x, pan) * (1 if pan == 0 else 0.6)
    y = y / np.sqrt(np.mean(y ** 2)) * (1 + 0.5 * np.sin(tau * half * t)) * (1 + 0.8 * np.exp(-t / 0.05))
    y = resample_poly(np.tanh(2.2 * y + 0.4), 1, 4, axis=1)[:, :len(secs(START + LOOP))]
    y = sosfilt(butter(2, [45, 7500], "band", fs=SR, output="sos"), y)
    return (y + 0.8 * sosfilt(butter(1, [1100, 3200], "band", fs=SR, output="sos"), y)) * ramp(secs(START + LOOP), 0.002)


# ---------------------------------------------------------------- pista: drums


def hard_kick(rng):
    """The kick of buio with a knock and a crack on top. They come after the saturation, which would swallow them."""
    y, t = kick(BUIO_KICK, rng), secs(0.5)
    knock = np.sin(tau * np.cumsum(260 + 2600 * np.exp(-t / 0.007)) / SR) * np.exp(-t / 0.016)
    crack = noise(len(t), rng, 1500, 8000) * np.exp(-t / 0.006)
    return np.tanh(1.5 * y) + 0.75 * np.tanh(2 * knock) + 0.45 * crack / np.abs(crack).max()


def hard_snare(rng):
    """The snare of buio, crushed with a short drum and a sheet of noise; its own first crack stays whole on top."""
    y, t = snare(BUIO_SNARE, rng), secs(0.5)
    y = y / np.abs(y).max()
    drum = np.sin(tau * np.cumsum(210 + 180 * np.exp(-t / 0.01)) / SR) * np.exp(-t / 0.035)
    sheet = noise(len(t), rng, 1200, 10000) * np.exp(-t / 0.08)
    return (0.55 * np.tanh(3 * (y + 0.3 * drum + 0.7 * sheet / np.abs(sheet).max())) + 0.8 * y * np.exp(-t / 0.02)) * np.clip((0.5 - t) / 0.1, 0, 1)


# ---------------------------------------------------------------- pista: the circuit. low: explosions a second at rest, in key; beat: seconds


def griglia(low, beat):
    """Four bars: the starter, the engine catches, two blips, then the revs climb and wait for the lights. The last half beat is silence."""
    f = curve([(0, 0.35), (1.9, 0.4), (2.2, 2.6), (3.2, 0.7), (5, 0.6), (5.2, 2.8), (5.9, 0.9), (6.2, 3.2), (7.3, 0.8), (9, 0.8), (11.5, 3), (14, 4), (15.5, 4)], beat, 16)
    load = curve([(0, 0), (1.9, 0), (2, 1), (2.4, 0.2), (5, 0.15), (5.1, 1), (5.4, 0.1), (6, 0.1), (6.1, 1), (6.5, 0.1), (9, 0.2), (11, 0.8), (14, 1), (15.45, 1), (15.5, 0)], beat, 16)
    rng, t = np.random.default_rng(1), secs(16 * beat) / beat
    chop = np.where((t > 13) & (t < 15.5), 0.35 + 0.65 * (t * 8 % 1 < 0.6), 1)  # the limiter, in thirty-seconds
    y = both(low * f * shake(len(t), rng, 0.012), load, 1) * chop * (t > 1.9) * (t < 15.5)
    whirr = np.sin(tau * np.cumsum(210 + 40 * np.sin(tau * t * 4)) / SR) * (0.6 + 0.4 * np.sin(tau * t * 4)) + 0.4 * noise(len(t), rng, 500, 4000)
    return y + 0.25 * whirr * (t > 0.2) * (t < 1.95)


def lancio(low, beat):
    """Four bars, four gears: each climbs higher than the one before, the last ends on the fifth and is cut half a beat early."""
    gears = ((0, 4, 1, 2), (4, 8, 1.5, 3), (8, 12, 2, 4), (12, 15.5, 3, 6))
    f = curve([p for a, b, lo, hi in gears for p in ((a + 0.12, lo), (b, hi))], beat, 16)
    load = curve([p for a, b, _, _ in gears for p in ((a, 0.1), (a + 0.12, 0.7), (b - 0.05, 1))], beat, 16)
    t = secs(16 * beat) / beat
    chop = np.where(t > 14, 0.3 + 0.7 * (t * 8 % 1 < 0.6), 1)
    return both(low * f, load, 2) * chop * (0.35 + 0.65 * t / 16) * np.clip((15.5 - t) / 0.02, 0, 1)


def sgasata(low, beat):  # two blips in half a bar
    f = curve([(0, 1), (0.25, 4), (0.8, 1.4), (1, 1.4), (1.3, 5), (2, 1.6)], beat, 2)
    return both(low * f, curve([(0, 0.3), (0.05, 1), (0.3, 1), (0.4, 0.15), (1, 0.15), (1.05, 1), (1.4, 1), (1.5, 0.2), (1.9, 0.1), (2, 0)], beat, 2), 3)


def limitatore(low, beat):  # half a bar with the needle in the red: the spark goes and comes back in time
    t = secs(2 * beat) / beat
    rate = np.where(t < 1, 4, 8)
    on = t * rate % 1
    return both(low * 4 * (1 - 0.1 * on), np.where(on < 0.55, 1.0, 0.12), 4) * np.clip(on / 0.04, 0, 1) * np.clip((1.95 - t) / 0.03, 0, 1)


def passa(low, side):
    """A car that goes by at 270 km/h: pitch, loudness and ear follow its real position."""
    t = secs(3.2)
    x = 75 * (t - 1.1)  # metres past us; we stand 9 m from the road
    away = np.hypot(x, 9)
    f = low * 4 / (1 + 75 * x / away / 343)
    y = engine(f, np.ones(len(t)), np.random.default_rng(5)) + 0.5 * noise(len(t), np.random.default_rng(6), 200, 5000) * (9 / away) ** 0.5
    pan = side * x / away
    return np.stack([y * np.cos((pan + 1) * np.pi / 4), y * np.sin((pan + 1) * np.pi / 4)]) * (9 / away) ** 0.9 * ramp(t, 0.2) * np.clip((3.2 - t) / 0.5, 0, 1)


def minimo(low, beat):  # it waits in the pits for four bars, then gets one blip
    n = len(secs(16 * beat))
    f = curve([(0, 0.6), (13, 0.6), (13.4, 3), (14.6, 0.9), (16, 0.7)], beat, 16) * shake(n, np.random.default_rng(7), 0.02)
    load = curve([(0, 0), (0.5, 0.35), (13, 0.35), (13.1, 1), (13.5, 0.2), (15, 0.2), (16, 0)], beat, 16)
    return both(low * f, load, 7)


def frenata(rng):
    """Tyres that slide: rubber sticks and lets go, a few close whistles that tremble together."""
    t = secs(1.15)
    f = (1150 - 260 * t) * shake(len(t), rng, 0.02)
    p, y = tau * np.cumsum(f) / SR, []
    for _ in "LR":
        x = sum(a * np.sin(k * p + 1.5 * np.sin(tau * 63 * t) + rng.uniform(0, tau)) for k, a in ((1, 1), (1.07, 0.6), (2.02, 0.5), (3.05, 0.3)))
        y.append(x * shake(len(t), rng, 0.2) + 0.9 * noise(len(t), rng, 900, 5000))
    return np.stack(y) * ramp(t, 0.03) * np.clip((1.15 - t) / 0.2, 0, 1)


def pistola(rng):
    """The wheel gun of a pit stop: a turbine that spins up and a hammer thirty times a second."""
    t = secs(0.42)
    spin = np.sin(tau * np.cumsum(500 + 1500 * ramp(t, 0.3)) / SR)
    hammer = np.exp(-(t * 30 % 1) * 6)
    y = 0.5 * np.sign(spin) * 0.4 + 0.3 * spin + hammer * (np.sin(tau * 1900 * t) + 0.6 * np.sin(tau * 3170 * t) + noise(len(t), rng, 1500, 9000))
    return y * ramp(t, 0.004) * np.clip((0.42 - t) / 0.05, 0, 1)


def luce(f, dur):  # a light of the starting grid
    t = secs(dur)
    return (np.sin(tau * f * t) + 0.35 * np.sin(tau * 2 * f * t) + 0.25 * np.sin(tau * 3 * f * t)) * ramp(t, 0.003) * np.clip((dur - t) / 0.03, 0, 1)


def shout(rng, voices, dur, fall):
    """Many throats on an open 'e', each with its own note, moment and place."""
    t, y = secs(dur), 0
    for _ in range(voices):
        late, f = rng.uniform(0, 0.05), rng.uniform(130, 330)
        s = np.maximum(0, t - late)
        fr = f * (1 + 0.12 * ramp(s, 0.06) - fall * s / dur) * shake(len(t), rng, 0.008)
        p, x = tau * np.cumsum(fr) / SR, 0
        for k in range(1, int(5000 / f)):
            x = x + k ** -0.5 * sum(a * np.exp(-(np.log2(k * f / c) / w) ** 2) for c, w, a in ((620, 0.4, 1), (1750, 0.25, 0.6), (2600, 0.25, 0.4))) * np.sin(k * p + rng.uniform(0, tau))
        y = y + stereo(x * ramp(s, 0.025), rng.uniform(-1, 1)) * rng.uniform(0.5, 1)
    return y


def urlo(rng):
    t = secs(0.55)
    return np.tanh(0.25 * shout(rng, 22, 0.55, 0.25)) * np.exp(-np.maximum(0, t - 0.16) / 0.1)


def folla(rng):
    """The grandstand: a roar that swells and leaves, some whistles in it."""
    dur = 7.0
    t = secs(dur)
    y = np.stack([sum(a * noise(len(t), rng, lo, hi) * shake(len(t), rng, 0.25) for lo, hi, a in ((350, 900, 2.0), (900, 1900, 1.4), (2200, 3600, 0.5))) for _ in "LR"])
    y = y / y.std() + 0.5 * (v := shout(rng, 30, dur, 0.1)) / v.std()
    for _ in range(7):
        s = t - rng.uniform(0.5, 5)
        y = y + stereo(0.5 * np.sin(tau * np.cumsum(rng.uniform(1900, 2700) + 500 * np.sin(np.pi * np.clip(s / 0.5, 0, 1))) / SR) * np.sin(np.pi * np.clip(s / 0.5, 0, 1)), rng.uniform(-1, 1))
    return y * ramp(t, 1.2) * np.clip((dur - t) / 3.5, 0, 1)


def pista():
    write("motore", instrument("motore", [(1, 127, motore, 0)], 38, 71, 3, 0.05, veltrack=70))
    kit = ["// batteria: made by tools/instruments.py", "<global> loop_mode=one_shot"]
    for name, sound, takes in (("kick", hard_kick, 1), ("snare", hard_snare, 4)):
        for k in range(takes):
            save(f"batteria/{name}-{k}.wav", sound(np.random.default_rng([KEYS[name], k])))
            kit.append(f"<region> sample=batteria/{name}-{k}.wav key={KEYS[name]} seq_length={takes} seq_position={k + 1}")
    write("batteria", kit)
    shared = {"frenata": frenata, "pistola": pistola, "folla": folla, "urlo": urlo}
    for name, sound in shared.items():
        for k in range(2):
            save(f"circuito/{name}-{k}.wav", sound(np.random.default_rng([FX[name], k])))
    for i, (bpm, tonic) in enumerate(CIRCUITS, 1):
        beat, low, light = 60 / bpm, hz(tonic), hz(tonic + 36)
        own = {"griglia": griglia(low, beat), "lancio": lancio(low, beat), "sgasata": sgasata(low, beat), "limitatore": limitatore(low, beat), "minimo": minimo(low, beat),
               "passa_dx": passa(low, 1), "passa_sx": passa(low, -1), "luce": luce(light, 0.4 * beat), "via": luce(2 * light, 1.5 * beat)}
        sfz = [f"// circuito-{i}: made by tools/instruments.py, for {bpm} BPM", "<global> loop_mode=one_shot"]
        for name, x in own.items():
            save(f"circuito/{i}-{name}.wav", x)
            sfz.append(f"<region> sample=circuito/{i}-{name}.wav key={FX[name]}")
        sfz += [f"<region> sample=circuito/{name}-{k}.wav key={FX[name]} seq_length=2 seq_position={k + 1}" for name in shared for k in range(2)]
        write(f"circuito-{i}", sfz)


if __name__ == "__main__":
    packs = {f.__name__: f for f in (cassa, buio, pista)}
    chosen = sys.argv[1:] or list(packs)
    if unknown := [name for name in chosen if name not in packs]:
        sys.exit(f"No pack called {', '.join(unknown)}. There are: {', '.join(packs)}")
    for name in chosen:
        OUT = library() / name
        OUT.mkdir(parents=True, exist_ok=True)
        packs[name]()
