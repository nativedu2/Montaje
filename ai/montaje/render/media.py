"""Media access: probing, frame-accurate video reading, audio reading, stills."""
from __future__ import annotations

import threading
from collections import OrderedDict
from pathlib import Path

import av
import cv2
import numpy as np

from ..core.model import MediaItem

# Do not call av.logging.set_level: its Python callback can deadlock with multithreaded decoding.

IMAGE_EXT = {".png", ".jpg", ".jpeg", ".tif", ".tiff", ".bmp", ".webp", ".exr"}
VIDEO_EXT = {".mp4", ".mov", ".mkv", ".avi", ".mxf", ".webm", ".m4v", ".mts", ".m2ts", ".ts", ".mpg",
             ".mpeg", ".wmv", ".flv", ".3gp", ".ogv", ".vob", ".dv"}
AUDIO_EXT = {".wav", ".mp3", ".aac", ".m4a", ".flac", ".ogg", ".opus", ".aif", ".aiff", ".wma"}
ALL_EXT = IMAGE_EXT | VIDEO_EXT | AUDIO_EXT


def read_image(path: str) -> np.ndarray:
    """Reads a still as uint8 RGB or RGBA. Goes through bytes to handle non-ASCII Windows paths."""
    data = np.fromfile(path, dtype=np.uint8)
    img = cv2.imdecode(data, cv2.IMREAD_UNCHANGED)
    if img is None:
        raise ValueError(f"No se pudo leer la imagen: {path}")
    if img.dtype == np.uint16:
        img = (img / 257.0).astype(np.uint8)
    elif img.dtype in (np.float32, np.float64):
        img = (np.clip(img, 0, 1) * 255).astype(np.uint8)
    if img.ndim == 2:
        return cv2.cvtColor(img, cv2.COLOR_GRAY2RGB)
    if img.shape[2] == 4:
        return cv2.cvtColor(img, cv2.COLOR_BGRA2RGBA)
    return cv2.cvtColor(img, cv2.COLOR_BGR2RGB)


def probe(path: str, bin: str = "") -> MediaItem:
    p = Path(path)
    ext = p.suffix.lower()
    if ext in IMAGE_EXT:
        img = read_image(str(p))
        return MediaItem("image", str(p), p.name, width=img.shape[1], height=img.shape[0],
                         has_video=True, bin=bin, codec=ext[1:])
    with av.open(str(p)) as c:
        vs = next((s for s in c.streams.video
                   if not (s.disposition & av.stream.Disposition.attached_pic)), None)
        audio = c.streams.audio[0] if c.streams.audio else None
        if vs is None and audio is None:
            raise ValueError(f"Sin pistas de vídeo ni audio: {path}")
        duration = float(c.duration / av.time_base) if c.duration else 0.0
        if not duration:
            for s in (vs, audio):
                if s is not None and s.duration and s.time_base:
                    duration = max(duration, float(s.duration * s.time_base))
        m = MediaItem("video" if vs is not None else "audio", str(p), p.name, duration=duration,
                      has_video=vs is not None, has_audio=audio is not None, bin=bin)
        if vs is not None:
            m.width, m.height = vs.width, vs.height
            rate = vs.average_rate or vs.guessed_rate or vs.base_rate
            m.fps = float(rate) if rate else 25.0
            m.codec = vs.codec_context.name
        if audio is not None:
            m.channels = audio.codec_context.channels
            m.sample_rate = audio.codec_context.sample_rate
            if vs is None:
                m.codec = audio.codec_context.name
    return m


def _colorspace(frame):
    """Decoders often leave colorspace unset; HD and larger is BT.709 by convention."""
    cs = int(frame.colorspace)
    if cs in (1, 5, 6, 9, 10):
        return cs
    return 1 if frame.height >= 720 else 5


class VideoReader:
    CACHE_BYTES = 600 * 1024 * 1024
    FORWARD_DECODE_LIMIT = 90

    def __init__(self, path: str):
        self.path = path
        self.lock = threading.Lock()
        self.container = av.open(path)
        self.stream = next(s for s in self.container.streams.video
                           if not (s.disposition & av.stream.Disposition.attached_pic))
        self.stream.thread_type = "AUTO"
        rate = self.stream.average_rate or self.stream.guessed_rate or self.stream.base_rate
        self.fps = float(rate) if rate else 25.0
        self.tb = float(self.stream.time_base)
        cstart = self.container.start_time
        self.offset = float(cstart / av.time_base) if cstart else 0.0
        self.width = self.stream.width
        self.height = self.stream.height
        self.cache: OrderedDict = OrderedDict()
        self.cache_bytes = 0
        self.last_index = -10 ** 9
        self.last_frame = None
        self.gen = None
        self.eof_index = None

    def close(self):
        with self.lock:
            self.cache.clear()
            self.gen = None
            self.last_frame = None
            self.container.close()

    def _convert(self, frame, scale: float) -> np.ndarray:
        w = max(2, int(round(frame.width * scale)))
        h = max(2, int(round(frame.height * scale)))
        has_alpha = len(frame.format.components) in (2, 4)
        fmt = "rgba" if has_alpha else "rgb24"
        kw = {}
        if frame.format.name.startswith(("yuv", "yuva", "nv")):
            kw["src_colorspace"] = _colorspace(frame)
            kw["src_color_range"] = 2 if int(frame.color_range) == 2 else 1
        out = frame.reformat(w, h, fmt, interpolation="BILINEAR", dst_color_range=2, **kw)
        return out.to_ndarray()

    def _store(self, key, arr):
        self.cache[key] = arr
        self.cache_bytes += arr.nbytes
        while self.cache_bytes > self.CACHE_BYTES and len(self.cache) > 1:
            _, old = self.cache.popitem(last=False)
            self.cache_bytes -= old.nbytes

    def _index(self, frame) -> int:
        if frame.pts is None:
            return self.last_index + 1
        return int(round((frame.pts * self.tb - self.offset) * self.fps))

    def _seek(self, n: int, back_seconds: float = 0.0):
        t = max(0.0, n / self.fps - back_seconds) + self.offset
        self.container.seek(int(t / self.tb), stream=self.stream, backward=True, any_frame=False)
        self.gen = self.container.decode(self.stream)
        self.last_index = -10 ** 9
        self.last_frame = None

    def frame_at(self, seconds: float, scale: float = 1.0) -> np.ndarray:
        n = max(0, int(seconds * self.fps + 1e-3))
        if self.eof_index is not None:
            n = min(n, self.eof_index)
        key = (n, round(scale, 4))
        with self.lock:
            hit = self.cache.get(key)
            if hit is not None:
                self.cache.move_to_end(key)
                return hit
            if self.gen is None or n <= self.last_index or n > self.last_index + self.FORWARD_DECODE_LIMIT:
                self._seek(n)
            retried = False
            while True:
                try:
                    frame = next(self.gen)
                except (StopIteration, av.error.EOFError):
                    self.eof_index = self.last_index if self.last_index >= 0 else n
                    self.gen = None
                    if self.last_frame is not None:
                        arr = self._convert(self.last_frame, scale)
                        self._store(key, arr)
                        return arr
                    if n > 0:
                        return self._retry_earlier(n, scale, key)
                    raise ValueError(f"Sin fotogramas decodificables: {self.path}")
                idx = self._index(frame)
                if idx > n and self.last_index < 0 and n > 0 and not retried:
                    # The seek landed after the target: go further back once.
                    retried = True
                    self._seek(n, 3.0)
                    continue
                self.last_index = idx
                self.last_frame = frame
                if idx >= n:
                    arr = self._convert(frame, scale)
                    self._store(key, arr)
                    return arr
                if n - idx < 8:
                    self._store((idx, round(scale, 4)), self._convert(frame, scale))

    def _retry_earlier(self, n, scale, key):
        self._seek(max(0, n - 1), 3.0)
        last = None
        for frame in self.gen:
            last = frame
        self.gen = None
        if last is None:
            raise ValueError(f"Sin fotogramas decodificables: {self.path}")
        arr = self._convert(last, scale)
        self._store(key, arr)
        self.eof_index = n
        return arr


class AudioReader:
    def __init__(self, path: str, sample_rate: int):
        self.path = path
        self.sr = sample_rate
        self.lock = threading.Lock()
        self.container = av.open(path)
        self.stream = self.container.streams.audio[0]
        self.tb = float(self.stream.time_base)
        cstart = self.container.start_time
        self.offset = float(cstart / av.time_base) if cstart else 0.0
        self.buf = np.zeros((0, 2), dtype=np.float32)
        self.buf_start = 0
        self.eof = False
        self.gen = None
        self.resampler = None

    def close(self):
        with self.lock:
            self.gen = None
            self.container.close()

    def _seek(self, sample: int):
        t = max(0.0, sample / self.sr - 0.25) + self.offset
        self.container.seek(int(t / self.tb), stream=self.stream, backward=True, any_frame=False)
        self.gen = self.container.decode(self.stream)
        self.resampler = av.AudioResampler(format="fltp", layout="stereo", rate=self.sr)
        self.buf = np.zeros((0, 2), dtype=np.float32)
        self.buf_start = None
        self.eof = False

    def _append(self, frames, input_pts):
        for f in frames:
            arr = f.to_ndarray().T.astype(np.float32)
            if arr.ndim == 1:
                arr = np.column_stack([arr, arr])
            if self.buf_start is None:
                pos = (input_pts * self.tb - self.offset) if input_pts is not None else 0.0
                self.buf_start = int(round(pos * self.sr))
            self.buf = np.concatenate([self.buf, arr]) if len(self.buf) else arr

    def _decode_more(self):
        try:
            frame = next(self.gen)
        except (StopIteration, av.error.EOFError):
            self.eof = True
            self._append(self.resampler.resample(None), None)
            return
        self._append(self.resampler.resample(frame), frame.pts)

    def read(self, start: int, n: int) -> np.ndarray:
        out = np.zeros((n, 2), dtype=np.float32)
        if n <= 0:
            return out
        with self.lock:
            contiguous = (self.gen is not None and self.buf_start is not None
                          and self.buf_start <= max(start, 0) <= self.buf_start + len(self.buf) + self.sr // 4)
            if not contiguous:
                self._seek(max(start, 0))
            end = start + n
            while not self.eof and (self.buf_start is None or self.buf_start + len(self.buf) < end):
                self._decode_more()
            if self.buf_start is None:
                return out
            a = max(start, self.buf_start)
            b = min(end, self.buf_start + len(self.buf))
            if b > a:
                out[a - start:b - start] = self.buf[a - self.buf_start:b - self.buf_start]
            drop = start - self.buf_start - self.sr
            if drop > 0:
                self.buf = self.buf[drop:]
                self.buf_start += drop
        return out


class MediaPool:
    """Lazily opened readers. One pool per consumer thread (preview, export, thumbnails)."""

    def __init__(self, use_proxies: bool = False, proxy_folder=None):
        self.video: dict = {}
        self.audio: dict[tuple, AudioReader] = {}
        self.images: dict[tuple, np.ndarray] = {}
        self.failed: set = set()
        self.use_proxies = use_proxies  # export never sets this
        self.proxy_folder = proxy_folder
        self._proxy_names: dict[str, object] = {}

    def _proxy_for(self, path: str):
        if path not in self._proxy_names:
            from .proxy import proxy_path
            self._proxy_names[path] = proxy_path(path, self.proxy_folder)
        p = self._proxy_names[path]
        return p if p is not None and p.exists() else None

    def video_reader(self, path: str):
        if self.use_proxies:
            proxy = self._proxy_for(path)
            if proxy is not None:
                r = self._proxied(path, proxy)
                if r is not None:
                    return r
        return self._original(path)

    def _proxied(self, path, proxy):
        key = ("proxy", path)
        r = self.video.get(key)
        if r is None and key not in self.failed:
            orig = self._original(path)
            if orig is None:
                return None
            try:
                from .proxy import ScaledReader
                r = ScaledReader(VideoReader(str(proxy)), orig.width, orig.height)
            except Exception:
                self.failed.add(key)
                return None
            self.video[key] = r
        return r

    def _original(self, path: str) -> VideoReader | None:
        if path in self.failed:
            return None
        r = self.video.get(path)
        if r is None:
            try:
                r = VideoReader(path)
            except Exception:
                self.failed.add(path)
                return None
            self.video[path] = r
        return r

    def audio_reader(self, path: str, sr: int) -> AudioReader | None:
        key = (path, sr)
        if key in self.failed:
            return None
        r = self.audio.get(key)
        if r is None:
            try:
                r = AudioReader(path, sr)
            except Exception:
                self.failed.add(key)
                return None
            self.audio[key] = r
        return r

    def image(self, path: str, scale: float) -> np.ndarray | None:
        key = (path, round(scale, 4))
        img = self.images.get(key)
        if img is None:
            try:
                img = read_image(path)
            except Exception:
                return None
            if abs(scale - 1.0) > 0.001:
                img = cv2.resize(img, (max(2, int(img.shape[1] * scale)), max(2, int(img.shape[0] * scale))),
                                 interpolation=cv2.INTER_AREA)
            if len(self.images) > 64:
                self.images.pop(next(iter(self.images)))
            self.images[key] = img
        return img

    def close(self):
        for r in list(self.video.values()) + list(self.audio.values()):
            try:
                r.close()
            except Exception:
                pass
        self.video.clear()
        self.audio.clear()
        self.images.clear()
