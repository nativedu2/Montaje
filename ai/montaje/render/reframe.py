"""Auto reframe: a copy of a sequence in another shape (vertical 9:16, square...) where each clip follows the people
in it. Faces are found with the bundled YuNet detector; with no face in sight the picture stays centred."""
from __future__ import annotations

import math
from pathlib import Path

import av
import cv2
import numpy as np

from ..core.model import Sequence, new_id

STEP = 0.25        # seconds between looks at the picture
SMOOTH = 1.5       # seconds of averaging, so the frame glides instead of jerking after every movement
KEY_EVERY = 0.5    # seconds between position keyframes
DETECT_WIDTH = 640

ASPECTS = {"9:16": (9, 16), "4:5": (4, 5), "1:1": (1, 1), "16:9": (16, 9)}


def size_for(seq: Sequence, aspect: str) -> tuple[int, int]:
    """Same height class as the original: a 1920x1080 sequence becomes 1080x1920 in 9:16."""
    a, b = ASPECTS[aspect]
    short = min(seq.width, seq.height)
    if a <= b:
        w, h = short, int(round(short * b / a))
    else:
        w, h = int(round(short * a / b)), short
    return w - w % 2, h - h % 2


def duplicate(seq: Sequence, name: str, width: int, height: int) -> Sequence:
    """A full copy with fresh ids (clips, links, transitions, tracks), in another frame size."""
    d = seq.to_dict()
    links: dict[str, str] = {}
    d["id"] = new_id()
    d["name"], d["width"], d["height"] = name, int(width), int(height)
    for key in ("video_tracks", "audio_tracks"):
        for t in d[key]:
            t["id"] = new_id()
            for c in t["clips"]:
                c["id"] = new_id()
                if c.get("link_id"):
                    c["link_id"] = links.setdefault(c["link_id"], new_id())
                for e in c.get("effects", []):
                    e["id"] = new_id()
            for tr in t["transitions"]:
                tr["id"] = new_id()
    # Transitions point at clips by id: map old ids to new ones.
    mapping = {}
    for key in ("video_tracks", "audio_tracks"):
        for t_old, t_new in zip(getattr(seq, key), d[key]):
            for c_old, c_new in zip(t_old.clips, t_new["clips"]):
                mapping[c_old.id] = c_new["id"]
    for key in ("video_tracks", "audio_tracks"):
        for t in d[key]:
            for tr in t["transitions"]:
                tr["clip_a"] = mapping.get(tr["clip_a"]) if tr["clip_a"] else None
                tr["clip_b"] = mapping.get(tr["clip_b"]) if tr["clip_b"] else None
    for m in d.get("markers", []):
        m["id"] = new_id()
    for c in d.get("captions", []):
        c["id"] = new_id()
    return Sequence.from_dict(d)


def _detector():
    path = Path(__file__).resolve().parent.parent / "ai" / "assets" / "face_detection_yunet_2023mar.onnx"
    try:
        return cv2.FaceDetectorYN.create(str(path), "", (320, 320), 0.6, 0.3, 50)
    except Exception:
        return None


def subject_positions(path: str, seconds: list[float], cancelled=None) -> list[tuple[float, float] | None]:
    """Where the main face is (x, y from 0 to 1) at each time; None where no face is seen."""
    det = _detector()
    out: list[tuple[float, float] | None] = []
    if det is None or not seconds:
        return [None] * len(seconds)
    with av.open(path) as c:
        vs = next(s for s in c.streams.video if not (s.disposition & av.stream.Disposition.attached_pic))
        vs.thread_type = "AUTO"
        start = float(c.start_time / av.time_base) if c.start_time else 0.0
        order = sorted(range(len(seconds)), key=lambda i: seconds[i])
        result: dict[int, tuple[float, float] | None] = {}
        frames = c.decode(vs)
        current = None
        k = 0
        try:
            c.seek(int(max(0.0, seconds[order[0]] + start - 1.0) / float(vs.time_base)), stream=vs, backward=True)
        except Exception:
            pass
        for frame in frames:
            if cancelled and cancelled():
                break
            t = (float(frame.time) if frame.time is not None else 0.0) - start
            current = frame
            while k < len(order) and seconds[order[k]] <= t + 1e-3:
                result[order[k]] = _find(det, current)
                k += 1
            if k >= len(order):
                break
        while k < len(order):  # past the end of the file: the last picture
            result[order[k]] = _find(det, current) if current is not None else None
            k += 1
    return [result.get(i) for i in range(len(seconds))]


def _find(det, frame) -> tuple[float, float] | None:
    h = int(round(frame.height * DETECT_WIDTH / frame.width))
    img = frame.reformat(DETECT_WIDTH, h, "bgr24").to_ndarray()
    det.setInputSize((DETECT_WIDTH, h))
    _, faces = det.detect(img)
    if faces is None or len(faces) == 0:
        return None
    # The biggest face, weighted by confidence, is the subject.
    best = max(faces, key=lambda f: f[2] * f[3] * f[14])
    x, y, w, hh = best[:4]
    return float((x + w / 2) / DETECT_WIDTH), float((y + hh / 2) / h)


def smooth_path(values: list[float | None], step: float = STEP, window: float = SMOOTH) -> list[float]:
    """Fills the gaps (holding the last seen value, centre at the start) and averages over ``window`` seconds."""
    filled = []
    last = None
    first = next((v for v in values if v is not None), 0.5)
    for v in values:
        last = v if v is not None else (last if last is not None else first)
        filled.append(last)
    if not filled:
        return []
    r = max(1, int(round(window / step / 2)))
    arr = np.array(filled, np.float64)
    pad = np.pad(arr, r, mode="edge")
    kernel = np.ones(2 * r + 1) / (2 * r + 1)
    return list(np.convolve(pad, kernel, mode="valid"))


def clip_times(seq: Sequence, clip) -> tuple[list[int], list[float]]:
    """Clip-relative frames to look at, and the matching times in the file."""
    step = max(1, int(round(STEP * seq.fps)))
    rels = list(range(0, max(1, clip.duration), step))
    if rels[-1] != clip.duration - 1 and clip.duration > 1:
        rels.append(clip.duration - 1)
    return rels, [max(0.0, clip.source_frame(r)) / seq.fps for r in rels]


def apply(seq: Sequence, clip, media, rels: list[int], positions: list) -> None:
    """Scales the clip to fill the frame and keyframes its position to follow the subject."""
    sw, sh = max(1, media.width), max(1, media.height)
    fill = max(seq.width / sw, seq.height / sh) * 100.0
    mo = clip.fixed("motion")
    mo.enabled = True
    mo.params["scale"].keys = []
    mo.params["scale"].value = round(fill, 2)
    mo.params["scale_w"].keys = []
    mo.params["scale_w"].value = 100.0
    xs = smooth_path([p[0] if p else None for p in positions])
    ys = smooth_path([p[1] if p else None for p in positions])
    room_x = max(0.0, (sw * fill / 100 - seq.width) / 2)
    room_y = max(0.0, (sh * fill / 100 - seq.height) / 2)
    every = max(1, int(round(KEY_EVERY * seq.fps)))
    for name in ("pos_x", "pos_y"):
        mo.params[name].keys = []
        mo.params[name].value = 0.0
    last_key = None
    for r, x, y in zip(rels, xs, ys):
        if last_key is not None and r - last_key < every and r != rels[-1]:
            continue
        px = float(np.clip((0.5 - x) * sw * fill / 100, -room_x, room_x))
        py = float(np.clip((0.5 - y) * sh * fill / 100, -room_y, room_y))
        # Rounded towards the centre, so a value at the limit never shows the edge of the picture.
        if room_x:
            mo.params["pos_x"].set_key(r, math.trunc(px * 10) / 10, "ease")
        if room_y:
            mo.params["pos_y"].set_key(r, math.trunc(py * 10) / 10, "ease")
        last_key = r
    for name in ("pos_x", "pos_y"):
        p = mo.params[name]
        if p.keys and len({k[1] for k in p.keys}) == 1:  # it never moves: a plain value is easier to adjust
            p.value, p.keys = p.keys[0][1], []
