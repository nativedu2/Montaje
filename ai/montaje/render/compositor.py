"""Renders one sequence frame. Used by both preview and export so that they always match."""
from __future__ import annotations

import math

import cv2
import numpy as np

from ..core.model import Clip, MediaItem, Project, Sequence, Track, Transition
from . import fx_video
from .fx_video import Ctx
from .media import MediaPool

MAX_NEST = 8


def blend(dst: np.ndarray, src: np.ndarray, mode: str = "normal", frame: int = 0) -> np.ndarray:
    """Composites premultiplied ``src`` over premultiplied ``dst``."""
    sa = src[..., 3:4]
    if mode == "normal":
        return src + dst * (1 - sa)
    if mode == "dissolve":
        rng = np.random.default_rng(1234)
        noise = rng.random(sa.shape, dtype=np.float32)
        s = np.where(noise < sa, src / np.clip(sa, 1e-5, 1), 0)
        s[..., 3:4] = (noise < sa)
        return s + dst * (1 - s[..., 3:4])
    da = dst[..., 3:4]
    cs = src[..., :3] / np.clip(sa, 1e-5, 1)
    cb = dst[..., :3] / np.clip(da, 1e-5, 1)
    if mode == "darken":
        f = np.minimum(cb, cs)
    elif mode == "multiply":
        f = cb * cs
    elif mode == "burn":
        f = 1 - np.clip((1 - cb) / np.clip(cs, 1e-5, None), 0, 1)
    elif mode == "lighten":
        f = np.maximum(cb, cs)
    elif mode == "screen":
        f = 1 - (1 - cb) * (1 - cs)
    elif mode == "dodge":
        f = np.clip(cb / np.clip(1 - cs, 1e-5, None), 0, 1)
    elif mode == "add":
        f = np.clip(cb + cs, 0, 1)
    elif mode == "overlay":
        f = np.where(cb <= 0.5, 2 * cb * cs, 1 - 2 * (1 - cb) * (1 - cs))
    elif mode == "hardlight":
        f = np.where(cs <= 0.5, 2 * cb * cs, 1 - 2 * (1 - cb) * (1 - cs))
    elif mode == "softlight":
        f = (1 - 2 * cs) * cb * cb + 2 * cs * cb
    elif mode == "difference":
        f = np.abs(cb - cs)
    elif mode == "exclusion":
        f = cb + cs - 2 * cb * cs
    else:
        f = cs
    rgb = src[..., :3] * (1 - da) + dst[..., :3] * (1 - sa) + sa * da * f
    return np.dstack([rgb, sa + da - sa * da])


def offline_frame(w: int, h: int, name: str) -> np.ndarray:
    img = np.zeros((h, w, 3), np.uint8)
    img[...] = (120, 20, 30)
    thick = max(1, w // 800)
    fs = max(0.4, w / 1400)
    cv2.putText(img, "MEDIO SIN CONEXION", (w // 20, h // 2), cv2.FONT_HERSHEY_SIMPLEX, fs * 1.4, (255, 255, 255), thick + 1, cv2.LINE_AA)
    cv2.putText(img, name[:60].encode("ascii", "replace").decode(), (w // 20, h // 2 + int(50 * fs)),
                cv2.FONT_HERSHEY_SIMPLEX, fs, (240, 210, 210), thick, cv2.LINE_AA)
    return img


class Renderer:
    def __init__(self, project: Project, scale: float = 1.0, pool: MediaPool | None = None):
        self.project = project
        self.scale = scale
        self.pool = pool or MediaPool()

    def set_project(self, project: Project):
        self.project = project

    def size(self, seq: Sequence) -> tuple[int, int]:
        w = max(2, int(round(seq.width * self.scale)))
        h = max(2, int(round(seq.height * self.scale)))
        return w, h

    # ---------------------------------------------------------------- public API
    def render(self, seq: Sequence, frame: int) -> np.ndarray:
        """Returns an opaque-over-black uint8 RGB frame."""
        out = self.render_premult(seq, frame)
        rgb = out[..., :3]  # Premultiplied over black is simply the colour channels.
        return (np.clip(rgb, 0, 1) * 255.0 + 0.5).astype(np.uint8)

    def render_premult(self, seq: Sequence, frame: int, depth: int = 0, only_track: int | None = None) -> np.ndarray:
        """only_track: draw just that video track (a multicam clip showing one camera)."""
        w, h = self.size(seq)
        canvas = np.zeros((h, w, 4), np.float32)
        for i, track in enumerate(seq.video_tracks):
            if only_track is not None:
                if i != only_track:
                    continue
            elif track.muted:
                continue
            canvas = self._render_track(seq, track, frame, canvas, depth)
        return canvas

    def multicam_clip(self, seq: Sequence, frame: int):
        """The topmost multicam clip under ``frame`` and its nested sequence, or (None, None)."""
        for track in reversed(seq.video_tracks):
            if track.muted:
                continue
            c = track.clip_at(frame)
            if c is None or c.angle is None:
                continue
            media = self.project.media_by_id(c.media_id)
            nested = self.project.sequence_by_id(media.sequence_id) if media is not None and media.kind == "sequence" else None
            if nested is not None:
                return c, nested
        return None, None

    @staticmethod
    def grid_shape(n: int) -> tuple[int, int]:
        cols = max(1, math.ceil(math.sqrt(n)))
        return cols, max(1, math.ceil(n / cols))

    def render_multicam_grid(self, seq: Sequence, frame: int) -> np.ndarray | None:
        """Every camera of the multicam clip under ``frame`` side by side, the one in use framed in amber."""
        clip, nested = self.multicam_clip(seq, frame)
        if clip is None:
            return None
        n = len(nested.video_tracks)
        cols, rows = self.grid_shape(n)
        w, h = self.size(seq)
        out = np.zeros((h, w, 3), np.uint8)
        nf = int(max(0.0, clip.source_frame(frame - clip.start)) / seq.fps * nested.fps + 1e-3)
        keep = self.scale
        self.scale = keep / cols  # each camera is drawn at its cell's size, not full size then shrunk
        try:
            for i in range(n):
                pm = self.render_premult(nested, nf, 1, i)
                cell = (np.clip(pm[..., :3], 0, 1) * 255 + 0.5).astype(np.uint8)
                x0, y0 = (i % cols) * w // cols, (i // cols) * h // rows
                x1, y1 = ((i % cols) + 1) * w // cols, ((i // cols) + 1) * h // rows
                cw, ch = x1 - x0, y1 - y0
                sh, sw = cell.shape[:2]
                k = min(cw / sw, ch / sh)
                fit = cv2.resize(cell, (max(1, int(sw * k)), max(1, int(sh * k))), interpolation=cv2.INTER_AREA)
                fy, fx = y0 + (ch - fit.shape[0]) // 2, x0 + (cw - fit.shape[1]) // 2
                out[fy:fy + fit.shape[0], fx:fx + fit.shape[1]] = fit
                t = max(2, w // 300)
                colour = (255, 176, 0) if i == clip.angle else (60, 60, 60)
                cv2.rectangle(out, (x0, y0), (x1 - 1, y1 - 1), colour, t)
                cv2.putText(out, str(i + 1), (x0 + 3 * t, y0 + 12 * t), cv2.FONT_HERSHEY_SIMPLEX, 0.2 * t + 0.2,
                            colour, max(1, t // 2), cv2.LINE_AA)
        finally:
            self.scale = keep
        return out

    def source_preview(self, media: MediaItem, seconds: float, seq: Sequence | None = None) -> np.ndarray | None:
        """Source monitor frame: raw media without any sequence effects."""
        if media.kind == "image":
            img = self.pool.image(media.path, self.scale)
        elif media.kind == "sequence":
            nested = self.project.sequence_by_id(media.sequence_id)
            if nested is None:
                return None
            return self.render(nested, int(seconds * nested.fps))
        elif media.has_video:
            r = self.pool.video_reader(media.path)
            if r is None:
                return None
            try:
                img = r.frame_at(seconds, self.scale)
            except Exception:
                return None
        else:
            return None
        if img is None:
            return None
        return img[..., :3] if img.shape[2] == 4 else img

    # ---------------------------------------------------------------- tracks
    def _render_track(self, seq: Sequence, track: Track, frame: int, canvas, depth: int):
        for tr in track.transitions:
            rng = track.transition_range(tr)
            if rng and rng[0] <= frame < rng[1]:
                return self._render_transition(seq, track, tr, rng, frame, canvas, depth)
        clip = track.clip_at(frame)
        if clip is None or not clip.enabled:
            return canvas
        layer = self._clip_layer(seq, clip, frame, depth)
        return blend(canvas, layer, clip.fixed("opacity").params["blend"].value, frame)

    def _render_transition(self, seq, track, tr: Transition, rng, frame, canvas, depth):
        w, h = self.size(seq)
        empty = None
        a = track.clip_by_id(tr.clip_a) if tr.clip_a else None
        b = track.clip_by_id(tr.clip_b) if tr.clip_b else None
        if a is not None and a.enabled:
            la = self._clip_layer(seq, a, frame, depth)
        else:
            la = np.zeros((h, w, 4), np.float32)
        if b is not None and b.enabled:
            lb = self._clip_layer(seq, b, frame, depth)
        else:
            lb = np.zeros((h, w, 4), np.float32)
        p = (frame - rng[0] + 1) / (rng[1] - rng[0] + 1)
        layer = fx_video.transition(tr.type, la, lb, p, tr.direction)
        host = b or a
        return blend(canvas, layer, host.fixed("opacity").params["blend"].value, frame)

    # ---------------------------------------------------------------- clips
    def _source(self, seq: Sequence, clip: Clip, rel: float, depth: int) -> np.ndarray:
        """Straight-alpha float RGBA at preview scale."""
        cw, ch = self.size(seq)
        if clip.generator is not None:
            ctx = Ctx(self.scale, rel, seq.fps)
            return fx_video.generate(clip.generator, cw, ch, ctx)
        media = self.project.media_by_id(clip.media_id)
        if media is None:
            return self._to_float(offline_frame(cw, ch, clip.name))
        seconds = max(0.0, clip.source_frame(rel)) / seq.fps
        if media.kind == "sequence":
            nested = self.project.sequence_by_id(media.sequence_id)
            if nested is None or depth >= MAX_NEST:
                return self._to_float(offline_frame(cw, ch, clip.name))
            pm = self.render_premult(nested, int(seconds * nested.fps + 1e-3), depth + 1, clip.angle)
            a = pm[..., 3:4]
            return np.dstack([pm[..., :3] / np.clip(a, 1e-5, 1), a])
        if media.kind == "image":
            img = self.pool.image(media.path, self.scale)
        else:
            reader = self.pool.video_reader(media.path)
            img = None
            if reader is not None:
                try:
                    img = reader.frame_at(seconds, self.scale)
                except Exception:
                    img = None
        if img is None:
            return self._to_float(offline_frame(cw, ch, clip.name))
        return self._to_float(img)

    @staticmethod
    def _to_float(img: np.ndarray) -> np.ndarray:
        h, w = img.shape[:2]
        if img.shape[2] == 4:
            return img.astype(np.float32) / 255.0
        out = np.empty((h, w, 4), np.float32)
        out[..., :3] = img.astype(np.float32) / 255.0
        out[..., 3] = 1.0
        return out

    def _clip_layer(self, seq: Sequence, clip: Clip, frame: int, depth: int) -> np.ndarray:
        """Source -> effects -> motion -> opacity, returned premultiplied on the canvas."""
        rel = frame - clip.start
        img = self._source(seq, clip, rel, depth)
        media = self.project.media_by_id(clip.media_id) if clip.media_id else None
        if media is not None and media.kind == "video":
            ctx = Ctx(self.scale, rel, seq.fps, media.path, max(0.0, clip.source_frame(rel)) / seq.fps)
        else:
            ctx = Ctx(self.scale, rel, seq.fps)
        for e in clip.effects:
            if e.enabled and e.definition.kind == "video" and not e.definition.fixed:
                img = fx_video.apply_effect(img, e, ctx)
        img = np.clip(img, 0, None)
        a = img[..., 3:4]
        pm = np.dstack([img[..., :3] * a, a])
        pm = self._motion(pm, clip, rel, seq)
        opacity_fx = clip.fixed("opacity")
        if opacity_fx.enabled:
            op = float(opacity_fx.params["opacity"].at(rel)) / 100.0
            if op < 0.9999:
                pm = pm * op
        return pm

    def _motion(self, pm: np.ndarray, clip: Clip, rel: float, seq: Sequence) -> np.ndarray:
        cw, ch = self.size(seq)
        sh, sw = pm.shape[:2]
        mo = clip.fixed("motion")
        if mo.enabled:
            at = lambda n: float(mo.params[n].at(rel))
            px, py, sc, scw, rot = at("pos_x"), at("pos_y"), at("scale"), at("scale_w"), at("rotation")
            ax, ay = at("anchor_x"), at("anchor_y")
        else:
            px = py = rot = ax = ay = 0.0
            sc = scw = 100.0
        sx = sc * scw / 10000.0
        sy = sc / 100.0
        s = self.scale
        if (sw, sh) == (cw, ch) and rot == 0 and abs(sx - 1) < 1e-6 and abs(sy - 1) < 1e-6 and not (px or py or ax or ay):
            return pm
        if sx <= 0 or sy <= 0:
            return np.zeros((ch, cw, 4), np.float32)
        # Shrink first with area sampling when downscaling a lot, to prevent aliasing.
        pre = min(sx, sy)
        if pre < 0.5:
            nw, nh = max(1, int(round(sw * sx))), max(1, int(round(sh * sy)))
            ratio_x, ratio_y = nw / sw, nh / sh
            pm = cv2.resize(pm, (nw, nh), interpolation=cv2.INTER_AREA)
            sx, sy = sx / ratio_x, sy / ratio_y
            ax, ay = ax * ratio_x, ay * ratio_y
            sh, sw = nh, nw
        th = math.radians(rot)
        c, n = math.cos(th), math.sin(th)
        ox, oy = cw / 2.0 + px * s, ch / 2.0 + py * s
        ix, iy = sw / 2.0 + ax * s, sh / 2.0 + ay * s
        m = np.float32([
            [c * sx, -n * sy, ox - (c * sx * ix - n * sy * iy)],
            [n * sx, c * sy, oy - (n * sx * ix + c * sy * iy)],
        ])
        interp = cv2.INTER_LINEAR if max(sx, sy) < 1.0001 else cv2.INTER_CUBIC
        out = cv2.warpAffine(pm, m, (cw, ch), flags=interp, borderMode=cv2.BORDER_CONSTANT, borderValue=0)
        if interp == cv2.INTER_CUBIC:
            out = np.clip(out, 0, None)
        return out
