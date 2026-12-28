"""Seven packs of instruments computed from formulas: no recordings, no samples, nothing to download.

    python tools/instruments.py                 builds them all
    python tools/instruments.py cassa pista     only these

cassa   four-on-the-floor pop: drum kit, bass, wide synth, lead, pluck, a sung "ah" without words
buio    dark hip hop: dry drum kit, a growl for low riffs
pista   racing hip hop: an engine that plays notes, a harder kick and snare, the noises of a circuit
        (starter, gears, limiter, cars going by, brakes, wheel gun, starting lights, crowd)
phonk   drift phonk: a short clean kick, a far clap, a long bass
flusso  deep house: a soft kit with a finger snap, a bass and a lead that slide, dark chords
caraibi Caribbean: congas, clave, shaker and guiro, steel pan, nylon guitar, trumpets, trombones
bisca   half-time trap: two drum kits, two 808s that slide, electric piano, muted trumpet, clarinet, pipe organ,
        distorted power chords, plucked strings

They go in the app's library folder as .sfz: Strumento > the pack's name, or Carica strumento. Needs numpy and scipy.
"""
import os
import pathlib
import sys
import wave

import numpy as np
from scipy.signal import butter, fftconvolve, resample_poly, sosfilt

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


# ---------------------------------------------------------------- strings that are plucked, pipes that are blown


def band(x, lo, hi):
    return sosfilt(butter(2, [lo, min(hi, 22000)], "band", fs=SR, output="sos"), x)


def body(modes, tail=0.12, seed=1):
    """Impulse response of a wooden box: the direct sound plus its resonances (Hz, level)."""
    t, rng = secs(tail), np.random.default_rng(seed)
    ir = sum(g * np.exp(-t * f / 9) * np.sin(tau * f * t + rng.uniform(0, 1)) for f, g in modes) * 0.02
    ir[0] += 1
    return ir


def pluck(n, rng, strings, pos, slope, loss, dur, box, pick):
    """Plucked metal strings: each partial starts at the level the pluck point gives it and dies at its own speed."""
    t, y, f0 = secs(dur), 0, hz(n)
    pos *= rng.uniform(0.9, 1.1)
    for semi, cents, amp in strings:
        f = f0 * 2 ** ((semi + (cents + rng.uniform(-0.6, 0.6)) / 100) / 12)
        for k in range(1, 60):
            fk = k * f * np.sqrt(1 + 6e-5 * k * k)
            if fk > 17000:
                break
            d = loss * (f0 / 440) ** 0.5 + 0.16 * (fk / 1000) ** 1.7
            y = y + amp * np.sin(np.pi * k * pos) / k ** slope * (0.75 * np.exp(-d * t) + 0.25 * np.exp(-0.3 * d * t)) * np.sin(tau * fk * t)
    y = y + pick * band(rng.standard_normal(len(t)), 1800, 9000) * np.exp(-t / 0.004)
    return fftconvolve(y, box)[:len(t)] * np.clip((dur - t) / 0.08, 0, 1)


def hiss(t, rng, lo, hi):
    """Noise that repeats every LOOP seconds."""
    m = int(LOOP * SR)
    freq = np.fft.rfftfreq(m, 1 / SR)
    s = np.where((freq > lo) & (freq < hi), np.exp(1j * rng.uniform(0, tau, len(freq))), 0)
    x = np.fft.irfft(s, m)
    return np.resize(x / np.std(x), len(t))


def wind(n, rng, spectrum, attack, late, cents, rate, scoop, air):
    """A blown pipe. spectrum(k, Hz) -> level of harmonic k; late: how much later each higher one arrives."""
    t, f, rate = secs(START + LOOP), per(hz(n)), per(rate)
    depth = (2 ** (cents / 1200) - 1) * np.clip((t - 0.25) / 0.5, 0, 1)
    p = tau * f * (t - scoop * 0.03 * (1 - np.exp(-t / 0.03))) + f * depth / rate * np.sin(tau * rate * t)
    y = 0
    for k in range(1, 40):
        if k * f > 13000:
            break
        y = y + spectrum(k, k * f) * ramp(t, attack * (1 + late * (k - 1))) * np.sin(k * p + 0.3 * k * k)
    y = y / np.std(y[SR:])
    lo, hi, level, puff = air
    noise = hiss(t, rng, max(lo, f * 0.8), hi) * (level + puff * np.exp(-t / 0.025)) * ramp(t, 0.008)
    return (y * (1 + 4 * depth * np.sin(tau * rate * t)) + noise) * drift(t, rng, 0.035)


def peak(f, centre, octaves):
    return np.exp(-(np.log2(f / centre) / octaves) ** 2)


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
        "snap": 39, "tom_lo": 43, "tom_mid": 45, "tom_hi": 47, "ride": 52, "crash": 55}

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


# ---------------------------------------------------------------- phonk


def short_kick(rng):
    """A clean falling sine that leaves room: silent after a quarter of a second."""
    t = secs(0.34)
    y = np.sin(tau * np.cumsum(47 + 150 * np.exp(-t / 0.028) + 500 * np.exp(-t / 0.005)) / SR) * np.where(t < 0.09, 1, np.exp(-(np.maximum(0, t - 0.09) / 0.075) ** 1.4))
    return (np.tanh(1.5 * y) + 0.10 * noise(len(t), rng, 1200, 4500) * np.exp(-t / 0.004)) * np.clip((0.34 - t) / 0.03, 0, 1)


def far_clap(rng):  # far away
    return sosfilt(butter(2, 5000, fs=SR, output="sos"), snare(CLAP, rng))


def long_bass(n, rng):
    """No distortion; the upper harmonics swell and sink once a second."""
    t, f = secs(START + LOOP), per(hz(n))
    p = tau * f * (t - 0.02 * 0.25 * (1 - np.exp(-t / 0.02)))
    y = sum(10 ** (d / 20) * np.sin(k * p + 0.7 * k) * (1 if k < 3 else 1 + 0.4 * np.sin(tau * t + k)) for k, d in enumerate((0, -8, -8, -14, -16, -24, -30), 1))
    return y * ramp(t, 0.006)


def phonk():
    write("basso-pulito", instrument("basso-pulito", [(1, 127, long_bass, 0)], 26, 38, 1, 0.04, veltrack=40))
    kit = ["// batteria: made by tools/instruments.py", "<global> loop_mode=one_shot"]
    for name, sound in (("kick", short_kick), ("clap", far_clap)):
        key = 36 if name == "kick" else 38
        save(f"batteria/{name}.wav", sound(np.random.default_rng(key)))
        kit.append(f"<region> sample=batteria/{name}.wav key={key}")
    write("batteria", kit)


# ---------------------------------------------------------------- flusso

# semitones a note slides from: one recording each, chosen with velocity 100, 101... in this order (1-100: no slide)
BASS_SLIDES, LEAD_SLIDES = (0, -7, -4, -3, -2, -1, 1, 2, 3, 4), (0, -3, -2, 1, 2, 3, 4, 7)


def glide(f, slide, t, time):
    """Turns made by a note that comes from `slide` semitones away; it has arrived well before the loop."""
    return f * t + np.cumsum(f * (2 ** (slide * (1 - ramp(t - 0.01, time)) / 12) - 1)) / SR


def sliding_bass(slide):
    def play(n, rng):
        t = secs(START + LOOP)
        turns = glide(per(hz(n)), slide, t, 0.07)
        return np.tanh(0.5 * sum(10 ** (d / 20) * np.sin(tau * k * turns + 0.8 * k) for k, d in enumerate((0, 4, -5, -18, -29, -40), 1))) * ramp(t, 0.007)
    return play


def solista(slide):
    """Between a flute and a muted synth: two harmonics that count, a vibrato that comes late."""
    def play(n, rng):
        t, y = secs(START + LOOP), 0
        shake = 0.0007 * ramp(t - 0.25, 0.4) * np.sin(tau * 5 * t)  # seconds; five turns a second fit the loop
        for side in (-1, 1):
            turns = glide(per(hz(n) * 2 ** (side * 2 / 1200)), slide, t + shake * 220 / hz(n), 0.06)
            y = y + stereo(sum(10 ** (d / 20) * np.sin(tau * k * turns + rng.uniform(0, tau)) for k, d in enumerate((0, -6, -16, -32), 1)), 0.5 * side)
        breath = noise(len(t), rng, 500, 2500) * np.exp(-t / 0.03) * 0.12
        return (y + breath) * ramp(t, 0.018)
    return play


def accordi(n, rng):
    """Dark saws, wide, with a slower swell in the upper harmonics."""
    return saws(n, rng, 6, 9, 550) * ramp(secs(START + LOOP), 0.02)


def round_kick(rng):
    """Falls from 350 to 46 Hz, stays level for a tenth of a second and shuts at once."""
    t = secs(0.24)
    turns = np.cumsum(46 + 170 * np.exp(-t / 0.024) + 130 * np.exp(-t / 0.004)) / SR
    y = np.tanh(1.3 * np.sin(tau * turns)) * (1 - 2.5 * t) * np.clip((0.15 - t) / 0.035, 0, 1) ** 1.5 * ramp(t, 0.0015)
    return y + 0.02 * noise(len(t), rng, 700, 3000) * np.exp(-t / 0.006)


def soft_clap(rng):
    t = secs(0.3)
    body = noise(len(t), rng, 650, 1500) + 0.45 * noise(len(t), rng, 1500, 6000)
    return (body * (0.5 * np.exp(-t / 0.008) + (t > 0.011) * np.exp(-(t - 0.011) / 0.036)) + 0.5 * np.sin(tau * 215 * t) * np.exp(-t / 0.03)) * ramp(t, 0.001)


def snap(rng):
    """Fingers: they rub for a moment, then the middle one strikes the palm, whose hollow rings around 900 Hz."""
    t, f = secs(0.2), 900 * rng.uniform(0.96, 1.05)
    hit, rub = np.maximum(0, t - 0.006), 0.12 * noise(len(t), rng, 2500, 8000) * ramp(t, 0.005) * (t < 0.006)
    hollow = noise(len(t), rng, 0.65 * f, 1.5 * f) * np.exp(-hit / 0.032) + 0.25 * np.sin(tau * f * hit) * np.exp(-hit / 0.012)
    skin = 0.5 * noise(len(t), rng, 1400, 4500) * np.exp(-hit / 0.026) + 0.13 * noise(len(t), rng, 4500, 11000) * np.exp(-hit / 0.012)
    return rub + (hollow + skin) * (t >= 0.006) * np.clip((0.2 - t) / 0.03, 0, 1)


def soft_hat(length):
    def play(rng):
        t = secs(0.25)
        return sosfilt(butter(1, 7000, fs=SR, output="sos"), noise(len(t), rng, 2700, 12000)) * np.exp(-t / length) * ramp(t, 0.002) * np.clip((0.25 - t) / 0.03, 0, 1)
    return play


def kit_of(name, keys, sounds):
    """A drum kit: sounds is [(name, takes, sound)]; the takes are played in turn."""
    sfz = [f"// {name}: made by tools/instruments.py", "<global> loop_mode=one_shot"]
    for hit, takes, sound in sounds:
        for k in range(takes):
            save(f"{name}/{hit}-{k}.wav", sound(np.random.default_rng([keys[hit], k])))
            sfz.append(f"<region> sample={name}/{hit}-{k}.wav key={keys[hit]} seq_length={takes} seq_position={k + 1}")
    write(name, sfz)


def flusso():
    kit_of("batteria", {**KEYS, "clap": 38}, (("kick", 1, round_kick), ("clap", 3, soft_clap), ("snap", 5, snap), ("hat", 5, soft_hat(0.014)), ("open", 4, soft_hat(0.032))))
    for file, slides, sound, lo, hi, step, release in (("basso", BASS_SLIDES, sliding_bass, 29, 44, 2, 0.03), ("solista", LEAD_SLIDES, solista, 53, 80, 3, 0.14)):
        write(file, instrument(file, [(1 if i == 0 else 100 + i, 100 + i, sound(s), 0) for i, s in enumerate(slides)], lo, hi, step, release, veltrack=0))
    write("accordi", instrument("accordi", [(1, 127, accordi, 0)], 52, 67, 3, 0.3, veltrack=60))


# ---------------------------------------------------------------- caraibi

PERCUSSION = {"clave": 75, "shaker": 70, "slap": 62, "open": 63, "low": 64, "ghost": 61, "guiro_long": 74, "guiro": 73}
HARP = body([(105, 1.6), (190, 2.0), (300, 1.8), (470, 1.4), (760, 0.9), (1200, 0.5)], tail=0.25, seed=31)


def steel(n, rng):
    """A steel pan: the octave and the twelfth are hammered into the same note and wake up just after the stroke."""
    t, y, f = secs(1.8), 0, hz(n)
    slow = (440 / f) ** 0.4
    for k, db, wake, dies in ((1, 0, 0.002, 0.5), (2, -4, 0.014, 0.36), (3, -13, 0.02, 0.2), (4, -15, 0.012, 0.16), (5.03, -25, 0.006, 0.08), (6.1, -27, 0.004, 0.06)):
        for side in (-1, 1):
            x = np.sin(tau * k * f * (1 + side * 0.0007 * k ** 0.5) * t + rng.uniform(0, tau)) * ramp(t, wake) * np.exp(-t / (dies * slow))
            y = y + stereo(10 ** (db / 20) * x, side * 0.35 * min(k, 2) / 2)
    return (y + 0.05 * noise(len(t), rng, 800, 3500) * np.exp(-t / 0.008)) * np.clip((1.8 - t) / 0.2, 0, 1)


def conga(f, ring, skin):
    """f: the open tone; ring: how long it lasts (s); skin: how much of the hand is heard."""
    def play(rng):
        t = secs(0.5)
        bend = tau * np.cumsum(f * (1 + 0.06 * np.exp(-t / 0.02))) / SR
        y = np.sin(bend) * np.exp(-t / ring) + 0.35 * np.sin(1.59 * bend + 1) * np.exp(-t / (ring * 0.4)) + 0.2 * np.sin(2.3 * bend) * np.exp(-t / (ring * 0.25))
        return (y + skin * noise(len(t), rng, 900, 4500) * np.exp(-t / 0.012)) * ramp(t, 0.0015) * np.clip((0.5 - t) / 0.05, 0, 1)
    return play


def clave(rng):
    t = secs(0.15)
    return (np.sin(tau * 2350 * t) + 0.25 * np.sin(tau * 5100 * t)) * np.exp(-t / 0.018) * ramp(t, 0.0008)


def shaker(rng):
    """Seeds that slide first and then land."""
    t = secs(0.14)
    return noise(len(t), rng, 3500, 10000) * (0.5 * ramp(t, 0.03) * (t < 0.03) + (t >= 0.03) * np.exp(-(t - 0.03) / 0.02))


def guiro(length, ridges):
    """A stick along the ridges of a gourd: a row of small clicks that gets faster."""
    def play(rng):
        t = secs(length + 0.04)
        at = length * (np.arange(ridges) / ridges) ** 0.85 + rng.uniform(0, 0.0015, ridges)
        clicks = sum(rng.uniform(0.6, 1) * (t >= a) * np.exp(-np.maximum(0, t - a) / 0.003) for a in at)
        return noise(len(t), rng, 1500, 5500) * clicks * ramp(t, length * 0.4)
    return play


def nylon(n, rng):
    """A nylon guitar. Rounder than this it is almost one pure tone, and a pure tone that dies is a bell."""
    a, b = (pluck(n, rng, [(0, c, 1)], 0.16, 0.9, 2.6, 1.8, HARP, 0.14) for c in (-1.5, 1.5))
    return stereo(a, -0.3) + stereo(b, 0.3)


def horns(low):
    """Three players who never agree. The sound opens as they blow: the upper harmonics come after the lower ones."""
    def play(n, rng):
        t, y = secs(START + LOOP), 0
        open_ = (600 if low else 900) + (900 if low else 1500) * ramp(t - 0.01, 0.06) * (0.6 + 0.4 * np.exp(-t / 0.18))
        for side in (-1, 0, 1):
            f, start = per(hz(n) * 2 ** (side * 6 / 1200)), rng.uniform(0, 0.012)
            scoop = np.cumsum(-0.03 * f * np.exp(-t / 0.03)) / SR
            shake = 0.0005 * ramp(t - 0.3, 0.4) * np.sin(tau * 5 * t + side) * 440 / f
            y = y + stereo(sum(k ** -0.6 * np.exp(-k * f / open_) * np.sin(tau * k * (f * (t + shake) + scoop) + rng.uniform(0, tau)) for k in range(1, int(9000 / f) + 1)) * ramp(t - start, 0.025), 0.6 * side)
        return y
    return play


def caraibi():
    kit_of("percussioni", PERCUSSION, (("clave", 2, clave), ("shaker", 6, shaker), ("slap", 4, conga(330, 0.03, 0.9)), ("open", 4, conga(222, 0.13, 0.25)), ("low", 4, conga(166, 0.17, 0.2)),
                                       ("ghost", 5, conga(200, 0.025, 0.35)), ("guiro_long", 3, guiro(0.2, 22)), ("guiro", 4, guiro(0.06, 8))))
    write("steel-drum", instrument("steel-drum", [(1, 127, steel, 0)], 60, 88, 2, 0.35, takes=2, veltrack=70, loop=False))
    write("chitarra", instrument("chitarra", [(1, 127, nylon, 0)], 50, 84, 2, 0.12, takes=2, veltrack=70, loop=False))
    write("trombe", instrument("trombe", [(1, 127, horns(False), 0)], 55, 82, 3, 0.07, veltrack=60))
    write("tromboni", instrument("tromboni", [(1, 127, horns(True), 0)], 43, 76, 3, 0.07, veltrack=60))


# ---------------------------------------------------------------- bisca: "tondo" is round, "duro" is hard

# the numbers of kick, snare and hat
KICKS = {"tondo": [47.7, 176.2, 0.0218, 920, 0.0052, 0.0214, 0.0457, 13.2, -26, 0.0124], "duro": [43.3, 224.2, 0.0162, 890, 0.0017, 0.0251, 0.0634, 9.9, -14.9, 0.0195]}
SNARES = {"tondo": [957, 0.0369, 1.827, 314.5, -31, 1034, 1.595, -6.4, 0.0041, 0.0359, 0.0801, 6.85], "duro": [774, 0.0066, 2.18, 275, -6.3, 963, 1.59, -7.9, 0.0085, 0.0399, 0.0978, 4.8]}
BISCA_HAT = [310.5, 8302, 0.3645, 0.0182, 0.0976, -29.8, -6.8]
BASSES = {"tondo": (3, 0.12, 900, 2.2), "duro": (6.5, 0.5, 1300, 2.6)}  # drive, lean, dark, decay of b808
SLIDES = (-12, -7, -5, 5, 7, 12)  # semitones an 808 slides from, chosen with velocity 101-106
VIOLA = body([(230, 1.6), (290, 1.8), (460, 2.0), (570, 1.8), (1050, 1.2), (2300, 1.0)], seed=12)


def rhodes(drive):
    """A tine in front of a pickup: the harder it swings the more it barks, and the bark dies before the note does."""
    def play(n, rng):
        t, f, y = secs(4), hz(n), 0
        ring = np.exp(-t / (1.5 * (60 / n) ** 2))
        for side in (-1, 1):
            x = np.sin(tau * f * (1 + side * 0.0006) * t)
            bark = np.tanh(drive * ring * x + 0.55) - np.tanh(0.55)
            tine = 0.05 * np.sin(tau * 6.3 * f * t) * np.exp(-t / 0.025)
            y = y + stereo(bark + tine, 0.5 * side) * (1 + 0.16 * side * np.sin(tau * 4.6 * t))
        thump = 0.12 * noise(len(t), rng, 150, 900) * np.exp(-t / 0.008)
        return sosfilt(butter(2, 14, "high", fs=SR, output="sos"), y + thump) * ramp(t, 0.002) * np.clip((4 - t) / 0.4, 0, 1)
    return play


def sordina(n, rng):
    """A trumpet with a metal mute: thin below, all in one nasal peak, close to the microphone."""
    return wind(n, rng, lambda k, f: k ** -0.25 * (0.16 + peak(f, 1500, 0.5) + 0.5 * peak(f, 750, 0.5)) / (1 + (f / 5500) ** 4), 0.022, 0.03, 13, 5, 0.05, (1200, 5000, 0.02, 0.12))


def clarinetto(n, rng):
    """A closed pipe: the even harmonics are missing below, and come back above."""
    return wind(n, rng, lambda k, f: (1 if k % 2 else min(0.6, 0.05 * k)) * k ** -0.75 * (0.6 + 0.7 * peak(f, 1400, 0.7)) / (1 + (f / 5000) ** 4), 0.03, 0.02, 7, 4.5, 0.02, (900, 4000, 0.012, 0.08))


def canne(n, rng):
    """A church organ: six rows of pipes on one key, each a little out with the others, and the spit of the air as they speak."""
    t, y = secs(START + LOOP), 0
    for ratio, db, pan in ((0.5, -7, 0), (1, 0, -0.5), (1.003, -2, 0.5), (2, -3, 0.6), (3, -10, -0.7), (4, -8, 0.3)):
        f = per(hz(n) * ratio)
        pipe = sum(a * np.sin(tau * k * f * t + rng.uniform(0, tau)) for k, a in ((1, 1), (2, 0.35), (3, 0.22), (4, 0.1), (5, 0.06)) if k * f < 9000)
        y = y + stereo(10 ** (db / 20) * pipe * ramp(t - rng.uniform(0, 0.012), 0.03), pan)
    return y + 0.25 * hiss(t, rng, 1000, 5000) * np.exp(-t / 0.03) * ramp(t, 0.005)


def muro(n, rng):
    """Root, fifth and octave through a valve amplifier, played twice: once per ear."""
    def take(cents):
        t = secs(3)
        y = pluck(n, rng, [(0, cents, 1), (7, -cents, 0.8), (12, cents, 0.6)], 0.11, 0.8, 1.1, 3, np.array([1.0]), 0.3)
        y = sosfilt(butter(1, 140, "high", fs=SR, output="sos"), y / np.abs(y).max())
        y = np.tanh(3 * np.tanh(9 * y) + 0.3)
        y = sosfilt(butter(4, 4300, fs=SR, output="sos"), sosfilt(butter(2, 95, "high", fs=SR, output="sos"), y))  # the loudspeaker
        return y + 0.7 * sosfilt(butter(1, [1500, 3000], "band", fs=SR, output="sos"), y) - 0.35 * sosfilt(butter(1, [350, 650], "band", fs=SR, output="sos"), y)
    return stereo(take(3), -0.9) + stereo(take(-4), 0.9)


def pizzicati(n, rng):
    """Five players who pluck almost together, with the flesh of the finger; the note is gone at once."""
    y = np.zeros((2, int(0.9 * SR)))
    for pan in (-0.8, -0.4, 0, 0.4, 0.8):
        x = pluck(n, rng, [(0, rng.normal(0, 5), 1)], 0.23, 1.0, 5.5, 0.85, VIOLA, 0.3)
        at = int(rng.uniform(0, 0.011) * SR)
        y[:, at:at + len(x)] += stereo(x, pan)
    return y


def rullante(kind):
    """snare() with less noise above 8 kHz and a little more body."""
    def play(rng):
        y = snare([v * rng.uniform(0.985, 1.015) for v in SNARES[kind]], rng)
        return sosfilt(butter(2, 8000, fs=SR, output="sos"), y) + 0.5 * sosfilt(butter(1, [900, 2600], "band", fs=SR, output="sos"), y)
    return play


def b808(n, rng, p, slide=0, dur=3.2):
    """A long sine pushed into saturation. slide: it starts that many semitones away and arrives in a tenth of a second."""
    drive, lean, dark, decay = p
    t = secs(dur)
    cents = slide * (1 - ramp(t - 0.01, 0.11)) + 7 * np.exp(-t / 0.018) * (slide == 0)  # struck: a quick fall from above
    s = np.sin(tau * np.cumsum(hz(n) * 2 ** (cents / 12)) / SR) * np.exp(-t / decay)
    y = np.tanh(10 ** (drive / 20) * s + lean) - np.tanh(lean)
    y = sosfilt(butter(2, dark, fs=SR, output="sos"), y)
    y = sosfilt(butter(2, 14, "high", fs=SR, output="sos"), y)  # the lean pushes the wave to one side: without this it eats the headroom and clicks when choked
    return y * ramp(t, 0.003) * np.clip((dur - t) / 0.2, 0, 1)


def kit_bisca(kind):
    kit = {"kick": (1, lambda r: kick(KICKS[kind], r)), "snare": (4, rullante(kind)), "hat": (6, lambda r: hat(BISCA_HAT, r)),
           "open": (3, lambda r: open_hat(BISCA_HAT, r)), "snap": (5, snap), "rim": (2, rim), "impact": (1, impact), "riser": (1, riser), "reverse": (1, reverse)}
    sfz = [f"// batteria-{kind}: made by tools/instruments.py", "<global> loop_mode=one_shot"]
    for name, (takes, sound) in kit.items():
        for k in range(takes):
            save(f"batteria-{kind}/{name}-{k}.wav", sound(np.random.default_rng([KEYS[name], k])))
            sfz.append(f"<region> sample=batteria-{kind}/{name}-{k}.wav key={KEYS[name]} seq_length={takes} seq_position={k + 1}" + (" group=1 off_by=1" if name in ("hat", "open") else ""))
    write(f"batteria-{kind}", sfz)


def otto(kind):
    """One voice: every note ends the one before. Velocity 1-100 struck, 101-106 slides in."""
    sfz = [f"// 808-{kind}: made by tools/instruments.py", "<global> ampeg_release=0.05 group=1 off_by=1"]
    for n in range(24, 52, 3):
        for k, slide in enumerate((0, *SLIDES)):
            save(f"808-{kind}/{n}-{k}.wav", b808(n, None, BASSES[kind], slide))
            lo, hi = (1, 100) if k == 0 else (100 + k, 100 + k if k < 6 else 127)
            sfz.append(f"<region> sample=808-{kind}/{n}-{k}.wav pitch_keycenter={n} lokey={n - 1} hikey={n + 1} lovel={lo} hivel={hi}")
    write(f"808-{kind}", sfz)


def bisca():
    for name, layers, lo, hi, release, takes, loop in (
            ("rhodes", [(1, 84, rhodes(0.9), 0), (85, 127, rhodes(2.0), -2)], 45, 81, 0.12, 1, False), ("sordina", [(1, 127, sordina, 0)], 54, 90, 0.07, 1, True),
            ("clarinetto", [(1, 127, clarinetto, 0)], 48, 87, 0.06, 1, True), ("canne", [(1, 127, canne, 0)], 36, 84, 0.12, 1, True),
            ("muro", [(1, 127, muro, 0)], 32, 50, 0.04, 2, False), ("pizzicati", [(1, 127, pizzicati, 0)], 43, 88, 0.3, 3, False)):
        write(name, instrument(name, layers, lo, hi, 3, release, takes=takes, loop=loop, veltrack=65))
    for kind in ("tondo", "duro"):
        kit_bisca(kind)
        otto(kind)


if __name__ == "__main__":
    packs = {f.__name__: f for f in (cassa, buio, pista, phonk, flusso, caraibi, bisca)}
    chosen = sys.argv[1:] or list(packs)
    if unknown := [name for name in chosen if name not in packs]:
        sys.exit(f"No pack called {', '.join(unknown)}. There are: {', '.join(packs)}")
    for name in chosen:
        OUT = library() / name
        OUT.mkdir(parents=True, exist_ok=True)
        packs[name]()
