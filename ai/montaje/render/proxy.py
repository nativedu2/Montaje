"""Proxies: light copies of heavy media for smooth editing. Export always reads the originals."""
from __future__ import annotations

import hashlib
import os
from fractions import Fraction
from pathlib import Path

import av

PROXY_HEIGHT = 540
GOP = 12  # short GOP: seeking while scrubbing stays fast


def media_key(path: str) -> str:
    st = os.stat(path)
    return hashlib.sha1(f"{os.path.abspath(path)}|{st.st_mtime_ns}|{st.st_size}".encode()).hexdigest()


def proxy_dir() -> Path:
    from ..paths import cache_dir
    d = cache_dir() / "proxies"
    d.mkdir(parents=True, exist_ok=True)
    return d


def proxy_path(path: str, folder: Path | None = None) -> Path | None:
    try:
        return (folder or proxy_dir()) / f"{media_key(path)}.mp4"
    except OSError:
        return None


def needs_proxy(media) -> bool:
    return media.kind == "video" and media.has_video and media.height > PROXY_HEIGHT * 1.2


def make_proxy(path: str, out: Path, progress=None, cancelled=None) -> bool:
    """Transcodes to about 540p H.264 with short GOPs. Returns False if cancelled."""
    tmp = out.with_suffix(".part.mp4")
    with av.open(path) as src:
        vs = next(s for s in src.streams.video if not (s.disposition & av.stream.Disposition.attached_pic))
        rate = vs.average_rate or vs.guessed_rate or Fraction(25)
        h = PROXY_HEIGHT
        w = max(2, int(round(vs.width * h / vs.height / 2)) * 2)
        duration = float(src.duration / av.time_base) if src.duration else 0.0
        with av.open(str(tmp), "w") as dst:
            os_ = dst.add_stream("libx264", rate=rate)
            os_.width, os_.height = w, h
            os_.pix_fmt = "yuv420p"
            os_.options = {"preset": "veryfast", "crf": "23", "g": str(GOP), "bf": "0"}
            os_.codec_context.time_base = Fraction(1, 1) / Fraction(rate)
            n = 0
            for frame in src.decode(vs):
                if cancelled and cancelled():
                    break
                img = frame.reformat(w, h, "yuv420p", interpolation="BILINEAR")
                img.pts = n
                img.time_base = os_.codec_context.time_base
                n += 1
                for pkt in os_.encode(img):
                    dst.mux(pkt)
                if progress and duration and frame.time is not None and n % 10 == 0:
                    progress(min(1.0, frame.time / duration))
            for pkt in os_.encode(None):
                dst.mux(pkt)
    if cancelled and cancelled():
        tmp.unlink(missing_ok=True)
        return False
    os.replace(tmp, out)
    if progress:
        progress(1.0)
    return True


class ScaledReader:
    """Reads a proxy but answers in the original's pixel sizes, so the compositor never notices."""

    def __init__(self, proxy, width: int, height: int):
        self.inner = proxy
        self.width, self.height = width, height
        self.fps = proxy.fps
        self.path = proxy.path

    def frame_at(self, seconds: float, scale: float = 1.0):
        import cv2
        w = max(2, int(round(self.width * scale)))
        h = max(2, int(round(self.height * scale)))
        img = self.inner.frame_at(seconds, min(1.0, scale * self.width / self.inner.width))
        if img.shape[1] != w or img.shape[0] != h:
            img = cv2.resize(img, (w, h), interpolation=cv2.INTER_LINEAR)
        return img

    def close(self):
        self.inner.close()
