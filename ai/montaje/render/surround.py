"""5.1 surround: where each track sits among the speakers, and the stereo downmix used to monitor it.

Channel order is FFmpeg's "5.1" layout (L R C LFE Ls Rs), the order AAC, AC-3, FLAC and WAV expect. Positions use
x from -100 (left) to 100 (right) and y from 100 (front) to -100 (back); the speakers stand at the ITU-R BS.775
angles. Between two neighbouring speakers the level is shared with a constant-power law, and towards the middle of
the room the sound spreads over all five.
"""
from __future__ import annotations

import math

import numpy as np
from scipy import signal

CHANNELS = ["L", "R", "C", "LFE", "Ls", "Rs"]
LAYOUT = "5.1"
# Azimuths in degrees, clockwise from the front: the five full-range speakers by index into CHANNELS.
SPEAKERS = {0: -30.0, 1: 30.0, 2: 0.0, 4: -110.0, 5: 110.0}
DEFAULT = {"x": 0.0, "y": 100.0, "width": 100.0, "center": 0.0, "lfe": -96.0}
PRESETS = {
    "front": ("Frente, estéreo (música)", {"x": 0.0, "y": 100.0, "width": 100.0, "center": 0.0, "lfe": -96.0}),
    "center": ("Centro (diálogo)", {"x": 0.0, "y": 100.0, "width": 0.0, "center": 100.0, "lfe": -96.0}),
    "wide": ("Envolvente (ambiente)", {"x": 0.0, "y": 0.0, "width": 100.0, "center": 0.0, "lfe": -96.0}),
    "back": ("Detrás", {"x": 0.0, "y": -100.0, "width": 100.0, "center": 0.0, "lfe": -96.0}),
    "fx": ("Efectos con graves (LFE)", {"x": 0.0, "y": 100.0, "width": 100.0, "center": 0.0, "lfe": -6.0}),
}
DOWNMIX = 1 / math.sqrt(2)


def settings(track) -> dict:
    return {**DEFAULT, **(getattr(track, "surround", None) or {})}


def _pair_gains(az: float, use_center: bool) -> np.ndarray:
    """Constant-power gains over the five speakers for a direction on the ring."""
    ring = sorted((a, i) for i, a in SPEAKERS.items() if use_center or i != 2)
    g = np.zeros(6)
    az = (az + 180.0) % 360.0 - 180.0
    for k in range(len(ring)):
        a0, i0 = ring[k]
        a1, i1 = ring[(k + 1) % len(ring)]
        span = (a1 - a0) % 360.0 or 360.0
        off = (az - a0) % 360.0
        if off <= span:
            t = off / span
            g[i0] += math.cos(t * math.pi / 2)
            g[i1] += math.sin(t * math.pi / 2)
            return g
    return g


def _azimuth(px: float, py: float) -> float:
    """Direction of a point of the square room, bent so its corners are the speakers: front corners at ±30°
    (L, R), back corners at ±110° (Ls, Rs)."""
    t = abs(math.degrees(math.atan2(px, py)))
    if t <= 45:
        a = t / 45 * 30
    elif t <= 135:
        a = 30 + (t - 45) / 90 * 80
    else:
        a = 110 + (t - 135) / 45 * 70
    return a if px >= 0 else -a


def point_gains(x: float, y: float, center: float) -> np.ndarray:
    """Six gains (LFE at 0) for one point. ``center`` (0-100) is how much of a front image the centre speaker takes
    instead of a phantom centre between L and R. On the walls of the room the sound comes from that direction;
    towards the middle it spreads over all five speakers."""
    px, py = max(-1.0, min(1.0, x / 100.0)), max(-1.0, min(1.0, y / 100.0))
    r = max(abs(px), abs(py))
    az = _azimuth(px, py) if r > 1e-6 else 0.0
    c = max(0.0, min(1.0, center / 100.0))
    direct = np.sqrt((1 - c) * _pair_gains(az, False) ** 2 + c * _pair_gains(az, True) ** 2)
    diffuse = np.zeros(6)
    diffuse[[0, 1, 2, 4, 5]] = 1 / math.sqrt(5)
    if c == 0:
        diffuse[[0, 1, 4, 5]], diffuse[2] = 0.5, 0.0
    # Power-preserving blend: on the edge of the room only the direction counts; in the middle, all around.
    return np.sqrt(r * r * direct ** 2 + (1 - r * r) * diffuse ** 2)


def track_gains(track) -> tuple[np.ndarray, np.ndarray, float]:
    """Gains for the track's left and right channels, and the LFE send as a linear gain."""
    s = settings(track)
    spread = 100.0 * max(0.0, min(1.0, s["width"] / 100.0))
    px, py = s["x"], s["y"]
    # The two channels sit either side of the position, along the line from the listener's left to right (with
    # the full width at the front, left lands on L and right on R).
    gl = point_gains(px - spread, py, s["center"])
    gr = point_gains(px + spread, py, s["center"])
    lfe = 0.0 if s["lfe"] <= -96 else 10 ** (s["lfe"] / 20)
    return gl, gr, lfe


_LFE_SOS: dict[int, np.ndarray] = {}


def upmix(x: np.ndarray, track, sr: int, state: dict) -> np.ndarray:
    """A track's stereo signal placed in 5.1 (samples × 6)."""
    gl, gr, lfe = track_gains(track)
    out = x[:, :1] * gl[None, :].astype(np.float32) + x[:, 1:2] * gr[None, :].astype(np.float32)
    if lfe > 0:
        sos = _LFE_SOS.get(sr)
        if sos is None:
            sos = _LFE_SOS[sr] = signal.butter(4, 120, "low", fs=sr, output="sos")
        mono = (x[:, 0] + x[:, 1]) * 0.5
        zi = state.get("lfe")
        if zi is None or zi.shape[0] != sos.shape[0]:
            zi = np.zeros((sos.shape[0], 2))
        y, state["lfe"] = signal.sosfilt(sos, mono, zi=zi)
        out[:, 3] += (y * lfe).astype(np.float32)
    return out.astype(np.float32)


def downmix(x: np.ndarray) -> np.ndarray:
    """5.1 to stereo for monitoring (ITU-R BS.775, LFE left out): a track left at the front comes out unchanged."""
    out = np.empty((len(x), 2), np.float32)
    out[:, 0] = x[:, 0] + DOWNMIX * (x[:, 2] + x[:, 4])
    out[:, 1] = x[:, 1] + DOWNMIX * (x[:, 2] + x[:, 5])
    return out
