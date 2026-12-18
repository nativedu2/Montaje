"""Warp stabilizer: the camera's shake is measured once per file, then each frame is moved against it.

Analysis tracks corners between consecutive frames at low resolution and keeps, per frame of the file, the camera's
movement (x, y, rotation). Rendering smooths that path and shifts the frame by the difference, zooming slightly so the
moving edges stay outside the picture. Results live in data/cache/stabilize, one small file per video.
"""
from __future__ import annotations

import math
import threading
from pathlib import Path

import av
import cv2
import numpy as np

ANALYSIS_HEIGHT = 360
VERSION = 1
_loaded: dict[str, "Path | None"] = {}
_cache: dict[str, dict] = {}
_lock = threading.Lock()


def analysis_dir() -> Path:
    from ..paths import cache_dir
    d = cache_dir() / "stabilize"
    d.mkdir(parents=True, exist_ok=True)
    return d


def analysis_path(path: str, folder: Path | None = None) -> Path:
    from .proxy import media_key
    return (folder or analysis_dir()) / f"{media_key(path)}_v{VERSION}.npz"


def analyze(path: str, out: Path, progress=None, cancelled=None) -> bool:
    """Writes the camera path of a whole video. Returns False if cancelled."""
    with av.open(path) as c:
        vs = next(s for s in c.streams.video if not (s.disposition & av.stream.Disposition.attached_pic))
        vs.thread_type = "AUTO"
        rate = float(vs.average_rate or vs.guessed_rate or 25)
        duration = float(c.duration / av.time_base) if c.duration else 0.0
        scale = ANALYSIS_HEIGHT / max(1, vs.height)
        w = max(16, int(round(vs.width * scale)))
        start = float(c.start_time / av.time_base) if c.start_time else 0.0
        times, motions = [], []
        prev = None
        for frame in c.decode(vs):
            if cancelled and cancelled():
                return False
            gray = frame.reformat(w, ANALYSIS_HEIGHT, "gray").to_ndarray()
            t = (float(frame.time) if frame.time is not None else len(times) / rate) - start
            step = (0.0, 0.0, 0.0)
            if prev is not None:
                step = _step(prev, gray)
            times.append(t)
            motions.append(step)
            prev = gray
            if progress and duration and len(times) % 15 == 0:
                progress(min(0.99, t / duration))
    m = np.array(motions, np.float64).reshape(-1, 3)
    m[:, :2] /= scale  # back to the file's own pixels
    path_xyz = np.cumsum(m, axis=0)
    tmp = out.with_suffix(".part.npz")
    np.savez(tmp, times=np.array(times), path=path_xyz, width=vs.width, height=vs.height, fps=rate)
    tmp.replace(out)
    if progress:
        progress(1.0)
    with _lock:
        _cache.pop(str(out), None)
    return True


def _step(prev: np.ndarray, gray: np.ndarray) -> tuple[float, float, float]:
    pts = cv2.goodFeaturesToTrack(prev, maxCorners=250, qualityLevel=0.01, minDistance=12, blockSize=3)
    if pts is None or len(pts) < 8:
        return 0.0, 0.0, 0.0
    nxt, status, _ = cv2.calcOpticalFlowPyrLK(prev, gray, pts, None, winSize=(21, 21), maxLevel=3)
    good = status.reshape(-1) == 1
    if good.sum() < 8:
        return 0.0, 0.0, 0.0
    m, _inl = cv2.estimateAffinePartial2D(pts[good], nxt[good], method=cv2.RANSAC, ransacReprojThreshold=3.0)
    if m is None:
        return 0.0, 0.0, 0.0
    return float(m[0, 2]), float(m[1, 2]), math.atan2(m[1, 0], m[0, 0])


def load(path: str, folder: Path | None = None) -> dict | None:
    """The analysis of a video, or None if it hasn't been done yet."""
    try:
        f = analysis_path(path, folder)
    except OSError:
        return None
    key = str(f)
    with _lock:
        if key in _cache:
            return _cache[key]
    if not f.exists():
        return None
    with np.load(f) as z:
        data = {"times": z["times"], "path": z["path"], "width": int(z["width"]), "height": int(z["height"])}
    data["cum"] = np.vstack([np.zeros((1, 3)), np.cumsum(data["path"], axis=0)])
    with _lock:
        _cache[key] = data
    return data


def correction(data: dict, seconds: float, radius: int) -> tuple[float, float, float]:
    """How far to move the frame at ``seconds`` (x, y in file pixels; angle in radians) to follow the smooth path."""
    times, path, cum = data["times"], data["path"], data["cum"]
    n = len(times)
    if n == 0:
        return 0.0, 0.0, 0.0
    i = int(np.clip(np.searchsorted(times, seconds + 1e-6) - 1, 0, n - 1))
    a, b = max(0, i - radius), min(n, i + radius + 1)
    smooth = (cum[b] - cum[a]) / (b - a)
    d = smooth - path[i]
    return float(d[0]), float(d[1]), float(d[2])


def warp(img: np.ndarray, dx: float, dy: float, da: float, zoom: float) -> np.ndarray:
    """Moves an image (any size; offsets already scaled to it), then zooms about the centre."""
    h, w = img.shape[:2]
    # OpenCV's angle turns the other way round from the one measured in image coordinates (y down).
    m = cv2.getRotationMatrix2D((w / 2.0, h / 2.0), -math.degrees(da), zoom)
    m[0, 2] += dx * zoom
    m[1, 2] += dy * zoom
    return cv2.warpAffine(img, m, (w, h), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT)
