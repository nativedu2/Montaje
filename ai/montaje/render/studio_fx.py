"""Montaje Studio: the built-in effect suite with its own panels (ui/studio_panel.py).

Prisma (EQ), Forja (compressor), Brisa (reverb), Ámbar (saturation) and Muro (limiter). Each works block by block on
samples × 2 with its state in ``st``, like every audio effect, and reports what its panel shows (gain reduction,
loudness) in METERS, keyed by effect id. Everything is vectorised: the only Python loops run per chunk, not per sample.
"""
from __future__ import annotations

import math

import numpy as np
from scipy import signal
from scipy.ndimage import minimum_filter1d

# effect id -> what the panel shows; written by the audio thread, read by the panels (plain floats, no lock needed).
METERS: dict[str, dict] = {}
BRAND = "Montaje Studio"


def _db(x: float) -> float:
    return 0.0 if x <= -96 else 10.0 ** (x / 20.0)


def _biquad(kind: str, freq: float, gain_db: float, q: float, sr: int) -> np.ndarray:
    """RBJ cookbook biquad as one SOS row: peak, low/high shelf, high/low pass."""
    freq = min(max(freq, 5.0), sr * 0.49)
    a_ = 10 ** (gain_db / 40)
    w = 2 * math.pi * freq / sr
    cw, sw = math.cos(w), math.sin(w)
    alpha = sw / (2 * max(q, 0.05))
    if kind == "peak":
        b = [1 + alpha * a_, -2 * cw, 1 - alpha * a_]
        a = [1 + alpha / a_, -2 * cw, 1 - alpha / a_]
    elif kind in ("low", "high"):
        s = 2 * math.sqrt(a_) * alpha
        sign = 1 if kind == "high" else -1
        b = [a_ * ((a_ + 1) + sign * (a_ - 1) * cw + s), -2 * sign * a_ * ((a_ - 1) + sign * (a_ + 1) * cw),
             a_ * ((a_ + 1) + sign * (a_ - 1) * cw - s)]
        a = [(a_ + 1) - sign * (a_ - 1) * cw + s, 2 * sign * ((a_ - 1) - sign * (a_ + 1) * cw),
             (a_ + 1) - sign * (a_ - 1) * cw - s]
    elif kind == "hp":
        b = [(1 + cw) / 2, -(1 + cw), (1 + cw) / 2]
        a = [1 + alpha, -2 * cw, 1 - alpha]
    else:  # lp
        b = [(1 - cw) / 2, 1 - cw, (1 - cw) / 2]
        a = [1 + alpha, -2 * cw, 1 - alpha]
    return np.array([[b[0] / a[0], b[1] / a[0], b[2] / a[0], 1.0, a[1] / a[0], a[2] / a[0]]])


def _sos_run(x, sos, st, key):
    """A stereo cascade whose state survives parameter changes (same number of sections), so moving a knob
    doesn't click."""
    zi = st.get(key)
    if zi is None or zi.shape[0] != sos.shape[0]:
        zi = np.zeros((sos.shape[0], 2, x.shape[1]))
    y, st[key] = signal.sosfilt(sos, x, axis=0, zi=zi)
    return y.astype(np.float32)


# ------------------------------------------------------------------ Prisma: six-band equaliser
EQ_BANDS = [  # (prefix, kind, label)
    ("lc", "hp", "Corte grave"), ("lo", "low", "Graves"), ("m1", "peak", "Medios 1"),
    ("m2", "peak", "Medios 2"), ("hi", "high", "Agudos"), ("hc", "lp", "Corte agudo"),
]


def eq_sections(v: dict, sr: int) -> np.ndarray:
    """Always six sections (inactive bands are flat), so the filter state carries over as knobs move."""
    rows = []
    for prefix, kind, _ in EQ_BANDS:
        freq = float(v.get(f"{prefix}_freq", 1000.0))
        if kind == "hp":
            rows.append(_biquad("hp", freq, 0, 0.707, sr) if freq > 20.5 else np.array([[1, 0, 0, 1, 0, 0.0]]))
        elif kind == "lp":
            rows.append(_biquad("lp", freq, 0, 0.707, sr) if freq < 19900 else np.array([[1, 0, 0, 1, 0, 0.0]]))
        else:
            gain = float(v.get(f"{prefix}_gain", 0.0))
            q = float(v.get(f"{prefix}_q", 0.707))
            rows.append(_biquad(kind, freq, gain, q, sr) if abs(gain) > 1e-3 else np.array([[1, 0, 0, 1, 0, 0.0]]))
    return np.vstack(rows)


def eq_response(v: dict, sr: int = 48000, points: int = 256) -> tuple[np.ndarray, np.ndarray]:
    """(frequencies, dB) of the curve, for Prisma's display."""
    freqs = np.geomspace(20, 20000, points)
    _, h = signal.sosfreqz(eq_sections(v, sr), worN=freqs, fs=sr)
    return freqs, 20 * np.log10(np.maximum(np.abs(h), 1e-6)) + float(v.get("output", 0.0))


def fx_studio_eq(x, v, sr, st):
    y = _sos_run(x, eq_sections(v, sr), st, "eq")
    return y * _db(float(v.get("output", 0.0)))


# ------------------------------------------------------------------ Forja: bus compressor
def comp_curve(level_db: np.ndarray, threshold: float, ratio: float, knee: float) -> np.ndarray:
    """Gain change in dB for input levels (soft knee)."""
    over = level_db - threshold
    slope = 1 - 1 / max(ratio, 1.0)
    out = np.where(over <= -knee / 2, 0.0, -slope * over)
    if knee > 0:
        inside = np.abs(over) < knee / 2
        out = np.where(inside, -slope * (over + knee / 2) ** 2 / (2 * knee), out)
    return out


def fx_studio_comp(x, v, sr, st, eid=None):
    threshold, ratio, knee = float(v["threshold"]), float(v["ratio"]), float(v["knee"])
    attack, release = max(0.05, float(v["attack"])), max(5.0, float(v["release"]))
    detect = x
    if float(v.get("sc_hpf", 20)) > 21:  # keep the kick from pumping the whole mix
        detect = _sos_run(x, _biquad("hp", float(v["sc_hpf"]), 0, 0.707, sr), st, "sc")
    chunk = 32
    n = len(x)
    count = max(1, n // chunk)
    edges = np.linspace(0, n, count + 1).astype(int)
    level = np.abs(detect).max(axis=1)
    peaks = np.maximum.reduceat(level, edges[:-1]) if n else np.zeros(1)
    target = comp_curve(20 * np.log10(np.maximum(peaks, 1e-6)), threshold, ratio, knee)
    dt = (n / count) / sr
    atk, rel = math.exp(-dt / (attack / 1000)), math.exp(-dt / (release / 1000))
    g = st.get("g", 0.0)
    gains = np.empty(count)
    for i, t in enumerate(target):  # per chunk of 32 samples
        g = t + (g - t) * (atk if t < g else rel)
        gains[i] = g
    prev = st.get("prev", gains[0])
    st["g"], st["prev"] = g, gains[-1]
    centers = (edges[:-1] + edges[1:]) / 2
    curve = np.interp(np.arange(n), np.concatenate([[-1], centers]), np.concatenate([[prev], gains]))
    wet = x * (10 ** ((curve + float(v["makeup"])) / 20))[:, None].astype(np.float32)
    mix = float(v["mix"]) / 100
    if eid:
        METERS[eid] = {"gr": float(-gains.min()) if len(gains) else 0.0}
    return wet if mix >= 1 else (x * (1 - mix) + wet * mix).astype(np.float32)


# ------------------------------------------------------------------ Brisa: feedback delay network reverb
_PRIMES = np.array([1031, 1153, 1279, 1381, 1499, 1621, 1741, 1867])  # mutually prime base lengths at 48 kHz
_HADAMARD = (lambda h: h / math.sqrt(8))(np.array(
    [[1 if bin(i & j).count("1") % 2 == 0 else -1 for j in range(8)] for i in range(8)], dtype=np.float64))


def fx_studio_reverb(x, v, sr, st):
    """Eight delay lines mixed through a Hadamard matrix, with damping in the loop. Lines are read a whole block at a
    time: every block is shorter than the shortest line, so a block only depends on what was written before it."""
    size = 0.35 + 1.3 * float(v["size"]) / 100
    lengths = np.maximum(64, (_PRIMES * size * sr / 48000).astype(int))
    key = (tuple(lengths), sr)
    if st.get("key") != key:
        st.clear()
        st["key"] = key
        st["bufs"] = [np.zeros(int(L) + 4096) for L in lengths]
        st["pos"] = 0
        st["damp"] = np.zeros((8, 1))
    rt60 = max(0.1, float(v["decay"]))
    gains = 10 ** (-3 * lengths / sr / rt60)  # each pass loses what makes -60 dB after rt60 seconds
    cutoff = float(v["damping"])
    a = math.exp(-2 * math.pi * min(cutoff, sr * 0.45) / sr)  # one-pole low pass in the loop
    pre = int(float(v["predelay"]) / 1000 * sr)
    mono = (x[:, 0] + x[:, 1]) * 0.5
    dry_in = _delay(st, "pre", mono[:, None], pre)[:, 0] if pre else mono
    n = len(x)
    out = np.zeros((n, 2))
    block = int(min(512, lengths.min()))
    bufs, pos = st["bufs"], st["pos"]
    for s in range(0, n, block):
        b = min(block, n - s)
        lines = np.empty((8, b))
        for i, L in enumerate(lengths):
            size_i = len(bufs[i])
            idx = (pos - L + np.arange(b)) % size_i
            lines[i] = bufs[i][idx]
        lines, st["damp"] = signal.lfilter([1 - a], [1, -a], lines, axis=1, zi=st["damp"])
        fb = (_HADAMARD @ lines) * gains[:, None]
        inject = dry_in[s:s + b][None, :] * 0.35
        for i in range(8):
            size_i = len(bufs[i])
            idx = (pos + np.arange(b)) % size_i
            bufs[i][idx] = fb[i] + inject[0]
        out[s:s + b, 0] = lines[0::2].sum(axis=0)  # alternate lines feed each side: decorrelated stereo
        out[s:s + b, 1] = lines[1::2].sum(axis=0)
        pos += b
    st["pos"] = pos
    width = float(v["width"]) / 100
    mid, side = (out[:, 0] + out[:, 1]) / 2, (out[:, 0] - out[:, 1]) / 2 * width
    wet = np.stack([mid + side, mid - side], axis=1)
    if float(v.get("low_cut", 20)) > 21:
        wet = _sos_run(wet, _biquad("hp", float(v["low_cut"]), 0, 0.707, sr), st, "lc")
    mix = float(v["mix"]) / 100
    return (x * (1 - mix) + wet * mix * 0.6).astype(np.float32)


def _delay(st, key, x, samples):
    hist = st.get(key)
    if hist is None or len(hist) != samples:
        hist = np.zeros((samples, x.shape[1]))
    joined = np.concatenate([hist, x])
    st[key] = joined[len(x):]
    return joined[:len(x)]


# ------------------------------------------------------------------ Ámbar: tape and tube saturation
def _adaa_tanh(x, prev):
    """tanh with first-order antiderivative anti-aliasing (Parker et al., 2016): far less aliasing than plain tanh
    without oversampling."""
    xp = np.concatenate([prev[None, :], x])
    a, b = xp[1:], xp[:-1]
    diff = a - b
    fa = np.log(np.cosh(np.clip(a, -20, 20)))
    fb = np.log(np.cosh(np.clip(b, -20, 20)))
    small = np.abs(diff) < 1e-5
    out = np.where(small, np.tanh((a + b) / 2), (fa - fb) / np.where(small, 1, diff))
    return out, x[-1]


def saturation_curve(v: dict, points: int = 101) -> tuple[np.ndarray, np.ndarray]:
    """Input against output (static, without anti-aliasing), for Ámbar's display."""
    xs = np.linspace(-1, 1, points)
    drive = _db(float(v["drive"]))
    bias = 0.25 * float(v["character"]) / 100
    ys = (np.tanh(xs * drive + bias) - math.tanh(bias)) / max(1e-3, math.tanh(drive))
    return xs, ys


def fx_studio_saturator(x, v, sr, st):
    drive = _db(float(v["drive"]))
    bias = 0.25 * float(v["character"]) / 100  # tube-like: asymmetry adds even harmonics
    prev = st.get("prev", np.full(x.shape[1], bias))
    y, st["prev"] = _adaa_tanh(x.astype(np.float64) * drive + bias, prev)
    y = (y - math.tanh(bias)) / max(1e-3, math.tanh(drive)) if drive > 1 else y - math.tanh(bias)
    y = _sos_run(y, signal.butter(1, 15, "highpass", fs=sr, output="sos"), st, "dc")  # the bias leaves an offset
    tone = float(v["tone"])  # tilt around 1 kHz: negative darker, positive brighter
    if abs(tone) > 0.05:
        y = _sos_run(y, np.vstack([_biquad("low", 1000, -tone, 0.5, sr), _biquad("high", 1000, tone, 0.5, sr)]),
                     st, "tilt")
    y = y * _db(float(v["output"]))
    mix = float(v["mix"]) / 100
    return (x * (1 - mix) + y * mix).astype(np.float32)


# ------------------------------------------------------------------ Muro: lookahead limiter with loudness
LOOKAHEAD_MS = 1.5


def limiter_latency(sr: int) -> int:
    return int(round(LOOKAHEAD_MS / 1000 * sr))


def _k_weighting(sr):
    """ITU-R BS.1770 K-weighting: the shelf and the high pass, as SOS for this rate."""
    # Coefficients from the standard's analogue prototypes, through the bilinear transform at ``sr``.
    f0, g, q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    k = math.tan(math.pi * f0 / sr)
    vh = 10 ** (g / 20)
    vb = vh ** 0.4996667741545416
    a0 = 1 + k / q + k * k
    shelf = [(vh + vb * k / q + k * k) / a0, 2 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
             1.0, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0]
    f0, q = 38.13547087602444, 0.5003270373238773
    k = math.tan(math.pi * f0 / sr)
    a0 = 1 + k / q + k * k
    hp = [1.0, -2.0, 1.0, 1.0, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0]
    return np.array([shelf, hp])


def fx_studio_limiter(x, v, sr, st, eid=None):
    """Looks 1.5 ms ahead so peaks are caught before they pass: the gain is the lowest any sample in the next
    1.5 ms needs, then released smoothly. That lookahead is a latency the engine compensates (see chain_latency)."""
    ceiling = _db(float(v["ceiling"]))
    gain_in = _db(float(v["gain"]))
    x = x.astype(np.float64) * gain_in
    look = limiter_latency(sr)
    peak = np.abs(x).max(axis=1)
    need = np.minimum(1.0, ceiling / np.maximum(peak, 1e-9))
    hist = st.get("need")
    if hist is None or len(hist) != look:
        hist = np.ones(look)
    window = np.concatenate([hist, need])
    st["need"] = window[len(need):]
    # Lowest gain needed from now to ``look`` ahead, aligned with the delayed signal.
    held = minimum_filter1d(window, size=look + 1, origin=-((look + 1) // 2))[:len(need)] if look else need
    release = max(1.0, float(v["release"]))
    a = math.exp(-1 / (release / 1000 * sr))
    smooth, st["rel"] = signal.lfilter([1 - a], [1, -a], held, zi=st.get("rel", np.array([held[0] * a])))
    g = np.minimum(held, smooth)
    delayed = _delay(st, "sig", x, look)
    y = np.clip(delayed * g[:, None], -ceiling, ceiling)
    if eid:
        meter = METERS.setdefault(eid, {})
        meter["gr"] = float(-20 * np.log10(max(g.min(), 1e-6)))
        k = _sos_run(y, _k_weighting(sr), st, "k")
        energy = float((k ** 2).mean(axis=0).sum())
        # Short-term loudness (3 s), as an exponential average of the blocks' energy.
        alpha = math.exp(-len(y) / (3.0 * sr))
        st["ms"] = st.get("ms", energy) * alpha + energy * (1 - alpha)
        meter["lufs"] = -0.691 + 10 * math.log10(max(st["ms"], 1e-12))
    return y.astype(np.float32)


FX = {"studio_eq": fx_studio_eq, "studio_comp": fx_studio_comp, "studio_reverb": fx_studio_reverb,
      "studio_saturator": fx_studio_saturator, "studio_limiter": fx_studio_limiter}
WITH_METERS = {"studio_comp", "studio_limiter"}


def latency(effect_type: str, sr: int) -> int:
    return limiter_latency(sr) if effect_type == "studio_limiter" else 0


# ================================================================== second series
def _one_pole(x, coef, st, key):
    """y[n] = (1-c)·x[n] + c·y[n-1] along the first axis, with state: an envelope follower without a Python loop."""
    zi = st.get(key)
    shape = x.shape[1:] if x.ndim > 1 else ()
    if zi is None or zi.shape != (1,) + shape:
        zi = np.zeros((1,) + shape)
    y, st[key] = signal.lfilter([1 - coef], [1, -coef], x, axis=0, zi=zi)
    return y


def _coef(ms, sr):
    return math.exp(-1.0 / max(1e-6, ms / 1000 * sr))


# ------------------------------------------------------------------ Eco: stereo delay
def fx_studio_delay(x, v, sr, st):
    """Two delay lines with filtered feedback; ping-pong sends each repeat to the other side. Worked in chunks no
    longer than the shorter delay, so a chunk only reads what earlier chunks wrote."""
    dl = max(1, int(float(v["time_l"]) / 1000 * sr))
    dr = max(1, int(float(v["time_r"]) / 1000 * sr))
    size = max(dl, dr) + 8192
    if st.get("size") != size:
        st.clear()
        st["size"], st["buf"], st["pos"] = size, np.zeros((size, 2)), 0
    fb = min(0.95, float(v["feedback"]) / 100)
    pingpong = float(v["pingpong"]) > 0.5
    sos = np.vstack([_biquad("hp", float(v["low_cut"]), 0, 0.707, sr), _biquad("lp", float(v["high_cut"]), 0, 0.707, sr)])
    buf, pos = st["buf"], st["pos"]
    n = len(x)
    wet = np.zeros((n, 2))
    chunk = min(1024, dl, dr)
    for s in range(0, n, chunk):
        b = min(chunk, n - s)
        idx = pos + np.arange(b)
        taps = np.stack([buf[(idx - dl) % size, 0], buf[(idx - dr) % size, 1]], axis=1)
        taps = _sos_run(taps, sos, st, "fbf")
        wet[s:s + b] = taps
        feed = taps[:, ::-1] if pingpong else taps
        inp = x[s:s + b].astype(np.float64)
        if pingpong:  # the dry signal enters on the left only, then bounces
            inp = np.stack([(inp[:, 0] + inp[:, 1]) * 0.5, np.zeros(b)], axis=1)
        buf[idx % size] = inp + feed * fb
        pos += b
    st["pos"] = pos
    mix = float(v["mix"]) / 100
    return (x * (1 - mix) + wet * mix).astype(np.float32)


# ------------------------------------------------------------------ Ondas: chorus / ensemble
def fx_studio_chorus(x, v, sr, st):
    """Up to four voices read from a short history with sine-modulated delays (fractional, interpolated), spread
    across the stereo field."""
    voices = int(round(float(v["voices"])))
    rate, depth, base = float(v["rate"]), float(v["depth"]) / 1000 * sr, float(v["delay"]) / 1000 * sr
    hist_len = int(base + depth + 4)
    hist = st.get("hist")
    if hist is None or len(hist) != hist_len:
        hist = np.zeros((hist_len, 2))
    joined = np.concatenate([hist, x.astype(np.float64)])
    st["hist"] = joined[-hist_len:]
    n = len(x)
    phase0 = st.get("phase", 0.0)
    t = phase0 + np.arange(n) * rate / sr
    st["phase"] = (phase0 + n * rate / sr) % 1.0
    out = np.zeros((n, 2))
    spread = float(v["width"]) / 100
    for k in range(voices):
        offset = k / voices
        mod = base + depth * 0.5 * (1 + np.sin(2 * np.pi * (t + offset)))
        pos = hist_len + np.arange(n) - mod
        pan = (k / max(1, voices - 1) - 0.5) * 2 * spread if voices > 1 else 0.0
        left = np.interp(pos, np.arange(len(joined)), joined[:, 0])
        right = np.interp(pos, np.arange(len(joined)), joined[:, 1])
        mono = (left + right) * 0.5
        out[:, 0] += mono * math.cos((pan + 1) * math.pi / 4)
        out[:, 1] += mono * math.sin((pan + 1) * math.pi / 4)
    out *= math.sqrt(2) / max(1, voices) ** 0.5
    mix = float(v["mix"]) / 100
    return (x * (1 - mix) + out * mix).astype(np.float32)


# ------------------------------------------------------------------ Clara: voice channel strip
def fx_studio_voice(x, v, sr, st, eid=None):
    """High pass, de-esser (a shelf above 5 kHz that dips when sibilance is loud), warmth and presence, then a
    compressor whose amount sets threshold and ratio together."""
    y = x.astype(np.float64)
    hp = float(v["hpf"])
    if hp > 21:
        y = _sos_run(y, _biquad("hp", hp, 0, 0.707, sr), st, "hp")
    # de-esser
    amount = float(v["deess"]) / 100
    ess_db = 0.0
    if amount > 0:
        band = _sos_run(y, np.vstack([_biquad("hp", 5000, 0, 0.707, sr), _biquad("lp", 10000, 0, 0.707, sr)]), st, "ess")
        env = _one_pole(np.abs(band).max(axis=1), _coef(5, sr), st, "essenv")
        full = _one_pole(np.abs(y).max(axis=1), _coef(5, sr), st, "fullenv")
        ratio_db = 20 * np.log10((env + 1e-9) / (full + 1e-9))  # sibilance relative to the whole voice
        cut = np.clip((ratio_db + 12) * amount * 1.5, 0, 12 * amount)  # dB to take off above 5 kHz
        # A high shelf whose depth follows the sibilance, updated every 128 samples; same filter, so its state
        # carries over and the changes don't click.
        out = np.empty_like(y)
        for a in range(0, len(y), 128):
            b = min(len(y), a + 128)
            depth = float(cut[a:b].max())
            out[a:b] = _sos_run(y[a:b], _biquad("high", 5500, -depth, 0.6, sr), st, "deshelf")
        y = out
        ess_db = float(cut.max()) if len(cut) else 0.0
    tone = []
    if abs(float(v["warmth"])) > 0.05:
        tone.append(_biquad("low", 220, float(v["warmth"]), 0.7, sr))
    if abs(float(v["presence"])) > 0.05:
        tone.append(_biquad("peak", 3500, float(v["presence"]), 0.9, sr))
    if tone:
        y = _sos_run(y, np.vstack(tone), st, "tone")
    comp = float(v["compress"]) / 100
    gr = 0.0
    if comp > 0:
        y = fx_studio_comp(y, {"threshold": -10 - 20 * comp, "ratio": 1.5 + 4.5 * comp, "attack": 5.0, "release": 120.0,
                               "knee": 6.0, "makeup": 8 * comp, "mix": 100.0, "sc_hpf": 20.0}, sr, st.setdefault("comp", {}),
                           "_clara_tmp")
        gr = METERS.pop("_clara_tmp", {}).get("gr", 0.0)
    if eid:
        METERS[eid] = {"gr": gr, "ess": ess_db}
    return (y * _db(float(v["output"]))).astype(np.float32)


# ------------------------------------------------------------------ Puerta: noise gate
def fx_studio_gate(x, v, sr, st, eid=None):
    """Opens above the threshold and closes 4 dB below it (no chatter), holds, then fades down by ``range`` dB."""
    thr = float(v["threshold"])
    floor = _db(-float(v["range"]))
    detect = x
    if float(v["sc_hpf"]) > 21:
        detect = _sos_run(x, _biquad("hp", float(v["sc_hpf"]), 0, 0.707, sr), st, "sc")
    chunk = 32
    n = len(x)
    count = max(1, n // chunk)
    edges = np.linspace(0, n, count + 1).astype(int)
    peaks = np.maximum.reduceat(np.abs(detect).max(axis=1), edges[:-1]) if n else np.zeros(1)
    levels = 20 * np.log10(np.maximum(peaks, 1e-9))
    dt = (n / count) / sr
    atk = math.exp(-dt / max(1e-4, float(v["attack"]) / 1000))
    rel = math.exp(-dt / max(1e-4, float(v["release"]) / 1000))
    hold_chunks = float(v["hold"]) / 1000 / dt
    g, is_open, held = st.get("g", floor), st.get("open", False), st.get("held", 0.0)
    gains = np.empty(count)
    for i, lv in enumerate(levels):  # per 32-sample chunk
        if lv >= thr:
            is_open, held = True, hold_chunks
        elif lv < thr - 4:
            held -= 1
            if held <= 0:
                is_open = False
        target = 1.0 if is_open else floor
        g = target + (g - target) * (atk if target > g else rel)
        gains[i] = g
    prev = st.get("prev", gains[0])
    st.update(g=g, open=is_open, held=held, prev=gains[-1])
    centers = (edges[:-1] + edges[1:]) / 2
    curve = np.interp(np.arange(n), np.concatenate([[-1], centers]), np.concatenate([[prev], gains]))
    if eid:
        METERS[eid] = {"open": bool(is_open), "level": float(levels.max()) if len(levels) else -96.0}
    return (x * curve[:, None]).astype(np.float32)


# ------------------------------------------------------------------ Horizonte: stereo imager
def fx_studio_imager(x, v, sr, st, eid=None):
    """Splits at the crossover (Linkwitz-Riley, so the bands sum back flat), widens or narrows each band in mid/side,
    and can keep the bass in mono, as vinyl cutting and club systems want."""
    xo = float(v["crossover"])
    lr_low = np.vstack([_biquad("lp", xo, 0, 0.7071, sr)] * 2)
    lr_high = np.vstack([_biquad("hp", xo, 0, 0.7071, sr)] * 2)
    low = _sos_run(x.astype(np.float64), lr_low, st, "lo")
    high = _sos_run(x.astype(np.float64), lr_high, st, "hi")

    def width(b, w):
        mid, side = (b[:, 0] + b[:, 1]) / 2, (b[:, 0] - b[:, 1]) / 2 * w
        return np.stack([mid + side, mid - side], axis=1)
    wl = 0.0 if float(v["mono_bass"]) > 0.5 else float(v["width_low"]) / 100
    y = width(low, wl) + width(high, float(v["width_high"]) / 100)
    if float(v["mono_bass"]) <= 0.5 and abs(wl - 1) < 1e-9 and abs(float(v["width_high"]) - 100) < 1e-9:
        y = low + high
    bal = float(v["balance"]) / 100
    y[:, 0] *= min(1.0, 1 - bal)
    y[:, 1] *= min(1.0, 1 + bal)
    if eid:
        step = max(1, len(y) // 256)
        pts = y[::step][:256]
        denom = math.sqrt(float((y[:, 0] ** 2).sum() * (y[:, 1] ** 2).sum())) + 1e-12
        METERS[eid] = {"points": pts.astype(np.float32), "corr": float((y[:, 0] * y[:, 1]).sum() / denom)}
    return y.astype(np.float32)


# ------------------------------------------------------------------ Pulso: transient shaper
def fx_studio_transient(x, v, sr, st):
    """The difference between a fast and a slow envelope is the attack of each note; boosting or cutting it (and the
    rest, the sustain) shapes the punch without touching the level."""
    level = np.abs(x).max(axis=1).astype(np.float64)
    fast = _one_pole(level, _coef(1.0, sr), st, "fast")
    slow = _one_pole(level, _coef(40.0, sr), st, "slow")
    tail = _one_pole(level, _coef(300.0, sr), st, "tail")
    attack_part = np.clip((fast - slow) / (fast + 1e-6), 0, 1)
    sustain_part = np.clip((slow - tail) / (slow + 1e-6), -1, 0) * -1  # 1 while a note dies away
    gain_db = attack_part * float(v["attack"]) / 100 * 12 + (1 - attack_part) * sustain_part * float(v["sustain"]) / 100 * 12
    y = x * (10 ** (gain_db / 20))[:, None] * _db(float(v["output"]))
    mix = float(v["mix"]) / 100
    return (x * (1 - mix) + y * mix).astype(np.float32)


FX.update({"studio_delay": fx_studio_delay, "studio_chorus": fx_studio_chorus, "studio_voice": fx_studio_voice,
           "studio_gate": fx_studio_gate, "studio_imager": fx_studio_imager, "studio_transient": fx_studio_transient})
WITH_METERS |= {"studio_voice", "studio_gate", "studio_imager"}
