"""Project data model: plain objects with a JSON round trip and no media/GUI imports."""
from __future__ import annotations

import json
import math
import uuid
from bisect import bisect_right
from pathlib import Path
from typing import Iterable, Optional

from .schema import EFFECTS, VIDEO_TRANSITIONS

FORMAT_VERSION = 1
UNLIMITED = 10 ** 9


def new_id() -> str:
    return uuid.uuid4().hex[:12]


def smoothstep(t: float) -> float:
    return t * t * (3 - 2 * t)


class Param:
    """A value with optional keyframes. Key frames are relative to the clip start."""
    __slots__ = ("value", "keys")

    def __init__(self, value=0.0, keys=None):
        self.value = value
        self.keys: list[list] = keys or []  # [frame, value, interp]

    @property
    def animated(self) -> bool:
        return bool(self.keys)

    def at(self, frame: float):
        keys = self.keys
        if not keys:
            return self.value
        if frame <= keys[0][0]:
            return keys[0][1]
        if frame >= keys[-1][0]:
            return keys[-1][1]
        i = bisect_right([k[0] for k in keys], frame) - 1
        a, b = keys[i], keys[i + 1]
        mode = a[2] if len(a) > 2 else "linear"
        if mode == "hold":
            return a[1]
        t = (frame - a[0]) / max(1e-9, b[0] - a[0])
        if mode == "ease":
            t = smoothstep(t)
        return a[1] + (b[1] - a[1]) * t

    def set_key(self, frame: int, value: float, interp: str | None = None):
        frame = int(frame)
        for k in self.keys:
            if k[0] == frame:
                k[1] = value
                if interp:
                    k[2] = interp
                return
        self.keys.append([frame, value, interp or "linear"])
        self.keys.sort(key=lambda k: k[0])

    def remove_key(self, frame: int):
        self.keys = [k for k in self.keys if k[0] != frame]

    def set(self, frame: int, value):
        """Sets the value honouring animation: adds a key when the param is animated."""
        if self.keys:
            self.set_key(frame, value)
        else:
            self.value = value

    def shifted(self, delta: int):
        for k in self.keys:
            k[0] += delta

    def to_dict(self):
        return {"v": self.value, "k": self.keys} if self.keys else {"v": self.value}

    @staticmethod
    def from_dict(d):
        return Param(d.get("v"), [list(k) for k in d.get("k", [])])


class Effect:
    def __init__(self, type: str, id: str | None = None, enabled: bool = True, params=None):
        self.id = id or new_id()
        self.type = type
        self.enabled = enabled
        self.params: dict[str, Param] = params if params is not None else {}
        for pd in self.definition.params:
            self.params.setdefault(pd.name, Param(pd.default))

    @property
    def definition(self):
        return EFFECTS[self.type]

    def val(self, name, frame=0.0):
        return self.params[name].at(frame)

    def to_dict(self):
        return {"id": self.id, "type": self.type, "enabled": self.enabled,
                "params": {k: v.to_dict() for k, v in self.params.items()}}

    @staticmethod
    def from_dict(d):
        return Effect(d["type"], d["id"], d.get("enabled", True),
                      {k: Param.from_dict(v) for k, v in d.get("params", {}).items()})


class Clip:
    def __init__(self, kind="video", media_id=None, start=0, duration=1, source_in=0, name="",
                 id=None, speed=1.0, reverse=False, enabled=True, link_id=None, label=None,
                 effects=None, generator=None, markers=None, angle=None, remap=None):
        self.id = id or new_id()
        self.kind = kind
        self.media_id = media_id
        self.start = int(start)
        self.duration = int(duration)
        self.source_in = int(source_in)  # sequence frames at 100 % speed
        self.name = name
        self.speed = float(speed)
        self.reverse = bool(reverse)
        self.enabled = bool(enabled)
        self.link_id = link_id
        self.label = label
        self.generator: Optional[Effect] = generator
        self.markers: list[dict] = markers or []
        # Multicam: which camera (video track of the nested multicam sequence) this clip shows. None = all, composited.
        self.angle = angle if angle is None else int(angle)
        # Speed ramp: [[clip frame, speed %], ...], linear between points and held before the first and after the last.
        # It multiplies ``speed``. Empty = constant speed.
        self.remap: list[list[float]] = sorted(([float(f), float(v)] for f, v, *_ in (remap or [])), key=lambda k: k[0])
        if effects is None:
            effects = ([Effect("motion"), Effect("opacity")] if kind == "video"
                       else [Effect("volume"), Effect("pan")])
        self.effects: list[Effect] = effects

    @property
    def end(self) -> int:
        return self.start + self.duration

    def fixed(self, type_: str) -> Effect:
        for e in self.effects:
            if e.type == type_:
                return e
        raise KeyError(type_)

    def find_effect(self, effect_id: str) -> Optional[Effect]:
        for e in self.effects:
            if e.id == effect_id:
                return e
        if self.generator is not None and self.generator.id == effect_id:
            return self.generator
        return None

    def all_effects(self) -> list[Effect]:
        return ([self.generator] if self.generator else []) + self.effects

    def ramp_distance(self, rel):
        """Source frames travelled from the clip start to ``rel`` (a number or a numpy array), at 100 % = 1 per frame.
        Without a ramp that is just ``rel``; with one, the area under the speed curve."""
        keys = self.remap
        if not keys:
            return rel
        import numpy as np
        t = np.array([k[0] for k in keys], np.float64)
        v = np.array([k[1] for k in keys], np.float64) / 100.0
        # Antiderivative at each point, starting from 0 at the first point.
        c = np.concatenate([[0.0], np.cumsum((v[:-1] + v[1:]) / 2 * np.diff(t))])

        def F(x):
            x = np.asarray(x, np.float64)
            i = np.clip(np.searchsorted(t, x, side="right") - 1, 0, len(t) - 1)
            dx = x - t[i]
            slope = np.zeros_like(v)
            if len(t) > 1:
                slope[:-1] = np.diff(v) / np.maximum(np.diff(t), 1e-9)
            inside = (x >= t[0]) & (i < len(t) - 1)
            out = c[i] + v[i] * dx + np.where(inside, 0.5 * slope[i] * dx * dx, 0.0)
            return np.where(x < t[0], v[0] * (x - t[0]), out)
        result = F(rel) - F(0.0)
        return float(result) if np.ndim(result) == 0 else result

    def source_frame(self, rel: float) -> float:
        """Maps a clip relative frame to a source position in sequence-frame units (rel may be a numpy array)."""
        if self.reverse:
            return self.source_in + (self.ramp_distance(self.duration - 1) - self.ramp_distance(rel)) * self.speed
        return self.source_in + self.ramp_distance(rel) * self.speed

    def speed_at(self, rel: float) -> float:
        """Playback speed at a clip frame (1.0 = normal)."""
        if not self.remap:
            return self.speed
        import numpy as np
        return self.speed * float(np.interp(rel, [k[0] for k in self.remap], [k[1] for k in self.remap])) / 100.0

    def source_length_used(self) -> int:
        return int(math.ceil(self.ramp_distance(self.duration) * self.speed))

    def cut_ramp(self, rel: float) -> list[list[float]]:
        """The ramp of what is left after removing the first ``rel`` frames (for trims and cuts)."""
        if not self.remap:
            return []
        import numpy as np
        here = float(np.interp(rel, [k[0] for k in self.remap], [k[1] for k in self.remap]))
        later = [[k[0] - rel, k[1]] for k in self.remap if k[0] > rel]
        return [[0.0, here]] + later

    def to_dict(self):
        d = {k: getattr(self, k) for k in ("id", "kind", "media_id", "start", "duration", "source_in",
                                           "name", "speed", "reverse", "enabled", "link_id", "label", "markers", "angle")}
        d["remap"] = [list(k) for k in self.remap]
        d["effects"] = [e.to_dict() for e in self.effects]
        d["generator"] = self.generator.to_dict() if self.generator else None
        return d

    @staticmethod
    def from_dict(d):
        d = dict(d)
        d["effects"] = [Effect.from_dict(e) for e in d.get("effects", [])]
        d["generator"] = Effect.from_dict(d["generator"]) if d.get("generator") else None
        return Clip(**d)


class Transition:
    def __init__(self, type="cross_dissolve", clip_a=None, clip_b=None, duration=25, align="center",
                 direction="left", id=None):
        self.id = id or new_id()
        self.type = type
        self.clip_a = clip_a
        self.clip_b = clip_b
        self.duration = int(duration)
        self.align = align  # center | start (starts at the cut) | end (ends at the cut)
        self.direction = direction

    def to_dict(self):
        return dict(self.__dict__)

    @staticmethod
    def from_dict(d):
        return Transition(**d)


class Track:
    def __init__(self, kind="video", name="", id=None, clips=None, transitions=None, muted=False,
                 solo=False, locked=False, sync=True, volume=None, pan=None, effects=None, surround=None):
        self.id = id or new_id()
        self.kind = kind
        self.name = name
        self.clips: list[Clip] = clips or []
        self.transitions: list[Transition] = transitions or []
        self.muted = muted
        self.solo = solo
        self.locked = locked
        self.sync = sync
        self.volume = volume if volume is not None else Param(0.0)
        self.pan = pan if pan is not None else Param(0.0)
        self.effects: list[Effect] = effects or []
        # 5.1 placement (render/surround.py): only used by sequences whose audio is 5.1.
        self.surround: dict = dict(surround) if surround else {}

    def sort(self):
        self.clips.sort(key=lambda c: c.start)

    def clip_at(self, frame: int) -> Optional[Clip]:
        for c in self.clips:
            if c.start <= frame < c.end:
                return c
        return None

    def clip_by_id(self, cid) -> Optional[Clip]:
        for c in self.clips:
            if c.id == cid:
                return c
        return None

    def transition_range(self, tr: Transition) -> Optional[tuple[int, int]]:
        a = self.clip_by_id(tr.clip_a) if tr.clip_a else None
        b = self.clip_by_id(tr.clip_b) if tr.clip_b else None
        if a is None and b is None:
            return None
        if a is not None and b is not None:
            cut = a.end
            if tr.align == "start":
                s = cut
            elif tr.align == "end":
                s = cut - tr.duration
            else:
                s = cut - tr.duration // 2
        elif a is not None:
            s = a.end - tr.duration
        else:
            s = b.start
        return s, s + tr.duration

    def to_dict(self):
        return {"id": self.id, "kind": self.kind, "name": self.name, "muted": self.muted,
                "solo": self.solo, "locked": self.locked, "sync": self.sync,
                "volume": self.volume.to_dict(), "pan": self.pan.to_dict(),
                "effects": [e.to_dict() for e in self.effects], "surround": dict(self.surround),
                "clips": [c.to_dict() for c in self.clips],
                "transitions": [t.to_dict() for t in self.transitions]}

    @staticmethod
    def from_dict(d):
        return Track(d["kind"], d["name"], d["id"],
                     [Clip.from_dict(c) for c in d.get("clips", [])],
                     [Transition.from_dict(t) for t in d.get("transitions", [])],
                     d.get("muted", False), d.get("solo", False), d.get("locked", False),
                     d.get("sync", True), Param.from_dict(d.get("volume", {"v": 0.0})),
                     Param.from_dict(d.get("pan", {"v": 0.0})),
                     [Effect.from_dict(e) for e in d.get("effects", [])], d.get("surround"))


# show: draw in the program monitor; size: % of the frame height; position: % from the top.
CAPTION_STYLE = {"show": True, "size": 4.5, "position": 88.0, "color": "#ffffff", "background": True,
                 "font": "Arial", "bold": True}


class Sequence:
    def __init__(self, name="Secuencia 1", width=1920, height=1080, fps_num=25, fps_den=1,
                 sample_rate=48000, id=None, video_tracks=None, audio_tracks=None, markers=None,
                 in_point=None, out_point=None, playhead=0, master_db=None, master_effects=None,
                 start_tc=0, video_target=0, audio_target=0, captions=None, caption_style=None,
                 transcript=None, audio_layout="stereo"):
        self.id = id or new_id()
        self.audio_layout = audio_layout if audio_layout in ("stereo", "5.1") else "stereo"
        self.name = name
        self.width = int(width)
        self.height = int(height)
        self.fps_num = int(fps_num)
        self.fps_den = int(fps_den)
        self.sample_rate = int(sample_rate)
        self.video_tracks: list[Track] = video_tracks if video_tracks is not None else [
            Track("video", f"V{i}") for i in (1, 2, 3)]
        self.audio_tracks: list[Track] = audio_tracks if audio_tracks is not None else [
            Track("audio", f"A{i}") for i in (1, 2, 3)]
        self.markers: list[dict] = markers or []
        self.in_point = in_point
        self.out_point = out_point
        self.playhead = playhead
        self.master_db = master_db if master_db is not None else Param(0.0)
        self.master_effects: list[Effect] = master_effects or []
        self.start_tc = start_tc
        self.video_target = video_target
        self.audio_target = audio_target
        # Subtitles: [{"id", "start", "end", "text"}] in sequence frames, kept sorted by start.
        self.captions: list[dict] = [dict(c) for c in (captions or [])]
        self.caption_style: dict = {**CAPTION_STYLE, **(caption_style or {})}
        # Transcribed words [{"text", "start", "end"}] in sequence frames, for editing by text. They move with the edit.
        self.transcript: list[dict] = [dict(w) for w in (transcript or [])]

    @property
    def fps(self) -> float:
        return self.fps_num / self.fps_den

    @property
    def tracks(self) -> list[Track]:
        return self.video_tracks + self.audio_tracks

    @property
    def duration(self) -> int:
        return max((c.end for t in self.tracks for c in t.clips), default=0)

    def all_clips(self) -> Iterable[Clip]:
        for t in self.tracks:
            yield from t.clips

    def find(self, clip_id) -> tuple[Optional[Track], Optional[Clip]]:
        for t in self.tracks:
            c = t.clip_by_id(clip_id)
            if c is not None:
                return t, c
        return None, None

    def track_of(self, clip_id) -> Optional[Track]:
        return self.find(clip_id)[0]

    def track_by_id(self, track_id) -> Optional[Track]:
        for t in self.tracks:
            if t.id == track_id:
                return t
        return None

    def linked(self, clip: Clip) -> list[Clip]:
        if not clip.link_id:
            return [clip]
        return [c for c in self.all_clips() if c.link_id == clip.link_id]

    def normalize(self):
        """Restores invariants after any edit: sorted clips and valid transitions."""
        for t in self.tracks:
            t.sort()
            keep = []
            for tr in t.transitions:
                a = t.clip_by_id(tr.clip_a) if tr.clip_a else None
                b = t.clip_by_id(tr.clip_b) if tr.clip_b else None
                if tr.clip_a and a is None:
                    continue
                if tr.clip_b and b is None:
                    continue
                if a is None and b is None:
                    continue
                if a is not None and b is not None and a.end != b.start:
                    continue
                keep.append(tr)
            t.transitions = keep
        self.captions = sorted((c for c in self.captions if c.get("end", 0) > c.get("start", 0)),
                               key=lambda c: (c["start"], c["end"]))
        self.transcript = sorted((w for w in self.transcript if w.get("end", 0) >= w.get("start", 0)),
                                 key=lambda w: (w["start"], w["end"]))
        for i, t in enumerate(self.video_tracks, 1):
            t.name = t.name or f"V{i}"
        for i, t in enumerate(self.audio_tracks, 1):
            t.name = t.name or f"A{i}"

    def to_dict(self):
        return {"id": self.id, "name": self.name, "width": self.width, "height": self.height,
                "fps_num": self.fps_num, "fps_den": self.fps_den, "sample_rate": self.sample_rate,
                "video_tracks": [t.to_dict() for t in self.video_tracks],
                "audio_tracks": [t.to_dict() for t in self.audio_tracks],
                "markers": self.markers, "in_point": self.in_point, "out_point": self.out_point,
                "playhead": self.playhead, "master_db": self.master_db.to_dict(),
                "master_effects": [e.to_dict() for e in self.master_effects],
                "start_tc": self.start_tc, "video_target": self.video_target,
                "audio_target": self.audio_target,
                "captions": [dict(c) for c in self.captions], "caption_style": dict(self.caption_style),
                "transcript": [dict(w) for w in self.transcript], "audio_layout": self.audio_layout}

    @staticmethod
    def from_dict(d):
        d = dict(d)
        d["video_tracks"] = [Track.from_dict(t) for t in d.get("video_tracks", [])]
        d["audio_tracks"] = [Track.from_dict(t) for t in d.get("audio_tracks", [])]
        d["master_db"] = Param.from_dict(d.get("master_db", {"v": 0.0}))
        d["master_effects"] = [Effect.from_dict(e) for e in d.get("master_effects", [])]
        return Sequence(**d)


class MediaItem:
    def __init__(self, kind="video", path="", name="", id=None, width=0, height=0, fps=0.0,
                 duration=0.0, has_video=False, has_audio=False, channels=0, sample_rate=0,
                 sequence_id=None, bin="", in_point=None, out_point=None, codec="", label=None, ai_generated=False):
        self.id = id or new_id()
        self.kind = kind  # video|audio|image|sequence
        self.path = path
        self.name = name or (Path(path).name if path else "")
        self.width = width
        self.height = height
        self.fps = fps
        self.duration = duration  # seconds; images have 0
        self.has_video = has_video
        self.has_audio = has_audio
        self.channels = channels
        self.sample_rate = sample_rate
        self.sequence_id = sequence_id
        self.bin = bin
        self.in_point = in_point
        self.out_point = out_point
        self.codec = codec
        self.label = label
        self.ai_generated = ai_generated

    def to_dict(self):
        return dict(self.__dict__)

    @staticmethod
    def from_dict(d):
        return MediaItem(**d)


class Project:
    def __init__(self, name="Sin título", id=None, media=None, sequences=None, active_sequence=None,
                 bins=None, default_video_transition="cross_dissolve",
                 default_audio_transition="constant_power", default_transition_frames=25,
                 default_still_seconds=5.0, ai_script=None):
        self.id = id or new_id()
        self.name = name
        self.media: list[MediaItem] = media or []
        self.sequences: list[Sequence] = sequences or []
        self.active_sequence = active_sequence
        self.bins: list[str] = bins or []
        self.default_video_transition = default_video_transition
        self.default_audio_transition = default_audio_transition
        self.default_transition_frames = default_transition_frames
        self.default_still_seconds = default_still_seconds
        self.ai_script = ai_script

    @property
    def sequence(self) -> Optional[Sequence]:
        for s in self.sequences:
            if s.id == self.active_sequence:
                return s
        return self.sequences[0] if self.sequences else None

    def media_by_id(self, mid) -> Optional[MediaItem]:
        for m in self.media:
            if m.id == mid:
                return m
        return None

    def sequence_by_id(self, sid) -> Optional[Sequence]:
        for s in self.sequences:
            if s.id == sid:
                return s
        return None

    def add_sequence(self, seq: Sequence) -> Sequence:
        self.sequences.append(seq)
        self.media.append(MediaItem("sequence", name=seq.name, sequence_id=seq.id,
                                    width=seq.width, height=seq.height, fps=seq.fps,
                                    has_video=True, has_audio=True))
        if self.active_sequence is None:
            self.active_sequence = seq.id
        return seq

    def to_dict(self):
        return {"format": "montaje-project", "version": FORMAT_VERSION, "id": self.id, "name": self.name,
                "media": [m.to_dict() for m in self.media],
                "sequences": [s.to_dict() for s in self.sequences],
                "active_sequence": self.active_sequence, "bins": self.bins,
                "default_video_transition": self.default_video_transition,
                "default_audio_transition": self.default_audio_transition,
                "default_transition_frames": self.default_transition_frames,
                "default_still_seconds": self.default_still_seconds,
                "ai_script": self.ai_script}

    @staticmethod
    def from_dict(d):
        d = dict(d)
        if d.pop("format", "montaje-project") != "montaje-project":
            raise ValueError("No es un proyecto de Montaje")
        if d.pop("version", 1) > FORMAT_VERSION:
            raise ValueError("El proyecto se creó con una versión más reciente")
        d["media"] = [MediaItem.from_dict(m) for m in d.get("media", [])]
        d["sequences"] = [Sequence.from_dict(s) for s in d.get("sequences", [])]
        return Project(**d)

    def save(self, path):
        tmp = Path(str(path) + ".tmp")
        tmp.write_text(json.dumps(self.to_dict(), ensure_ascii=False, indent=1), encoding="utf-8")
        tmp.replace(path)

    @staticmethod
    def load(path) -> "Project":
        return Project.from_dict(json.loads(Path(path).read_text(encoding="utf-8")))

    def clone(self) -> "Project":
        return Project.from_dict(json.loads(json.dumps(self.to_dict())))
