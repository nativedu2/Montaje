"""Follows a region of the picture over time (a face to blur, an object to mask) by matching what it looks like
frame after frame. Works on a small grey copy of each frame, so it runs on the CPU at many frames per second."""
from __future__ import annotations

import av
import cv2
import numpy as np

WIDTH = 480
LOST = 0.35     # below this match score the region is held where it was
LEARN = 0.15    # how much each good match updates what the region looks like (lighting, small turns)


def track(path: str, seconds: list[float], cx: float, cy: float, w: float, h: float, cancelled=None,
          progress=None) -> list[tuple[float, float, float]]:
    """Region centre (cx, cy in 0..1) at each time in ``seconds`` (ascending), starting from the given region at the
    first one. Returns (cx, cy, score) per time; score is how sure the match was (0..1)."""
    if not seconds:
        return []
    out = []
    with av.open(path) as c:
        vs = next(s for s in c.streams.video if not (s.disposition & av.stream.Disposition.attached_pic))
        vs.thread_type = "AUTO"
        offset = float(c.start_time / av.time_base) if c.start_time else 0.0
        rate = float(vs.average_rate or vs.guessed_rate or 25)
        H = max(16, int(round(vs.height * WIDTH / vs.width)))
        if seconds[0] > 1.0:
            c.seek(int((seconds[0] + offset - 1.0) / float(vs.time_base)), stream=vs, backward=True)
        tw, th = max(8, int(w * WIDTH)), max(8, int(h * H))
        x, y = cx * WIDTH, cy * H
        template = None
        k = 0
        last = None
        for frame in c.decode(vs):
            if cancelled and cancelled():
                break
            t = (float(frame.time) if frame.time is not None else 0.0) - offset
            if t < seconds[k] - 0.5 / rate:
                continue
            gray = frame.reformat(WIDTH, H, "gray").to_ndarray().astype(np.float32)
            last = gray
            while k < len(seconds) and seconds[k] <= t + 0.5 / rate:
                if template is None:
                    template = _patch(gray, x, y, tw, th)
                    out.append((x / WIDTH, y / H, 1.0))
                else:
                    x, y, score, template = _step(gray, template, x, y, tw, th)
                    out.append((x / WIDTH, y / H, score))
                k += 1
                if progress and k % 10 == 0:
                    progress(k / len(seconds))
            if k >= len(seconds):
                break
    while len(out) < len(seconds):  # past the end: stays put
        out.append(out[-1] if out else (cx, cy, 0.0))
    return out


def _patch(gray, x, y, tw, th):
    H, W = gray.shape
    x0 = int(np.clip(round(x - tw / 2), 0, max(0, W - tw)))
    y0 = int(np.clip(round(y - th / 2), 0, max(0, H - th)))
    return gray[y0:y0 + th, x0:x0 + tw].copy()


def _step(gray, template, x, y, tw, th):
    H, W = gray.shape
    th, tw = template.shape
    # Look in an area twice the region's size around where it was.
    sx0, sy0 = int(max(0, x - tw * 1.5)), int(max(0, y - th * 1.5))
    sx1, sy1 = int(min(W, x + tw * 1.5)), int(min(H, y + th * 1.5))
    area = gray[sy0:sy1, sx0:sx1]
    if area.shape[0] < th or area.shape[1] < tw:
        return x, y, 0.0, template
    res = cv2.matchTemplate(area, template, cv2.TM_CCOEFF_NORMED)
    _, score, _, (mx, my) = cv2.minMaxLoc(res)
    if score < LOST:
        return x, y, float(max(0.0, score)), template
    nx, ny = sx0 + mx + tw / 2, sy0 + my + th / 2
    fresh = _patch(gray, nx, ny, tw, th)
    if fresh.shape == template.shape:
        template = template * (1 - LEARN) + fresh * LEARN
    return nx, ny, float(score), template
