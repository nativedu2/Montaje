"""Audio mixing engine: per-clip gain, pan and effects, track and master buses, transitions."""
from __future__ import annotations

import math

import numpy as np
from scipy import signal

from ..core.model import Clip, Effect, Project, Sequence, Track, Transition
from .media import MediaPool

MAX_NEST = 8


def db(x: float) -> float:
    return 0.0 if x <= -96 else 10.0 ** (x / 20.0)


# ------------------------------------------------------------------ DSP blocks
def _peak_filter_sos(kind: str, freq: float, gain_db: float, q: float, sr: int) -> np.ndarray:
    """RBJ cookbook biquads."""
    freq = min(freq, sr * 0.49)
    a_ = 10 ** (gain_db / 40)
    w = 2 * math.pi * freq / sr
    cw, sw = math.cos(w), math.sin(w)
    alpha = sw / (2 * q)
    if kind == "peak":
        b0, b1, b2 = 1 + alpha * a_, -2 * cw, 1 - alpha * a_
        a0, a1, a2 = 1 + alpha / a_, -2 * cw, 1 - alpha / a_
    elif kind == "low":
        s = 2 * math.sqrt(a_) * alpha
        b0 = a_ * ((a_ + 1) - (a_ - 1) * cw + s)
        b1 = 2 * a_ * ((a_ - 1) - (a_ + 1) * cw)
        b2 = a_ * ((a_ + 1) - (a_ - 1) * cw - s)
        a0 = (a_ + 1) + (a_ - 1) * cw + s
        a1 = -2 * ((a_ - 1) + (a_ + 1) * cw)
        a2 = (a_ + 1) + (a_ - 1) * cw - s
    else:  # high shelf
        s = 2 * math.sqrt(a_) * alpha
        b0 = a_ * ((a_ + 1) + (a_ - 1) * cw + s)
        b1 = -2 * a_ * ((a_ - 1) + (a_ + 1) * cw)
        b2 = a_ * ((a_ + 1) + (a_ - 1) * cw - s)
        a0 = (a_ + 1) - (a_ - 1) * cw + s
        a1 = 2 * ((a_ - 1) - (a_ + 1) * cw)
        a2 = (a_ + 1) - (a_ - 1) * cw - s
    return np.array([[b0 / a0, b1 / a0, b2 / a0, 1.0, a1 / a0, a2 / a0]])


def _run_sos(x, sos, state, key):
    """Runs a stereo cascade. ``key`` must change when the design changes so state is reset."""
    zi = state.get(key)
    if zi is None or zi.shape[0] != sos.shape[0]:
        zi = np.zeros((sos.shape[0], 2, 2))
    y, zo = signal.sosfilt(sos, x, axis=0, zi=zi)
    state[key] = zo
    return y.astype(np.float32)


def _fx_gain(x, v, sr, st):
    return x * db(v["gain"])


def _fx_eq3(x, v, sr, st):
    sections = []
    if v["low_gain"]:
        sections.append(_peak_filter_sos("low", v["low_freq"], v["low_gain"], 0.707, sr))
    if v["mid_gain"]:
        sections.append(_peak_filter_sos("peak", v["mid_freq"], v["mid_gain"], max(0.1, v["mid_q"]), sr))
    if v["high_gain"]:
        sections.append(_peak_filter_sos("high", v["high_freq"], v["high_gain"], 0.707, sr))
    if not sections:
        return x
    return _run_sos(x, np.vstack(sections), st, "eq")


def _fx_highpass(x, v, sr, st):
    return _run_sos(x, signal.butter(2, min(v["freq"], sr * 0.45), "highpass", fs=sr, output="sos"), st, "f")


def _fx_lowpass(x, v, sr, st):
    return _run_sos(x, signal.butter(2, min(v["freq"], sr * 0.45), "lowpass", fs=sr, output="sos"), st, "f")


def _envelope_gain(x, st, sr, attack_ms, release_ms, target_fn, chunk=64):
    """Chunked gain computer: smooth enough for dialogue and far cheaper than per-sample Python."""
    n = len(x)
    if n == 0:
        return np.ones(0, np.float32)
    level = np.abs(x).max(axis=1)
    count = max(1, n // chunk)
    edges = np.linspace(0, n, count + 1).astype(int)
    peaks = np.array([level[edges[i]:edges[i + 1]].max() if edges[i + 1] > edges[i] else 0 for i in range(count)])
    dt = (n / count) / sr
    atk = math.exp(-dt / max(attack_ms / 1000.0, 1e-4))
    rel = math.exp(-dt / max(release_ms / 1000.0, 1e-4))
    g = st.get("g", 1.0)
    gains = np.empty(count)
    for i, p in enumerate(peaks):
        target = target_fn(p)
        coef = atk if target < g else rel
        g = target + (g - target) * coef
        gains[i] = g
    prev = st.get("prev", gains[0])
    st["g"], st["prev"] = g, gains[-1]
    centers = (edges[:-1] + edges[1:]) / 2
    return np.interp(np.arange(n), np.concatenate([[-1], centers]), np.concatenate([[prev], gains])).astype(np.float32)


def _fx_compressor(x, v, sr, st):
    th, ratio, makeup = v["threshold"], max(v["ratio"], 1.0), db(v["makeup"])

    def target(p):
        if p <= 1e-6:
            return 1.0
        over = 20 * math.log10(p) - th
        return 1.0 if over <= 0 else 10 ** (-over * (1 - 1 / ratio) / 20)

    g = _envelope_gain(x, st, sr, v["attack"], v["release"], target)
    return x * g[:, None] * makeup


def _fx_limiter(x, v, sr, st):
    ceiling = db(v["ceiling"])

    def target(p):
        return 1.0 if p <= ceiling else ceiling / p

    g = _envelope_gain(x, st, sr, 0.2, v["release"], target, chunk=32)
    return np.clip(x * g[:, None], -ceiling, ceiling)


def _fx_delay(x, v, sr, st):
    d = max(1, int(v["time"] / 1000.0 * sr))
    fb, mix = v["feedback"] / 100.0, v["mix"] / 100.0
    buf = st.get("buf")
    if buf is None or len(buf) != d:
        buf = np.zeros((d, 2), np.float32)
        st["pos"] = 0
    pos = st.get("pos", 0)
    out = np.empty_like(x)
    i, n = 0, len(x)
    while i < n:
        step = min(n - i, d - pos)
        wet = buf[pos:pos + step].copy()
        out[i:i + step] = x[i:i + step] * (1 - mix) + wet * mix
        buf[pos:pos + step] = x[i:i + step] + wet * fb
        pos = (pos + step) % d
        i += step
    st["buf"], st["pos"] = buf, pos
    return out


def _fx_reverb(x, v, sr, st):
    room, damp, mix = v["room"] / 100.0, v["damp"] / 100.0, v["mix"] / 100.0
    length = int(sr * (0.25 + room * 2.5))
    key = (length, round(damp, 3))
    if st.get("key") != key:
        rng = np.random.default_rng(7)
        t = np.arange(length) / sr
        decay = np.exp(-6.9 * t / (0.25 + room * 2.5))
        ir = rng.standard_normal((length, 2)).astype(np.float32) * decay[:, None].astype(np.float32)
        if damp > 0:
            cutoff = max(500.0, 16000.0 * (1 - damp * 0.9))
            sos = signal.butter(1, min(cutoff, sr * 0.45), "lowpass", fs=sr, output="sos")
            ir = signal.sosfilt(sos, ir, axis=0).astype(np.float32)
        ir /= max(1e-6, float(np.sqrt((ir ** 2).sum(axis=0)).max()))
        st["ir"] = ir
        st["tail"] = np.zeros((length - 1, 2), np.float32)
        st["key"] = key
    ir = st["ir"]
    wet = signal.oaconvolve(x, ir, axes=0).astype(np.float32)
    tail = st["tail"]
    n = len(x)
    m = min(len(tail), len(wet))
    wet[:m] += tail[:m]
    st["tail"] = np.concatenate([wet[n:], np.zeros((len(tail) - len(wet[n:]), 2), np.float32)]) if len(wet) > n else tail
    return x * (1 - mix) + wet[:n] * mix


def _fx_swap_channels(x, v, sr, st):
    return x[:, ::-1]


def _fx_invert_polarity(x, v, sr, st):
    return -x


def _fx_mono(x, v, sr, st):
    m = x.mean(axis=1, keepdims=True)
    return np.hstack([m, m])


def _fx_bandpass(x, v, sr, st):
    f = min(v["freq"], sr * 0.45)
    half = f / max(v["q"], 0.1) / 2
    lo, hi = max(10.0, f - half), min(sr * 0.49, f + half)
    return _run_sos(x, signal.butter(2, [lo, max(hi, lo + 1)], "bandpass", fs=sr, output="sos"), st, "f")


def _notch_sos(freq, q, sr):
    b, a = signal.iirnotch(min(freq, sr * 0.49), max(q, 0.1), fs=sr)
    return signal.tf2sos(b, a)


def _fx_notch(x, v, sr, st):
    return _run_sos(x, _notch_sos(v["freq"], v["q"], sr), st, "f")


def _fx_low_shelf(x, v, sr, st):
    return _run_sos(x, _peak_filter_sos("low", v["freq"], v["gain"], 0.707, sr), st, "f")


def _fx_high_shelf(x, v, sr, st):
    return _run_sos(x, _peak_filter_sos("high", v["freq"], v["gain"], 0.707, sr), st, "f")


def _fx_eq10(x, v, sr, st):
    sections = [_peak_filter_sos("peak", f, v[f"b{f}"], 1.4, sr)
                for f in (31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000) if v[f"b{f}"] and f < sr * 0.45]
    return _run_sos(x, np.vstack(sections), st, "f") if sections else x


def _fx_telephone(x, v, sr, st):
    y = _run_sos(x, signal.butter(3, [300, min(3400, sr * 0.45)], "bandpass", fs=sr, output="sos"), st, "f")
    k = 1 + v["drive"] / 100.0 * 8
    return (np.tanh(y * k) / np.tanh(k)).astype(np.float32)


def _fx_gate(x, v, sr, st):
    th, floor = db(v["threshold"]), db(v["floor"])

    def target(p):
        return 1.0 if p >= th else floor

    return x * _envelope_gain(x, st, sr, v["attack"], v["release"], target)[:, None]


def _fx_leveler(x, v, sr, st):
    goal, top = db(v["target"]), db(v["max_gain"])

    def target(p):
        # In silence the gain relaxes to 1 instead of pumping up the noise floor.
        return 1.0 if p < 1e-3 else min(top, goal / p)

    return x * _envelope_gain(x, st, sr, v["speed"] / 4, v["speed"], target)[:, None]


def _fx_deesser(x, v, sr, st):
    high = _run_sos(x, signal.butter(2, min(v["freq"], sr * 0.45), "highpass", fs=sr, output="sos"), st, "f")
    th, ratio = v["threshold"], max(v["ratio"], 1.0)

    def target(p):
        if p <= 1e-6:
            return 1.0
        over = 20 * math.log10(p) - th
        return 1.0 if over <= 0 else 10 ** (-over * (1 - 1 / ratio) / 20)

    g = _envelope_gain(high, st, sr, 1.0, 60.0, target, chunk=32)
    return x - high + high * g[:, None]


DENOISE_N = 1024
DENOISE_HOP = 256


def _fx_denoise(x, v, sr, st):
    """Spectral gate following the noise floor. Adds a latency of DENOISE_N samples (about 21 ms)."""
    window = st.get("win")
    if window is None:
        window = np.sqrt(np.hanning(DENOISE_N + 1)[:-1]).astype(np.float32)
        st["win"] = window
        st["in"] = np.zeros((DENOISE_N - DENOISE_HOP, 2), np.float32)
        st["ola"] = np.zeros((DENOISE_N, 2), np.float32)
        st["out"] = np.zeros((DENOISE_N, 2), np.float32)  # Pre-filled: this is the latency.
        st["floor"] = None
        st["gain"] = np.ones((DENOISE_N // 2 + 1, 2), np.float32)
    pending = np.vstack([st["in"], x])
    done = [st["out"]]
    min_gain = db(-v["reduction"])
    k = v["sensitivity"]
    pos = 0
    norm = 2.0 / (DENOISE_N / DENOISE_HOP)  # sqrt-Hann analysis and synthesis sum to N/(2*hop).
    while pos + DENOISE_N <= len(pending):
        spec = np.fft.rfft(pending[pos:pos + DENOISE_N] * window[:, None], axis=0)
        mag = np.abs(spec)
        # Smoothed first: the minimum of the raw spectrum would sit far below the real noise level.
        smooth_mag = mag if st.get("smooth") is None else 0.85 * st["smooth"] + 0.15 * mag
        st["smooth"] = smooth_mag
        floor = st["floor"]
        # Falls at once with the signal and climbs slowly, so it settles under speech.
        floor = smooth_mag.copy() if floor is None else np.minimum(smooth_mag, floor * 1.003 + 1e-7)
        st["floor"] = floor
        gain = np.clip((mag - k * floor) / np.maximum(mag, 1e-9), min_gain, 1.0)
        gain = 0.6 * st["gain"] + 0.4 * gain
        st["gain"] = gain
        frame = np.fft.irfft(spec * gain, n=DENOISE_N, axis=0).astype(np.float32) * window[:, None] * norm
        st["ola"] += frame
        done.append(st["ola"][:DENOISE_HOP].copy())
        st["ola"] = np.vstack([st["ola"][DENOISE_HOP:], np.zeros((DENOISE_HOP, 2), np.float32)])
        pos += DENOISE_HOP
    st["in"] = pending[pos:]
    ready = np.vstack(done)
    st["out"] = ready[len(x):]
    return ready[:len(x)]


def _fx_dehum(x, v, sr, st):
    base = float(v["mains"])
    sections = [_notch_sos(base * i, 30.0, sr) for i in range(1, int(v["harmonics"]) + 1) if base * i < sr * 0.45]
    return _run_sos(x, np.vstack(sections), st, "f")


def _fx_dc_remove(x, v, sr, st):
    return _run_sos(x, signal.butter(1, 10, "highpass", fs=sr, output="sos"), st, "f")


def _read_line(line: np.ndarray, position: np.ndarray) -> np.ndarray:
    """Reads a delay line at fractional sample positions, with linear interpolation."""
    i0 = np.clip(np.floor(position).astype(np.int64), 0, len(line) - 2)
    frac = np.clip(position - i0, 0, 1).astype(np.float32)[:, None]
    return line[i0] * (1 - frac) + line[i0 + 1] * frac


def _with_history(x, st, size):
    hist = st.get("hist")
    if hist is None or len(hist) != size:
        hist = np.zeros((size, 2), np.float32)
    line = np.vstack([hist, x])
    st["hist"] = line[-size:]
    return line


def _clock(st, n):
    start = st.get("t", 0)
    st["t"] = start + n
    return np.arange(start, start + n, dtype=np.float64)


def _modulated_voices(x, st, sr, voices, rate, base_ms, depth_ms):
    """Mixes copies of the signal, each read through a delay swept by its own sine wave."""
    size = int((base_ms + depth_ms) * sr / 1000) + 8
    line = _with_history(x, st, size)
    t = _clock(st, len(x))
    write = size + np.arange(len(x), dtype=np.float64)
    out = np.zeros_like(x)
    for phase in voices:
        lfo = np.sin(2 * np.pi * rate * t / sr + phase)
        out += _read_line(line, write - (base_ms + depth_ms * (0.5 + 0.5 * lfo)) * sr / 1000.0)
    return out / len(voices)


def _fx_chorus(x, v, sr, st):
    # Different phases per voice give the width; the two channels stay in the same delay line.
    wet = _modulated_voices(x, st, sr, (0.0, 2.1, 4.2), v["rate"], 15.0, v["depth"])
    return x * (1 - v["mix"] / 100.0) + wet * (v["mix"] / 100.0)


def _fx_vibrato(x, v, sr, st):
    return _modulated_voices(x, st, sr, (0.0,), v["rate"], 1.0, v["depth"])


def _fx_flanger(x, v, sr, st):
    n = len(x)
    size = int(12 * sr / 1000) + 8
    hist = st.get("hist")
    if hist is None:
        hist = np.zeros((size, 2), np.float32)
    line = np.vstack([hist, np.zeros_like(x)])
    t = _clock(st, n)
    depth, fb, mix = v["depth"], v["feedback"] / 100.0, v["mix"] / 100.0
    delay = (1.0 + depth * (0.5 + 0.5 * np.sin(2 * np.pi * v["rate"] * t / sr))) * sr / 1000.0
    wet = np.empty_like(x)
    step = 32  # Shorter than the 1 ms minimum delay, so each chunk only reads written samples.
    for i in range(0, n, step):
        j = min(n, i + step)
        chunk = _read_line(line, size + np.arange(i, j, dtype=np.float64) - delay[i:j])
        wet[i:j] = chunk
        line[size + i:size + j] = x[i:j] + chunk * fb
    st["hist"] = line[-size:]
    return x * (1 - mix) + wet * mix


def _fx_phaser(x, v, sr, st):
    n = len(x)
    stages = max(2, int(v["stages"]) // 2 * 2)
    t = _clock(st, n)
    mix = v["mix"] / 100.0
    zi = st.get("zi")
    if zi is None or zi.shape[0] != stages:
        zi = np.zeros((stages, 2, 2))
    wet = np.empty_like(x)
    step = 64
    for i in range(0, n, step):
        j = min(n, i + step)
        sweep = 0.5 + 0.5 * math.sin(2 * math.pi * v["rate"] * t[i] / sr)
        freq = 200.0 * (8.0 ** sweep)  # 200 Hz to 1.6 kHz, evenly in octaves.
        tan = math.tan(math.pi * min(freq, sr * 0.45) / sr)
        c = (tan - 1) / (tan + 1)
        sos = np.tile([c, 1.0, 0.0, 1.0, c, 0.0], (stages, 1))
        y, zi = signal.sosfilt(sos, x[i:j], axis=0, zi=zi)
        wet[i:j] = y
    st["zi"] = zi
    # Summing with the all-passed copy is what cuts the moving notches.
    return (x * (1 - mix * 0.5) + wet * (mix * 0.5)).astype(np.float32)


def _fx_tremolo(x, v, sr, st):
    t = _clock(st, len(x))
    depth = v["depth"] / 100.0
    return x * (1 - depth * (0.5 + 0.5 * np.sin(2 * np.pi * v["rate"] * t / sr))).astype(np.float32)[:, None]


def _fx_autopan(x, v, sr, st):
    t = _clock(st, len(x))
    pos = np.sin(2 * np.pi * v["rate"] * t / sr) * (v["depth"] / 100.0)
    return x * np.column_stack([np.minimum(1, 1 - pos), np.minimum(1, 1 + pos)]).astype(np.float32)


def _fx_ringmod(x, v, sr, st):
    t = _clock(st, len(x))
    mix = v["mix"] / 100.0
    return x * (1 - mix + mix * np.sin(2 * np.pi * v["freq"] * t / sr)).astype(np.float32)[:, None]


def _fx_overdrive(x, v, sr, st):
    y = np.tanh(x * db(v["drive"]))
    y = _run_sos(y, signal.butter(1, min(v["tone"], sr * 0.45), "lowpass", fs=sr, output="sos"), st, "f")
    return y * db(v["level"])


def _fx_bitcrush(x, v, sr, st):
    n = len(x)
    k = max(1, int(v["downsample"]))
    t = _clock(st, n).astype(np.int64)
    held = st.get("held", np.zeros(2, np.float32))
    # Each output sample holds the most recent input sample on the k-sample grid.
    index = t - t % k - int(t[0])
    y = np.where((index >= 0)[:, None], x[np.maximum(index, 0)], held)
    grid = np.nonzero(t % k == 0)[0]
    st["held"] = x[grid[-1]].copy() if len(grid) else held
    levels = 2 ** (max(1, int(v["bits"])) - 1)
    return (np.round(y * levels) / levels).astype(np.float32)


def _fx_exciter(x, v, sr, st):
    high = _run_sos(x, signal.butter(2, min(v["freq"], sr * 0.45), "highpass", fs=sr, output="sos"), st, "f")
    return x + np.tanh(high * 4.0).astype(np.float32) * (v["amount"] / 100.0) * 0.25


def _fx_ping_pong(x, v, sr, st):
    d = max(1, int(v["time"] / 1000.0 * sr))
    fb, mix = v["feedback"] / 100.0, v["mix"] / 100.0
    buf = st.get("buf")
    if buf is None or len(buf) != d:
        buf = np.zeros((d, 2), np.float32)
        st["pos"] = 0
    pos = st.get("pos", 0)
    out = np.empty_like(x)
    i, n = 0, len(x)
    while i < n:
        step = min(n - i, d - pos)
        wet = buf[pos:pos + step].copy()
        out[i:i + step] = x[i:i + step] * (1 - mix) + wet * mix
        # Mono input enters on the left; the swap sends each repeat to the other side.
        mono = x[i:i + step].mean(axis=1)
        buf[pos:pos + step, 0] = mono + wet[:, 1] * fb
        buf[pos:pos + step, 1] = wet[:, 0] * fb
        pos = (pos + step) % d
        i += step
    st["buf"], st["pos"] = buf, pos
    return out


def _fx_pitch_shift(x, v, sr, st):
    """Two crossfaded delay taps sweeping at the rate that shifts pitch. Adds about 45 ms at most."""
    window = 2048
    line = _with_history(x, st, window + 8)
    t = _clock(st, len(x))
    write = window + 8 + np.arange(len(x), dtype=np.float64)
    ratio = 2.0 ** (v["semitones"] / 12.0)
    phase = (t * (1.0 - ratio) / window) % 1.0
    out = np.zeros_like(x)
    for ph in (phase, (phase + 0.5) % 1.0):
        gain = (np.sin(np.pi * ph) ** 2).astype(np.float32)[:, None]
        out += _read_line(line, write - (1.0 + ph * window)) * gain
    mix = v["mix"] / 100.0
    return x * (1 - mix) + out * mix


def _fx_stereo_width(x, v, sr, st):
    mid = x.mean(axis=1, keepdims=True)
    side = (x[:, :1] - x[:, 1:]) * 0.5 * (v["width"] / 100.0)
    return np.hstack([mid + side, mid - side])


def _fx_fill_left(x, v, sr, st):
    return np.hstack([x[:, :1], x[:, :1]])


def _fx_fill_right(x, v, sr, st):
    return np.hstack([x[:, 1:], x[:, 1:]])


AUDIO_FX = {"vst3": lambda x, v, sr, st: _fx_vst3(x, v, sr, st), "gain": _fx_gain, "eq3": _fx_eq3, "highpass": _fx_highpass, "lowpass": _fx_lowpass,
            "compressor": _fx_compressor, "limiter": _fx_limiter, "delay": _fx_delay, "reverb": _fx_reverb,
            "swap_channels": _fx_swap_channels, "invert_polarity": _fx_invert_polarity, "mono": _fx_mono}


AUDIO_FX.update({name[4:]: fn for name, fn in list(globals().items()) if name.startswith("_fx_")})


def transition_gains(kind: str, p: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    p = np.clip(p, 0, 1).astype(np.float32)
    if kind == "constant_gain":
        return 1 - p, p
    if kind == "exponential":
        return (1 - p) ** 3, p ** 3
    if kind == "s_curve":
        s = p * p * (3 - 2 * p)
        return np.cos(s * np.pi / 2), np.sin(s * np.pi / 2)
    if kind == "logarithmic":
        return 1 - p ** 3, 1 - (1 - p) ** 3
    if kind == "dip_silence":
        # The outgoing clip is gone by the middle; the incoming one starts there.
        return np.clip(1 - 2 * p, 0, 1) ** 2, np.clip(2 * p - 1, 0, 1) ** 2
    return np.cos(p * np.pi / 2), np.sin(p * np.pi / 2)


def _vst3_ready(st, v, sr):
    """The loaded plugin for an effect's current values (loading or re-applying state as needed), or None."""
    from . import plugins
    path, name, state = v.get("plugin") or "", v.get("name") or "", v.get("state") or ""
    if not path or not plugins.available():
        return None
    if st.get("key") != (path, name, sr):
        st.clear()
        st["key"] = (path, name, sr)
        try:
            st["plugin"] = plugins.load(path, name)
        except RuntimeError as e:
            st["error"] = str(e)
            return None
    plugin = st.get("plugin")
    if plugin is not None and st.get("state") != state:
        if state:
            plugins.set_state(plugin, state)
        st["state"] = state
    return plugin


def _delay_line(st, key, x, samples):
    """Delays a stream by ``samples``, keeping the history between blocks."""
    hist = st.get(key)
    if hist is None or len(hist) != samples:
        hist = np.zeros((samples, x.shape[1]), np.float32)
    joined = np.concatenate([hist, x])
    st[key] = joined[len(x):]
    return joined[:len(x)]


def _fx_vst3(x, v, sr, st):
    """A VST3 plugin. ``st`` outlives seeks (loading a plugin takes a while): it keeps the instance, the file and state
    it was loaded with, and the engine generation, so a seek only clears the plugin's tails instead of reloading it.

    The plugin behaves as an exact delay of its latency: pedalboard withholds that many samples at the start of a
    stream, and a queue puts silence in their place. The engine reads this chain's input that much earlier, so the
    result lines up with everything else; the dry part of Mezcla is delayed the same, so the two don't comb."""
    from . import plugins
    plugin = _vst3_ready(st, v, sr)
    if plugin is None:
        return x
    if st.get("gen") != st.get("engine_gen"):
        try:
            plugin.reset()
        except Exception:
            pass
        st.pop("queue", None)
        st.pop("dry", None)
        st["gen"] = st.get("engine_gen")
    try:
        y = plugins.process(plugin, x, sr)
    except Exception as e:  # a plugin that throws mustn't stop playback or an export
        st["error"] = f"El plugin falló: {e}"
        return x
    queue = st.get("queue")
    queue = y if queue is None else np.concatenate([queue, y])
    n = len(x)
    if len(queue) >= n:
        wet, st["queue"] = queue[:n], queue[n:]
    else:  # still filling: what's missing is the start of the stream
        wet, st["queue"] = np.concatenate([np.zeros((n - len(queue), 2), np.float32), queue]), queue[:0]
    mix = min(1.0, max(0.0, float(v.get("mix", 100.0)) / 100.0))
    if mix >= 1.0:
        return wet
    dry = _delay_line(st, "dry", x, plugins.latency(plugin))
    return (dry * (1.0 - mix) + wet * mix).astype(np.float32)


from . import studio_fx  # noqa: E402

for _type, _fn in studio_fx.FX.items():  # all of them, the second series included
    AUDIO_FX[_type] = (lambda fn: lambda x, v, sr, st: fn(x, v, sr, st))(_fn)


class AudioEngine:
    def __init__(self, project: Project, pool: MediaPool | None = None):
        self.project = project
        self.pool = pool or MediaPool()
        self.states: dict = {}
        self.plugin_states: dict = {}  # kept across seeks, see _fx_vst3
        self.latency_sig: dict = {}
        self.generation = 0
        self.expected: dict = {}
        self.meters: dict[str, tuple[float, float]] = {}

    def set_project(self, project: Project):
        self.project = project

    def reset(self):
        self.states.clear()
        self.expected.clear()
        self.generation += 1

    def chain_latency(self, effects: list[Effect], owner: str, frame: float, sr: int) -> int:
        """Samples of delay the chain's plugins add, which its input is read ahead by."""
        from . import plugins
        total = 0
        for e in effects:
            if e.enabled and e.type in studio_fx.FX:
                total += studio_fx.latency(e.type, sr)
                continue
            if e.type != "vst3" or not e.enabled:
                continue
            values = {k: p.at(frame) for k, p in e.params.items()}
            if not values.get("plugin"):
                continue
            plugin = _vst3_ready(self.plugin_states.setdefault((owner, e.id), {}), values, sr)
            if plugin is not None:
                total += plugins.latency(plugin)
        return total

    def _latencies(self, seq: Sequence, frame: float) -> tuple[int, dict, dict]:
        """Master latency, and per track and per clip latencies (only the non-zero ones)."""
        sr = seq.sample_rate
        if not self._has_plugins(seq):
            return 0, {}, {}
        master = self.chain_latency(seq.master_effects, "master" + seq.id, frame, sr)
        tracks, clips = {}, {}
        for t in seq.audio_tracks:
            lt = self.chain_latency(t.effects, t.id, frame, sr)
            if lt:
                tracks[t.id] = lt
            for c in t.clips:
                if any(e.type in ("vst3", "studio_limiter") for e in c.effects):
                    lc = self.chain_latency(c.effects, c.id, frame - c.start, sr)
                    if lc:
                        clips[c.id] = lc
        return master, tracks, clips

    @staticmethod
    def _has_plugins(seq: Sequence) -> bool:
        """Whether anything in the sequence can add latency (VST3 plugins, Muro's lookahead)."""
        def lat(e):
            return e.type == "vst3" or e.type == "studio_limiter"
        if any(lat(e) for e in seq.master_effects):
            return True
        return any(any(lat(e) for e in t.effects) or any(lat(e) for c in t.clips for e in c.effects)
                   for t in seq.audio_tracks)

    def plugin_errors(self) -> list[str]:
        return [st["error"] for st in self.plugin_states.values() if st.get("error")]

    def _state(self, key) -> dict:
        return self.states.setdefault(key, {})

    def _apply_chain(self, x, effects: list[Effect], frame: float, sr: int, owner: str):
        for e in effects:
            if not e.enabled or e.definition.fixed:
                continue
            fn = AUDIO_FX.get(e.type)
            if fn is None:
                continue
            values = {k: p.at(frame) for k, p in e.params.items()}
            if e.type == "vst3":
                st = self.plugin_states.setdefault((owner, e.id), {})
                st["engine_gen"] = self.generation
            else:
                st = self._state((owner, e.id))
            if e.type in studio_fx.WITH_METERS:
                x = studio_fx.FX[e.type](x, values, sr, st, e.id)  # its panel shows what it's doing
            else:
                x = fn(x, values, sr, st)
        return x

    def _read_source(self, seq: Sequence, clip: Clip, rel_start: float, n: int, depth: int) -> np.ndarray:
        """Reads ``n`` output samples of source audio from a clip relative start (in frames)."""
        sr = seq.sample_rate
        speed = clip.speed
        media = self.project.media_by_id(clip.media_id)
        if clip.remap:
            return self._read_ramped(seq, clip, media, rel_start, n, depth)
        rel_end = rel_start + n / sr * seq.fps
        if clip.reverse:
            s0 = clip.source_frame(rel_end - 1)
        else:
            s0 = clip.source_frame(rel_start)
        start = int(round(s0 / seq.fps * sr))
        count = max(1, int(math.ceil(n * speed)))
        if media is None:
            return np.zeros((n, 2), np.float32)
        if media.kind == "sequence":
            nested = self.project.sequence_by_id(media.sequence_id)
            if nested is None or depth >= MAX_NEST:
                return np.zeros((n, 2), np.float32)
            data = self.mix(nested, start, count, depth + 1)
        elif media.has_audio:
            reader = self.pool.audio_reader(media.path, sr)
            if reader is None:
                return np.zeros((n, 2), np.float32)
            neg = max(0, -start)
            data = reader.read(max(start, 0), count - neg) if count > neg else np.zeros((0, 2), np.float32)
            if neg:
                data = np.vstack([np.zeros((min(neg, count), 2), np.float32), data])
        else:
            return np.zeros((n, 2), np.float32)
        if clip.reverse:
            data = data[::-1]
        if count != n:
            pos = np.arange(n) * (count / n)
            idx = np.arange(count)
            data = np.column_stack([np.interp(pos, idx, data[:, 0]), np.interp(pos, idx, data[:, 1])]).astype(np.float32)
        return data

    def _read_ramped(self, seq, clip, media, rel_start: float, n: int, depth: int) -> np.ndarray:
        """A clip with a speed ramp: each output sample reads its own source position, like tape at varying speed."""
        sr, fps = seq.sample_rate, seq.fps
        rels = rel_start + np.arange(n) / sr * fps
        pos = np.asarray(clip.source_frame(rels), np.float64) / fps * sr
        a = int(math.floor(pos.min()))
        b = int(math.ceil(pos.max())) + 2
        count = b - a
        if media is None:
            return np.zeros((n, 2), np.float32)
        if media.kind == "sequence":
            nested = self.project.sequence_by_id(media.sequence_id)
            if nested is None or depth >= MAX_NEST:
                return np.zeros((n, 2), np.float32)
            data = self.mix(nested, a, count, depth + 1)
        elif media.has_audio:
            reader = self.pool.audio_reader(media.path, sr)
            if reader is None:
                return np.zeros((n, 2), np.float32)
            neg = max(0, -a)
            data = reader.read(max(a, 0), count - neg) if count > neg else np.zeros((0, 2), np.float32)
            if neg:
                data = np.vstack([np.zeros((min(neg, count), 2), np.float32), data])
        else:
            return np.zeros((n, 2), np.float32)
        if len(data) < 2:
            return np.zeros((n, 2), np.float32)
        idx = np.arange(len(data))
        local = pos - a
        return np.column_stack([np.interp(local, idx, data[:, 0]), np.interp(local, idx, data[:, 1])]).astype(np.float32)

    def _clip_audio(self, seq: Sequence, track: Track, clip: Clip, start: int, n: int, depth: int,
                    lat: int = 0) -> tuple[np.ndarray, int] | None:
        """Returns (samples, offset into the block) for the part of a clip inside the block.

        ``lat`` is the delay of the clip's own plugins: its source is read that much ahead, and the chain keeps
        running that long past the clip's end so the plugins' last samples come out."""
        sr, fps = seq.sample_rate, seq.fps
        first_f, last_f = clip.start, clip.end
        fades = []
        for tr in track.transitions:
            rng = track.transition_range(tr)
            if rng is None:
                continue
            if tr.clip_a == clip.id:
                last_f = max(last_f, rng[1])
                fades.append((tr, rng, "a"))
            elif tr.clip_b == clip.id:
                first_f = min(first_f, rng[0])
                fades.append((tr, rng, "b"))
        c0 = int(round(first_f * sr / fps))
        c1 = int(round(last_f * sr / fps))
        a, b = max(start + lat, c0), min(start + lat + n, c1 + lat)  # in the chain's input time
        if b <= a:
            return None
        count = b - a
        rel0 = a / sr * fps - clip.start
        real = min(b, c1) - a
        if real > 0:
            x = self._read_source(seq, clip, rel0, real, depth)
            if real < count:
                x = np.concatenate([x, np.zeros((count - real, 2), np.float32)])
        else:
            x = np.zeros((count, 2), np.float32)
        x = self._apply_chain(x, clip.effects, rel0, sr, clip.id)
        a -= lat  # the chain's output is ``lat`` behind its input
        rel0 = a / sr * fps - clip.start
        frames = rel0 + np.arange(count) / sr * fps
        vol = clip.fixed("volume")
        if vol.enabled:
            p = vol.params["level"]
            if p.animated:
                # Interpolate the dB curve and convert, so fades sound natural.
                xs = np.array([k[0] for k in p.keys], dtype=np.float64)
                ys = np.array([k[1] for k in p.keys], dtype=np.float64)
                gains = 10.0 ** (np.interp(frames, xs, ys) / 20.0)
                gains[np.interp(frames, xs, ys) <= -96] = 0
                x = x * gains[:, None].astype(np.float32)
            else:
                g = db(float(p.value))
                if g != 1.0:
                    x = x * g
        pan_fx = clip.fixed("pan")
        if pan_fx.enabled:
            x = self._pan(x, pan_fx.params["pan"].at(rel0))
        for tr, rng, side in fades:
            pos = (a + np.arange(count)) / sr * fps
            p = (pos - rng[0]) / max(1, rng[1] - rng[0])
            ga, gb = transition_gains(tr.type, p)
            if tr.clip_a is None or tr.clip_b is None:
                g = gb if side == "b" else ga
            else:
                g = ga if side == "a" else gb
            x = x * g[:, None]
        return x, a - start

    @staticmethod
    def _pan(x, pan: float):
        if not pan:
            return x
        p = max(-100.0, min(100.0, float(pan))) / 100.0
        return x * np.array([min(1.0, 1 - p), min(1.0, 1 + p)], np.float32)

    def mix(self, seq: Sequence, start: int, n: int, depth: int = 0) -> np.ndarray:
        """Mixes ``n`` stereo samples starting at sample ``start`` of the sequence. A 5.1 sequence comes out as its
        stereo downmix, which is what playback and the meters use."""
        x = self.mix_channels(seq, start, n, depth)
        if x.shape[1] == 6:
            from .surround import downmix
            return downmix(x)
        return x

    def mix_channels(self, seq: Sequence, start: int, n: int, depth: int = 0) -> np.ndarray:
        """Like mix, in the sequence's own layout: samples × 2, or × 6 for 5.1 (L R C LFE Ls Rs)."""
        surround = seq.audio_layout == "5.1"
        channels = 6 if surround else 2
        out = np.zeros((n, channels), np.float32)
        if n <= 0:
            return out
        sr, fps = seq.sample_rate, seq.fps
        block_frame = start / sr * fps
        lat_master, lat_tracks, lat_clips = self._latencies(seq, block_frame)
        if depth == 0:
            signature = (lat_master, tuple(sorted(lat_tracks.items())), tuple(sorted(lat_clips.items())), channels)
            if self.expected.get(seq.id) != start or self.latency_sig.get(seq.id, signature) != signature:
                self.reset()
                self.latency_sig[seq.id] = signature
                pre = lat_master + max(lat_tracks.values(), default=0) + max(lat_clips.values(), default=0)
                if pre:  # pre-roll, so every plugin starts with the audio that comes before ``start``
                    self.expected[seq.id] = start - pre
                    self.mix_channels(seq, start - pre, pre, depth)
            self.latency_sig[seq.id] = signature
            self.expected[seq.id] = start + n
        any_solo = any(t.solo for t in seq.audio_tracks)
        for t in seq.audio_tracks:
            silent = t.muted or (any_solo and not t.solo)
            buf = np.zeros((n, 2), np.float32)
            if not silent:
                track_start = start + lat_master + lat_tracks.get(t.id, 0)
                for clip in t.clips:
                    if not clip.enabled:
                        continue
                    res = self._clip_audio(seq, t, clip, track_start, n, depth, lat_clips.get(clip.id, 0))
                    if res is not None:
                        x, offset = res
                        buf[offset:offset + len(x)] += x
                buf = self._apply_chain(buf, t.effects, block_frame, sr, t.id)
                buf = buf * db(float(t.volume.at(block_frame)))
                if surround:
                    from .surround import upmix
                    out += upmix(buf, t, sr, self._state((t.id, "surround")))
                else:
                    buf = self._pan(buf, t.pan.at(block_frame))
                    out += buf
            if depth == 0:
                self.meters[t.id] = (float(np.abs(buf[:, 0]).max()), float(np.abs(buf[:, 1]).max()))
        owner = "master" + seq.id
        if surround:  # stereo effects on each pair: front, centre + LFE, surrounds (each with its own state)
            for i, suffix in ((0, ""), (2, "/c"), (4, "/s")):
                out[:, i:i + 2] = self._apply_chain(np.ascontiguousarray(out[:, i:i + 2]), seq.master_effects,
                                                    block_frame, sr, owner + suffix)
        else:
            out = self._apply_chain(out, seq.master_effects, block_frame, sr, owner)
        out = out * db(float(seq.master_db.at(block_frame)))
        if depth == 0:
            mon = out
            if surround:
                from .surround import downmix
                mon = downmix(out)
                self.meters["surround"] = tuple(float(np.abs(out[:, i]).max()) for i in range(6))
            self.meters["master"] = (float(np.abs(mon[:, 0]).max()), float(np.abs(mon[:, 1]).max()))
        return out
