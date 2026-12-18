"""Preview render cache: frames rendered ahead of time, reused until the part of the edit they show changes.

The timeline is cut into segments where the same clips, transitions and effects are active. Each segment gets a
signature from everything that affects its picture, measured from the segment's own start rather than from the
start of the sequence; a frame's file name is that signature plus the frame's position inside the segment. So any
change to what a segment shows produces new names (old frames are never shown by mistake), while moving it along
the timeline (a ripple, sliding a clip) keeps its frames.

Segments that are expensive to draw (layers, transitions, effects, nested sequences) are marked "heavy": they get the
red bar until rendered, and are what background rendering works on.
"""
from __future__ import annotations

import hashlib
import json
import os
import threading
from bisect import bisect_right
from pathlib import Path

import cv2
import numpy as np

LIMIT_BYTES = 8 * 1024 ** 3
QUALITY = 92


# Full colour resolution: halving it, the JPEG default, smears coloured titles and edges.
_JPEG_FLAGS = [cv2.IMWRITE_JPEG_QUALITY, QUALITY]
if hasattr(cv2, "IMWRITE_JPEG_SAMPLING_FACTOR"):
    _JPEG_FLAGS += [cv2.IMWRITE_JPEG_SAMPLING_FACTOR, cv2.IMWRITE_JPEG_SAMPLING_FACTOR_444]


def _stat(path: str) -> str:
    try:
        st = os.stat(path)
        return f"{st.st_mtime_ns}:{st.st_size}"
    except OSError:
        return "missing"


class Segments:
    """Segment boundaries, signatures and cost for one sequence state."""

    def __init__(self, project, seq, scale: float, proxies: bool):
        self.starts: list[int] = []
        self.sigs: list[str] = []
        self.heavy: list[bool] = []
        self.end = seq.duration
        self._build(project, seq, scale, proxies)

    def _build(self, project, seq, scale, proxies):
        tracks = [t for t in seq.video_tracks if not t.muted]
        cuts = {0, seq.duration}
        for t in tracks:
            for c in t.clips:
                cuts.update((c.start, c.end))
            for tr in t.transitions:
                rng = t.transition_range(tr)
                if rng:
                    cuts.update(rng)
        base = {"w": seq.width, "h": seq.height, "fps": [seq.fps_num, seq.fps_den], "scale": round(scale, 4),
                "proxies": bool(proxies), "v": 2}
        nested_cache: dict = {}
        cuts = sorted(x for x in cuts if 0 <= x <= seq.duration)
        for a in cuts[:-1]:
            parts, layers, heavy = [], 0, False
            for i, t in enumerate(tracks):
                active = None
                for tr in t.transitions:
                    rng = t.transition_range(tr)
                    if rng and rng[0] <= a < rng[1]:
                        clips = [t.clip_by_id(x) for x in (tr.clip_a, tr.clip_b) if x]
                        td = {k: v for k, v in tr.to_dict().items() if k not in ("id", "clip_a", "clip_b")}
                        td["offset"] = a - rng[0]  # how far into the transition the segment starts
                        active = {"tr": td, "clips": [self._clip(project, c, nested_cache, a)
                                                      for c in clips if c is not None]}
                        heavy = True
                        break
                if active is None:
                    c = t.clip_at(a)
                    if c is not None and c.enabled:
                        active = {"clip": self._clip(project, c, nested_cache, a)}
                        heavy = heavy or self._expensive(project, c)
                if active is not None:
                    layers += 1
                parts.append([i, active])
            sig = hashlib.sha1(json.dumps([base, parts], sort_keys=True, default=str).encode()).hexdigest()[:24]
            self.starts.append(a)
            self.sigs.append(sig)
            self.heavy.append(heavy or layers > 1)

    @staticmethod
    def _expensive(project, clip) -> bool:
        """A clip that can't usually be drawn in real time: effects beyond motion and opacity, a nested sequence,
        speed changes that blend frames."""
        if any(e.enabled and not e.definition.fixed for e in clip.effects):
            return True
        media = project.media_by_id(clip.media_id) if clip.media_id else None
        return media is not None and media.kind == "sequence"

    @staticmethod
    def _clip(project, clip, nested_cache, at: int) -> dict:
        d = clip.to_dict()
        for key in ("id", "link_id", "name", "label", "markers", "start"):
            d.pop(key, None)  # none of these change the picture
        d["offset"] = at - clip.start  # where in the clip the segment starts, instead of where the clip sits
        media = project.media_by_id(clip.media_id) if clip.media_id else None
        if media is not None:
            if media.kind == "sequence":
                key = media.sequence_id
                if key not in nested_cache:
                    nested = project.sequence_by_id(key)
                    nd = nested.to_dict() if nested else None
                    paths = sorted({m.path for m in project.media if m.path})
                    nested_cache[key] = [nd, [(p, _stat(p)) for p in paths]]
                d["nested"] = nested_cache[key]
            else:
                d["media"] = [media.path, _stat(media.path)]
                if any(e.get("type") == "stabilize" for e in d.get("effects", [])):
                    # The picture changes when the stabilizer's analysis appears.
                    from .stabilize import analysis_path
                    try:
                        d["stabilize"] = _stat(str(analysis_path(media.path)))
                    except OSError:
                        d["stabilize"] = "missing"
        return d

    def _index(self, frame: int) -> int:
        i = bisect_right(self.starts, frame) - 1
        return i if 0 <= i < len(self.sigs) and frame < self.end else -1

    def sig_at(self, frame: int) -> str | None:
        i = self._index(frame)
        return self.sigs[i] if i >= 0 else None

    def locate(self, frame: int) -> tuple[str | None, int]:
        """The segment signature and the frame's position inside it: the cache key of that frame."""
        i = self._index(frame)
        if i < 0:
            return None, frame
        return self.sigs[i], frame - self.starts[i]

    def ranges(self):
        """(start, end, sig, heavy) for every segment."""
        for i, a in enumerate(self.starts):
            b = self.starts[i + 1] if i + 1 < len(self.starts) else self.end
            yield a, b, self.sigs[i], self.heavy[i]


class RenderCache:
    """Frames on disk as JPEG files, with an in-memory index of what exists."""

    def __init__(self, folder: Path | None = None):
        if folder is None:
            from ..paths import cache_dir
            folder = cache_dir() / "render"
        self.folder = Path(folder)
        self.folder.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self.index: dict[str, set[int]] = {}
        self.bytes = 0
        for sub in self.folder.iterdir() if self.folder.exists() else []:
            if not sub.is_dir():
                continue
            for f in os.scandir(sub):
                name = f.name
                if not name.endswith(".jpg"):
                    continue
                sig, _, n = name[:-4].rpartition("_")
                try:
                    self.index.setdefault(sig, set()).add(int(n))
                    self.bytes += f.stat().st_size
                except (ValueError, OSError):
                    pass

    def _file(self, sig: str, frame: int) -> Path:
        return self.folder / sig[:2] / f"{sig}_{frame}.jpg"

    def has(self, sig: str | None, frame: int) -> bool:
        return sig is not None and frame in self.index.get(sig, ())

    def get(self, sig: str | None, frame: int) -> np.ndarray | None:
        if not self.has(sig, frame):
            return None
        data = np.fromfile(str(self._file(sig, frame)), np.uint8)
        img = cv2.imdecode(data, cv2.IMREAD_COLOR) if data.size else None
        if img is None:
            with self.lock:
                self.index.get(sig, set()).discard(frame)
            return None
        return cv2.cvtColor(img, cv2.COLOR_BGR2RGB)

    def put(self, sig: str | None, frame: int, rgb: np.ndarray):
        if sig is None:
            return
        ok, buf = cv2.imencode(".jpg", cv2.cvtColor(rgb, cv2.COLOR_RGB2BGR), _JPEG_FLAGS)
        if not ok:
            return
        path = self._file(sig, frame)
        path.parent.mkdir(exist_ok=True)
        buf.tofile(str(path))
        with self.lock:
            self.index.setdefault(sig, set()).add(frame)
            self.bytes += buf.size
        if self.bytes > LIMIT_BYTES:
            self.trim()

    def frames(self, sig: str) -> set[int]:
        return self.index.get(sig, set())

    def trim(self, keep_bytes: int = LIMIT_BYTES * 3 // 4):
        files = []
        for sub in self.folder.iterdir():
            if sub.is_dir():
                files += [(f.stat().st_mtime, f.stat().st_size, Path(f.path)) for f in os.scandir(sub)]
        files.sort()
        total = sum(s for _, s, _ in files)
        for _, size, path in files:
            if total <= keep_bytes:
                break
            path.unlink(missing_ok=True)
            total -= size
            sig, _, n = path.stem.rpartition("_")
            with self.lock:
                self.index.get(sig, set()).discard(int(n) if n.isdigit() else -1)
        self.bytes = total

    def clear(self):
        import shutil
        with self.lock:
            shutil.rmtree(self.folder, ignore_errors=True)
            self.folder.mkdir(parents=True, exist_ok=True)
            self.index.clear()
            self.bytes = 0
