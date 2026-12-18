"""Non-linear editing operations. Pure functions over the model, with no GUI or media imports.

Every function leaves the sequence normalised and returns something useful for the caller.
Locked tracks are never modified. Ripple-type edits move sync-locked tracks along.
"""
from __future__ import annotations

import json
import math
from typing import Iterable, Optional

from .model import (UNLIMITED, Clip, Effect, MediaItem, Param, Project, Sequence, Track, Transition,
                    new_id)
from .schema import AUDIO_TRANSITIONS, VIDEO_TRANSITIONS


class EditError(Exception):
    """An edit that cannot be done; the message is shown to the user."""


# ------------------------------------------------------------------ helpers
def media_length_frames(project: Project, seq: Sequence, media: Optional[MediaItem]) -> int:
    """Length of the media in frames of ``seq``; UNLIMITED for stills and generators."""
    if media is None or media.kind == "image":
        return UNLIMITED
    if media.kind == "sequence":
        nested = project.sequence_by_id(media.sequence_id)
        if nested is None:
            return 0
        return int(math.ceil(nested.duration / nested.fps * seq.fps))
    return int(math.floor(media.duration * seq.fps + 1e-6))


def source_room(project: Project, seq: Sequence, clip: Clip) -> tuple[int, int]:
    """Frames the clip can be extended (at its head, at its tail) with available source media."""
    length = media_length_frames(project, seq, project.media_by_id(clip.media_id))
    if length >= UNLIMITED:
        return UNLIMITED, UNLIMITED
    before = clip.source_in
    after = length - clip.source_in - clip.duration * clip.speed
    before_f = max(0, int(math.floor(before / clip.speed + 1e-6)))
    after_f = max(0, int(math.floor(after / clip.speed + 1e-6)))
    return (after_f, before_f) if clip.reverse else (before_f, after_f)


def _shift_keys(clip: Clip, delta: int):
    for e in clip.all_effects():
        for p in e.params.values():
            p.shifted(delta)


def _trim_head(clip: Clip, d: int):
    """d > 0 removes frames from the head; d < 0 extends it. The source stays in sync."""
    if clip.remap and not clip.reverse:
        # With a speed ramp the source moves by the area under the curve, and the curve moves with the head.
        if d >= 0:
            clip.source_in = int(round(clip.source_frame(d)))
            clip.remap = clip.cut_ramp(d)
        else:
            clip.source_in = int(round(clip.source_in + d * clip.speed_at(0)))
            clip.remap = [[k[0] - d, k[1]] for k in clip.remap]
        clip.start += d
        clip.duration -= d
        _shift_keys(clip, -d)
        return
    clip.start += d
    clip.duration -= d
    if not clip.reverse:
        clip.source_in += int(round(d * clip.speed))
    _shift_keys(clip, -d)


def _trim_tail(clip: Clip, d: int):
    """d > 0 removes frames from the tail; d < 0 extends it."""
    clip.duration -= d
    if clip.reverse:
        clip.source_in += int(round(d * clip.speed))


def _copy_clip(clip: Clip) -> Clip:
    c = Clip.from_dict(json.loads(json.dumps(clip.to_dict())))
    c.id = new_id()
    for e in c.all_effects():
        e.id = new_id()
    return c


def _gap_before(track: Track, clip: Clip) -> int:
    prev = [c for c in track.clips if c.end <= clip.start and c is not clip]
    return clip.start - (max(c.end for c in prev) if prev else 0)


def _gap_after(track: Track, clip: Clip) -> int:
    nxt = [c for c in track.clips if c.start >= clip.end and c is not clip]
    return (min(c.start for c in nxt) - clip.end) if nxt else UNLIMITED


def _unlocked(seq: Sequence, tracks: Iterable[Track] | None = None) -> list[Track]:
    return [t for t in (tracks if tracks is not None else seq.tracks) if not t.locked]


def _ripple_tracks(seq: Sequence, also: Iterable[Track] = ()) -> list[Track]:
    also = list(also)
    return [t for t in seq.tracks if not t.locked and (t.sync or t in also)]


def fit_scale(media_w: int, media_h: int, seq: Sequence) -> float:
    if not media_w or not media_h:
        return 100.0
    return min(seq.width / media_w, seq.height / media_h) * 100.0


# ------------------------------------------------------------------ cutting
def razor(seq: Sequence, clip_id: str, frame: int) -> Optional[Clip]:
    track, clip = seq.find(clip_id)
    if clip is None or track.locked or not (clip.start < frame < clip.end):
        return None
    rel = frame - clip.start
    right = _copy_clip(clip)
    # Bake the value at the cut so animation continues seamlessly across the edit.
    for le, re in zip(clip.all_effects(), right.all_effects()):
        for name, lp in le.params.items():
            if lp.keys:
                v = lp.at(rel)
                rp = re.params[name]
                rp.keys = [list(k) for k in lp.keys if k[0] >= rel]
                rp.shifted(-rel)
                if not rp.keys or rp.keys[0][0] != 0:
                    rp.set_key(0, v)
                lp.keys = [k for k in lp.keys if k[0] <= rel]
                if not lp.keys or lp.keys[-1][0] != rel:
                    lp.set_key(rel, v)
    left_dur, right_dur = rel, clip.duration - rel
    if clip.remap and not clip.reverse:
        right.source_in = int(round(clip.source_frame(rel)))
        right.remap = clip.cut_ramp(rel)
    elif clip.reverse:
        clip.source_in += int(round(right_dur * clip.speed))
    else:
        right.source_in += int(round(rel * clip.speed))
    clip.duration = left_dur
    right.start = frame
    right.duration = right_dur
    track.clips.append(right)
    # A transition that was on the old tail now belongs to the new right piece.
    for tr in track.transitions:
        if tr.clip_a == clip.id:
            tr.clip_a = right.id
    seq.normalize()
    return right


def razor_linked(seq: Sequence, clip_id: str, frame: int) -> list[Clip]:
    _, clip = seq.find(clip_id)
    if clip is None:
        return []
    made, link_map = [], {}
    for c in list(seq.linked(clip)):
        right = razor(seq, c.id, frame)
        if right:
            made.append(right)
            if c.link_id:
                right.link_id = link_map.setdefault(c.link_id, new_id())
    return made


def add_edit(seq: Sequence, frame: int, tracks: Iterable[Track] | None = None) -> int:
    n = 0
    for t in _unlocked(seq, tracks):
        c = t.clip_at(frame)
        if c and c.start < frame:
            razor(seq, c.id, frame)
            n += 1
    return n


def clear_range(seq: Sequence, track: Track, a: int, b: int, exclude: set | None = None):
    """Overwrite semantics: anything inside [a, b) on the track disappears."""
    if track.locked or b <= a:
        return
    exclude = exclude or set()
    for c in list(track.clips):
        if c.id in exclude or c.end <= a or c.start >= b:
            continue
        if c.start >= a and c.end <= b:
            track.clips.remove(c)
        elif c.start < a and c.end > b:
            right = razor(seq, c.id, b)
            _trim_tail(c, c.end - a)
        elif c.start < a:
            _trim_tail(c, c.end - a)
        else:
            _trim_head(c, b - c.start)
    seq.normalize()


def insert_space(seq: Sequence, at: int, duration: int, tracks: Iterable[Track] | None = None):
    tracks = _ripple_tracks(seq) if tracks is None else _unlocked(seq, tracks)
    for t in tracks:
        c = t.clip_at(at)
        if c and c.start < at:
            razor(seq, c.id, at)
        for c in t.clips:
            if c.start >= at:
                c.start += duration
    for m in seq.markers:
        if m["frame"] >= at:
            m["frame"] += duration
    seq.normalize()


# ------------------------------------------------------------------ placing media
def make_clips_for_media(project: Project, seq: Sequence, media: MediaItem, at: int, src_in: int = 0,
                         duration: int | None = None) -> tuple[Optional[Clip], Optional[Clip]]:
    length = media_length_frames(project, seq, media)
    if duration is None:
        if length >= UNLIMITED:
            duration = int(round(project.default_still_seconds * seq.fps))
        else:
            duration = max(1, length - src_in)
    link = new_id()
    v = a = None
    if media.has_video or media.kind == "image":
        v = Clip("video", media.id, at, duration, src_in, media.name, link_id=link)
        s = fit_scale(media.width, media.height, seq)
        if abs(s - 100.0) > 0.001:
            v.fixed("motion").params["scale"].value = round(s, 3)
    if media.has_audio:
        a = Clip("audio", media.id, at, duration, src_in, media.name, link_id=link)
    if not (v and a):
        (v or a).link_id = None
    return v, a


def place_media(project: Project, seq: Sequence, media: MediaItem, at: int, mode: str = "overwrite",
                v_index: int | None = None, a_index: int | None = None, src_in: int | None = None,
                src_out: int | None = None) -> list[Clip]:
    # A media item's in/out marks are in seconds, because its own rate may differ from the sequence's.
    if src_in is None:
        src_in = int(round((media.in_point or 0) * seq.fps))
    if src_out is None and media.out_point is not None:
        src_out = int(round(media.out_point * seq.fps))
    duration = None if src_out is None else max(1, src_out - src_in)
    v, a = make_clips_for_media(project, seq, media, at, src_in, duration)
    made = []
    v_index = seq.video_target if v_index is None else v_index
    a_index = seq.audio_target if a_index is None else a_index
    if media.kind == "sequence" and media.sequence_id == seq.id:
        raise EditError("Una secuencia no puede anidarse dentro de sí misma")
    dur = (v or a).duration
    if mode == "insert":
        insert_space(seq, at, dur)
    if v:
        while v_index >= len(seq.video_tracks):
            add_track(seq, "video")
        t = seq.video_tracks[v_index]
        if t.locked:
            raise EditError(f"La pista {t.name} está bloqueada")
        clear_range(seq, t, at, at + dur)
        t.clips.append(v)
        made.append(v)
    if a:
        while a_index >= len(seq.audio_tracks):
            add_track(seq, "audio")
        t = seq.audio_tracks[a_index]
        if t.locked:
            raise EditError(f"La pista {t.name} está bloqueada")
        clear_range(seq, t, at, at + dur)
        t.clips.append(a)
        made.append(a)
    seq.normalize()
    return made


def add_generator(seq: Sequence, type_: str, at: int, duration: int, track_index: int | None = None,
                  name: str | None = None, **values) -> Clip:
    gen = Effect(type_)
    for k, v in values.items():
        gen.params[k].value = v
    clip = Clip("video", None, at, duration, 0, name or gen.definition.name, generator=gen)
    idx = seq.video_target if track_index is None else track_index
    while idx >= len(seq.video_tracks):
        add_track(seq, "video")
    t = seq.video_tracks[idx]
    if t.locked:
        raise EditError(f"La pista {t.name} está bloqueada")
    clear_range(seq, t, at, at + duration)
    t.clips.append(clip)
    seq.normalize()
    return clip


# ------------------------------------------------------------------ removal
def _max_left_shift(tracks: list[Track], at: int, wanted: int) -> int:
    """How far everything from ``at`` onwards can shift left without overlapping."""
    amount = wanted
    for t in tracks:
        later = [c for c in t.clips if c.start >= at]
        if not later:
            continue
        first = min(later, key=lambda c: c.start)
        amount = min(amount, _gap_before(t, first))
    return max(0, amount)


def _shift_left(seq: Sequence, tracks: list[Track], at: int, amount: int):
    for t in tracks:
        for c in t.clips:
            if c.start >= at:
                c.start -= amount
    for m in seq.markers:
        if m["frame"] >= at:
            m["frame"] -= amount
    # Subtitles and transcribed words travel with the picture they belong to.
    for item in seq.captions + seq.transcript:
        if item["start"] >= at:
            item["start"] -= amount
            item["end"] -= amount


def _cut_timed(seq: Sequence, a: int, b: int):
    """Removes subtitles and words inside [a, b) and trims those that straddle it, before a ripple closes the gap."""
    def trim(items):
        keep = []
        for it in items:
            if it["end"] <= a or it["start"] >= b:
                keep.append(it)
            elif it["start"] < a and it["end"] > b:  # spans the cut: the far part closes up
                it["end"] -= b - a
                keep.append(it)
            elif it["start"] < a:  # ends inside the cut
                it["end"] = a
                keep.append(it)
            elif it["end"] > b:  # starts inside: what is left begins where the cut ends, then shifts with it
                it["start"] = b
                keep.append(it)
        return keep
    seq.captions = trim(seq.captions)
    # A word that starts inside the cut is gone, even if its tail survives.
    seq.transcript = trim([w for w in seq.transcript if not (a <= w["start"] < b)])


def delete_clips(seq: Sequence, clip_ids: Iterable[str]):
    """Lift: removes clips and leaves the gap."""
    for cid in list(clip_ids):
        t, c = seq.find(cid)
        if c is not None and not t.locked:
            t.clips.remove(c)
    seq.normalize()


def ripple_delete(seq: Sequence, clip_ids: Iterable[str]) -> int:
    ids = list(clip_ids)
    clips = [seq.find(i)[1] for i in ids]
    clips = [c for c in clips if c is not None and not seq.track_of(c.id).locked]
    if not clips:
        return 0
    a, b = min(c.start for c in clips), max(c.end for c in clips)
    affected = [seq.track_of(c.id) for c in clips]
    delete_clips(seq, [c.id for c in clips])
    tracks = _ripple_tracks(seq, affected)
    amount = _max_left_shift(tracks, b, b - a)
    _shift_left(seq, tracks, b, amount)
    seq.normalize()
    return amount


def ripple_delete_gap(seq: Sequence, track: Track, frame: int) -> int:
    """Closes the gap under ``frame`` on the given track."""
    if track.clip_at(frame):
        return 0
    later = [c for c in track.clips if c.start > frame]
    if not later:
        return 0
    b = min(c.start for c in later)
    earlier = [c.end for c in track.clips if c.end <= frame]
    a = max(earlier) if earlier else 0
    tracks = _ripple_tracks(seq, [track])
    amount = _max_left_shift(tracks, b, b - a)
    _shift_left(seq, tracks, b, amount)
    seq.normalize()
    return amount


def lift_range(seq: Sequence, a: int, b: int, tracks: Iterable[Track] | None = None):
    for t in _unlocked(seq, tracks):
        clear_range(seq, t, a, b)
    seq.normalize()


def extract_range(seq: Sequence, a: int, b: int, tracks: Iterable[Track] | None = None):
    if tracks is None:
        _cut_timed(seq, a, b)
    lift_range(seq, a, b, tracks)
    affected = _ripple_tracks(seq, tracks if tracks is not None else [])
    for t in affected:
        c = t.clip_at(b)
        if c and c.start < b:
            razor(seq, c.id, b)
    amount = _max_left_shift(affected, b, b - a)
    _shift_left(seq, affected, b, amount)
    seq.normalize()
    return amount


# ------------------------------------------------------------------ trim tools
def trim_edge(project: Project, seq: Sequence, clip_id: str, edge: str, delta: int) -> int:
    """Selection-tool trim: changes the clip's own edge without moving neighbours."""
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return 0
    head, tail = source_room(project, seq, clip)
    if edge == "head":
        delta = max(delta, -head, -_gap_before(track, clip))
        delta = min(delta, clip.duration - 1)
        _trim_head(clip, delta)
    else:
        delta = min(delta, tail, _gap_after(track, clip))
        delta = max(delta, 1 - clip.duration)
        _trim_tail(clip, -delta)
    seq.normalize()
    return delta


def ripple_trim(project: Project, seq: Sequence, clip_id: str, edge: str, delta: int) -> int:
    """Ripple tool: changes length and moves everything later to keep the edit tight.

    ``delta`` is the on-screen movement of the edge: positive means to the right. Linked
    clips are trimmed together, so picture and sound stay in sync.
    """
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return 0
    group = [c for c in seq.linked(clip) if not seq.track_of(c.id).locked]
    group_tracks = [seq.track_of(c.id) for c in group]
    tracks = _ripple_tracks(seq, group_tracks)
    at = clip.end
    # The change in sequence length is +delta at a tail and -delta at a head.
    change = delta if edge == "tail" else -delta
    for c in group:
        head, tail = source_room(project, seq, c)
        room = tail if edge == "tail" else head
        change = max(min(change, room), 1 - c.duration)
    if change < 0:
        others = [t for t in tracks if t not in group_tracks]
        change = -_max_left_shift(others, at, -change)
    ids = {c.id for c in group}
    for c in group:
        if edge == "tail":
            _trim_tail(c, -change)
        else:
            # Head: the clip keeps its timeline start and what follows moves.
            old_start = c.start
            _trim_head(c, -change)
            c.start = old_start
    for t in tracks:
        for c in t.clips:
            if c.id not in ids and c.start >= at:
                c.start += change
    for m in seq.markers:
        if m["frame"] >= at:
            m["frame"] += change
    seq.normalize()
    return change


def roll_trim(project: Project, seq: Sequence, clip_id: str, edge: str, delta: int) -> int:
    """Rolling edit: moves the cut between two clips while total length stays unchanged."""
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return 0
    if edge == "tail":
        a, b = clip, next((c for c in track.clips if c.start == clip.end), None)
    else:
        a, b = next((c for c in track.clips if c.end == clip.start), None), clip
    if a is None or b is None:
        return trim_edge(project, seq, clip_id, edge, delta)
    _, a_tail = source_room(project, seq, a)
    b_head, _ = source_room(project, seq, b)
    delta = min(delta, a_tail, b.duration - 1)
    delta = max(delta, -b_head, 1 - a.duration)
    _trim_tail(a, -delta)
    _trim_head(b, delta)
    seq.normalize()
    return delta


def slip(project: Project, seq: Sequence, clip_id: str, delta: int) -> int:
    """Slip tool: same position and length, different source window."""
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return 0
    length = media_length_frames(project, seq, project.media_by_id(clip.media_id))
    if length >= UNLIMITED:
        return 0
    used = clip.duration * clip.speed
    new_in = int(max(0, min(length - used, clip.source_in + delta)))
    delta = new_in - clip.source_in
    clip.source_in = new_in
    return delta


def slide(project: Project, seq: Sequence, clip_id: str, delta: int) -> int:
    """Slide tool: the clip moves while its neighbours absorb the change."""
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return 0
    prev = next((c for c in track.clips if c.end == clip.start), None)
    nxt = next((c for c in track.clips if c.start == clip.end), None)
    if prev:
        _, tail = source_room(project, seq, prev)
        delta = min(delta, tail)
        delta = max(delta, 1 - prev.duration)
    else:
        delta = max(delta, -_gap_before(track, clip))
    if nxt:
        head, _ = source_room(project, seq, nxt)
        delta = max(delta, -head)
        delta = min(delta, nxt.duration - 1)
    else:
        delta = min(delta, _gap_after(track, clip))
    if prev:
        _trim_tail(prev, -delta)
    if nxt:
        _trim_head(nxt, delta)
    clip.start += delta
    seq.normalize()
    return delta


def rate_stretch(project: Project, seq: Sequence, clip_id: str, edge: str, delta: int) -> int:
    """Rate stretch tool: changes duration and speed so the same source frames still fit."""
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return 0
    used = clip.duration * clip.speed
    if edge == "tail":
        delta = min(delta, _gap_after(track, clip))
        new_dur = max(1, clip.duration + delta)
    else:
        delta = max(delta, -_gap_before(track, clip))
        new_dur = max(1, clip.duration - delta)
        clip.start += clip.duration - new_dur
    if used / new_dur > 100 or used / new_dur < 0.01:
        return 0
    ratio = new_dur / clip.duration
    for k in clip.remap:  # the ramp stretches with the clip, so the same source frames still fit
        k[0] = k[0] * ratio
    for e in clip.all_effects():
        for p in e.params.values():
            for k in p.keys:
                k[0] = int(round(k[0] * ratio))
    clip.speed = used / new_dur
    clip.duration = new_dur
    seq.normalize()
    return delta


def set_speed(project: Project, seq: Sequence, clip_id: str, speed: float, reverse: bool = False,
              ripple: bool = False, keep_duration: bool = False):
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return
    speed = max(0.01, min(100.0, speed))
    used = clip.ramp_distance(clip.duration) * clip.speed
    clip.remap = []  # a constant speed replaces any ramp
    old = clip.duration
    clip.reverse = reverse
    if keep_duration:
        clip.speed = speed
        length = media_length_frames(project, seq, project.media_by_id(clip.media_id))
        if length < UNLIMITED and clip.source_in + clip.duration * speed > length:
            clip.duration = max(1, int((length - clip.source_in) / speed))
    else:
        new_dur = max(1, int(round(used / speed)))
        clip.speed = speed
        limit = _gap_after(track, clip) + old
        if not ripple and new_dur > limit:
            new_dur = limit
        clip.duration = new_dur
    change = clip.duration - old
    if ripple and change:
        at = clip.start + old
        tracks = _ripple_tracks(seq, [track])
        if change < 0:
            others = [t for t in tracks if t is not track]
            amount = _max_left_shift(others, at, -change)
            change = -amount
        for t in tracks:
            for c in t.clips:
                if c is not clip and c.start >= at:
                    c.start += change
    seq.normalize()


RAMP_PRESETS = {
    "Acelerar": [(0.0, 100), (1.0, 400)],
    "Frenar": [(0.0, 400), (1.0, 100)],
    "Cámara lenta en el centro": [(0.0, 100), (0.35, 100), (0.45, 25), (0.65, 25), (0.75, 100), (1.0, 100)],
    "Acelerón en el centro": [(0.0, 100), (0.35, 100), (0.45, 400), (0.55, 400), (0.65, 100), (1.0, 100)],
}


def ramp_points(points, duration: int) -> list[list[float]]:
    """(fraction of the clip, speed %) -> clip-frame keys."""
    last = max(1, duration - 1)
    return sorted([[float(f) * last, float(v)] for f, v in points], key=lambda k: k[0])


def set_ramp(project: Project, seq: Sequence, clip_id: str, points, fit: bool = False) -> int:
    """Gives the clip, and the clips linked to it, a speed ramp. Points are (fraction 0..1, speed %).

    If the ramp needs more source than the file has, fit=True shortens the clip until it fits; otherwise it raises.
    Returns the new duration."""
    _, clip = seq.find(clip_id)
    if clip is None:
        return 0
    if clip.reverse:
        raise EditError("Las rampas de velocidad no funcionan en clips invertidos.")
    if any(v <= 0 for _, v in points):
        raise EditError("La velocidad de la rampa tiene que ser mayor que cero.")
    clips = [c for c in seq.linked(clip) if not seq.track_of(c.id).locked]
    media = project.media_by_id(clip.media_id) if clip.media_id else None
    length = media_length_frames(project, seq, media) if media is not None else UNLIMITED
    room = length - clip.source_in
    duration = clip.duration

    def needed(d):
        probe = Clip(clip.kind, clip.media_id, 0, d, clip.source_in, speed=clip.speed, remap=ramp_points(points, d))
        return probe.ramp_distance(d) * clip.speed

    if length < UNLIMITED and needed(duration) > room + 0.5:
        if not fit:
            missing = (needed(duration) - room) / seq.fps
            raise EditError(f"A la rampa le faltan {missing:.1f} s de material al final del clip.")
        lo, hi = 1, duration
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if needed(mid) <= room + 0.5:
                lo = mid
            else:
                hi = mid - 1
        duration = lo
    for c in clips:
        c.duration = duration
        c.remap = ramp_points(points, duration)
    seq.normalize()
    return duration


def clear_ramp(seq: Sequence, clip_id: str):
    _, clip = seq.find(clip_id)
    if clip is not None:
        for c in seq.linked(clip):
            c.remap = []


def ripple_trim_to_playhead(seq: Sequence, frame: int, edge: str, tracks: Iterable[Track] | None = None) -> int:
    """Q / W: trims the clips under the playhead back/forward to it and closes the gap."""
    tracks = _unlocked(seq, tracks)
    under = [(t, t.clip_at(frame)) for t in tracks]
    under = [(t, c) for t, c in under if c]
    if not under:
        return 0
    if edge == "head":
        a = min(c.start for _, c in under)
        b = frame
    else:
        a = frame
        b = max(c.end for _, c in under)
    if b <= a:
        return 0
    for t in tracks:
        clear_range(seq, t, a, b)
    ripple = _ripple_tracks(seq, tracks)
    amount = _max_left_shift(ripple, b, b - a)
    _shift_left(seq, ripple, b, amount)
    seq.normalize()
    return amount


def linked_edit(fn, project: Project, seq: Sequence, clip_id: str, *args) -> int:
    """Applies a single-clip edit to a whole link group, by the amount every clip in it allows.

    ``fn(project, seq, clip_id, *args, delta)``. Dry runs on a copy find that amount, so a
    video clip with plenty of handle can't drift from an audio clip that has none.
    """
    *fixed, delta = args
    _, clip = seq.find(clip_id)
    if clip is None:
        return 0
    ids = [c.id for c in seq.linked(clip)]
    for cid in ids:
        trial = Sequence.from_dict(json.loads(json.dumps(seq.to_dict())))
        allowed = fn(project, trial, cid, *fixed, delta)
        delta = min(delta, allowed, key=abs) if (delta >= 0) == (allowed >= 0) else 0
    for cid in ids:
        fn(project, seq, cid, *fixed, delta)
    return delta


# ------------------------------------------------------------------ moving
def move_clips(seq: Sequence, clip_ids: Iterable[str], delta: int, dv: int = 0, da: int = 0,
               insert: bool = False) -> list[str]:
    """Moves clips; the default drop overwrites what is underneath, as the selection tool does."""
    entries = []
    for cid in clip_ids:
        t, c = seq.find(cid)
        if c is not None and not t.locked:
            entries.append((t, c))
    if not entries:
        return []
    delta = max(delta, -min(c.start for _, c in entries))
    dv = _clamp_track_delta(seq.video_tracks, [t for t, _ in entries if t.kind == "video"], dv)
    da = _clamp_track_delta(seq.audio_tracks, [t for t, _ in entries if t.kind == "audio"], da)
    placed = []
    for t, c in entries:
        t.clips.remove(c)
        lst = seq.video_tracks if t.kind == "video" else seq.audio_tracks
        idx = lst.index(t) + (dv if t.kind == "video" else da)
        c.start += delta
        placed.append((lst[idx], c))
    if insert:
        a, b = min(c.start for _, c in placed), max(c.end for _, c in placed)
        insert_space(seq, a, b - a)
    for t, c in placed:
        if not t.locked:
            clear_range(seq, t, c.start, c.end)
    for t, c in placed:
        t.clips.append(c)
    seq.normalize()
    return [c.id for _, c in placed]


def _clamp_track_delta(lst: list[Track], tracks: list[Track], d: int) -> int:
    if not tracks or d == 0:
        return 0
    idx = [lst.index(t) for t in tracks]
    d = max(d, -min(idx))
    d = min(d, len(lst) - 1 - max(idx))
    # Don't move onto a locked track.
    for i in idx:
        if lst[i + d].locked:
            return 0
    return d


def duplicate_clips(seq: Sequence, clip_ids: Iterable[str], delta: int = 0, dv: int = 0, da: int = 0) -> list[str]:
    if delta == 0 and dv == 0 and da == 0:
        return []  # A copy dropped exactly onto its source would overwrite the original.
    link_map = {}
    pairs = []
    for cid in clip_ids:
        t, c = seq.find(cid)
        if c is None:
            continue
        d = _copy_clip(c)
        if d.link_id:
            d.link_id = link_map.setdefault(d.link_id, new_id())
        t.clips.append(d)
        pairs.append(d.id)
    seq.normalize()
    return move_clips(seq, pairs, delta, dv, da)


# ------------------------------------------------------------------ link / clipboard
def link_clips(seq: Sequence, clip_ids: Iterable[str]) -> str:
    link = new_id()
    for cid in clip_ids:
        _, c = seq.find(cid)
        if c:
            c.link_id = link
    return link


def unlink_clips(seq: Sequence, clip_ids: Iterable[str]):
    for cid in clip_ids:
        _, c = seq.find(cid)
        if c:
            for other in seq.linked(c):
                other.link_id = None


def copy_payload(seq: Sequence, clip_ids: Iterable[str]) -> dict:
    items = []
    clips = []
    for cid in clip_ids:
        t, c = seq.find(cid)
        if c:
            lst = seq.video_tracks if t.kind == "video" else seq.audio_tracks
            items.append({"clip": c.to_dict(), "track": lst.index(t)})
            clips.append(c)
    origin = min((c.start for c in clips), default=0)
    span = max((c.end for c in clips), default=0) - origin
    return {"items": items, "origin": origin, "span": span}


def paste(seq: Sequence, payload: dict, at: int, insert: bool = False) -> list[str]:
    if not payload or not payload.get("items"):
        return []
    if insert:
        insert_space(seq, at, payload["span"])
    made, link_map = [], {}
    for it in payload["items"]:
        c = Clip.from_dict(json.loads(json.dumps(it["clip"])))
        c.id = new_id()
        for e in c.all_effects():
            e.id = new_id()
        if c.link_id:
            c.link_id = link_map.setdefault(c.link_id, new_id())
        c.start = c.start - payload["origin"] + at
        lst = seq.video_tracks if c.kind == "video" else seq.audio_tracks
        idx = it["track"]
        while idx >= len(lst):
            add_track(seq, c.kind)
            lst = seq.video_tracks if c.kind == "video" else seq.audio_tracks
        t = lst[idx]
        if t.locked:
            continue
        clear_range(seq, t, c.start, c.end)
        t.clips.append(c)
        made.append(c.id)
    seq.normalize()
    return made


def paste_attributes(seq: Sequence, source: Clip, clip_ids: Iterable[str], keyframes: bool = True):
    """Pastes the fixed-effect values and the added effects of one clip onto others."""
    for cid in clip_ids:
        _, c = seq.find(cid)
        if c is None or c.kind != source.kind:
            continue
        new_effects = []
        for e in source.effects:
            copied = Effect.from_dict(json.loads(json.dumps(e.to_dict())))
            copied.id = new_id()
            if not keyframes:
                for p in copied.params.values():
                    p.keys = []
            new_effects.append(copied)
        c.effects = new_effects


# ------------------------------------------------------------------ nesting
def nest(project: Project, seq: Sequence, clip_ids: Iterable[str], name: str | None = None) -> Optional[MediaItem]:
    ids = set(clip_ids)
    entries = []
    for t in seq.tracks:
        if t.locked:
            continue
        for c in t.clips:
            if c.id in ids:
                entries.append((t, c))
    if not entries:
        return None
    a = min(c.start for _, c in entries)
    b = max(c.end for _, c in entries)
    n = len([s for s in project.sequences]) + 1
    inner = Sequence(name or f"Secuencia anidada {n}", seq.width, seq.height, seq.fps_num, seq.fps_den,
                     seq.sample_rate,
                     video_tracks=[Track("video", t.name) for t in seq.video_tracks],
                     audio_tracks=[Track("audio", t.name) for t in seq.audio_tracks])
    has_v = has_a = False
    target_v = target_a = None
    for t, c in entries:
        lst, ilst = ((seq.video_tracks, inner.video_tracks) if t.kind == "video"
                     else (seq.audio_tracks, inner.audio_tracks))
        idx = lst.index(t)
        ilst[idx].clips.append(c)
        t.clips.remove(c)
        c.start -= a
        if t.kind == "video":
            has_v = True
            target_v = idx if target_v is None else min(target_v, idx)
        else:
            has_a = True
            target_a = idx if target_a is None else min(target_a, idx)
    for t in seq.tracks:
        kept = []
        for tr in t.transitions:
            if {tr.clip_a, tr.clip_b} - {None} <= ids:
                it = inner.video_tracks if t.kind == "video" else inner.audio_tracks
                lst = seq.video_tracks if t.kind == "video" else seq.audio_tracks
                it[lst.index(t)].transitions.append(tr)
            else:
                kept.append(tr)
        t.transitions = kept
    inner.normalize()
    project.add_sequence(inner)
    media = project.media_by_id(next(m.id for m in project.media if m.sequence_id == inner.id))
    media.has_video, media.has_audio = has_v, has_a
    link = new_id() if has_v and has_a else None
    dur = b - a
    if has_v:
        v_track = seq.video_tracks[target_v]
        clear_range(seq, v_track, a, b)
        v_track.clips.append(Clip("video", media.id, a, dur, 0, inner.name, link_id=link))
    if has_a:
        a_track = seq.audio_tracks[target_a]
        clear_range(seq, a_track, a, b)
        a_track.clips.append(Clip("audio", media.id, a, dur, 0, inner.name, link_id=link))
    seq.normalize()
    return media


# ------------------------------------------------------------------ transitions
def add_transition(seq: Sequence, clip_id: str, edge: str, type_: str, duration: int,
                   project: Project | None = None) -> Optional[Transition]:
    """Places a transition at one edge of a clip, clamped to the available source handles."""
    track, clip = seq.find(clip_id)
    if clip is None or track.locked:
        return None
    if edge == "tail":
        a, b = clip, next((c for c in track.clips if c.start == clip.end), None)
    else:
        a, b = next((c for c in track.clips if c.end == clip.start), None), clip
    for tr in list(track.transitions):
        if tr.clip_a == (a.id if a else None) and tr.clip_b == (b.id if b else None):
            track.transitions.remove(tr)
    duration = max(2, duration)
    if a is not None and b is not None:
        duration = min(duration, a.duration + b.duration)
        if project is not None:
            _, tail = source_room(project, seq, a)
            head, _ = source_room(project, seq, b)
            half = min(duration // 2, tail, head)
            if half < 1:
                # No handles at all: the renderer freezes the last/first frame, as Premiere offers.
                half = duration // 2
            duration = max(2, half * 2)
    else:
        duration = min(duration, clip.duration)
    tr = Transition(type_, a.id if a else None, b.id if b else None, duration)
    track.transitions.append(tr)
    seq.normalize()
    return tr


def remove_transition(seq: Sequence, transition_id: str):
    for t in seq.tracks:
        t.transitions = [tr for tr in t.transitions if tr.id != transition_id]


def add_default_transitions(project: Project, seq: Sequence, frame: int, kind: str,
                            track_index: int | None = None, clip_ids: Iterable[str] | None = None) -> int:
    """Ctrl+D behaviour: on selected clips, or at the edit nearest the playhead on the target track."""
    tracks = seq.video_tracks if kind == "video" else seq.audio_tracks
    type_ = project.default_video_transition if kind == "video" else project.default_audio_transition
    dur = project.default_transition_frames
    done = 0
    if clip_ids:
        for cid in clip_ids:
            t, c = seq.find(cid)
            if c is None or c.kind != kind:
                continue
            for edge in ("head", "tail"):
                if add_transition(seq, cid, edge, type_, dur, project):
                    done += 1
        return done
    idx = seq.video_target if kind == "video" else seq.audio_target
    idx = track_index if track_index is not None else idx
    if idx >= len(tracks):
        return 0
    t = tracks[idx]
    edits = [(abs(c.start - frame), c.id, "head") for c in t.clips] + [(abs(c.end - frame), c.id, "tail") for c in t.clips]
    if not edits:
        return 0
    _, cid, edge = min(edits, key=lambda e: e[0])
    return 1 if add_transition(seq, cid, edge, type_, dur, project) else 0


# ------------------------------------------------------------------ tracks and markers
def add_track(seq: Sequence, kind: str, name: str | None = None) -> Track:
    lst = seq.video_tracks if kind == "video" else seq.audio_tracks
    t = Track(kind, name or f"{'V' if kind == 'video' else 'A'}{len(lst) + 1}")
    lst.append(t)
    return t


def delete_track(seq: Sequence, track_id: str):
    for lst in (seq.video_tracks, seq.audio_tracks):
        for t in lst:
            if t.id == track_id:
                if len(lst) == 1:
                    raise EditError("La secuencia necesita al menos una pista de cada tipo")
                lst.remove(t)
                seq.video_target = min(seq.video_target, len(seq.video_tracks) - 1)
                seq.audio_target = min(seq.audio_target, len(seq.audio_tracks) - 1)
                return


def add_marker(seq: Sequence, frame: int, name: str = "", comment: str = "", color: str = "#3fb950",
               duration: int = 0) -> dict:
    for m in seq.markers:
        if m["frame"] == frame:
            return m
    m = {"id": new_id(), "frame": frame, "name": name, "comment": comment, "color": color, "duration": duration}
    seq.markers.append(m)
    seq.markers.sort(key=lambda x: x["frame"])
    return m


def edit_points(seq: Sequence, tracks: Iterable[Track] | None = None) -> list[int]:
    pts = set()
    for t in (tracks if tracks is not None else seq.tracks):
        for c in t.clips:
            pts.add(c.start)
            pts.add(c.end)
    return sorted(pts)


def snap_points(seq: Sequence, exclude: set | None = None, playhead: bool = True) -> list[int]:
    exclude = exclude or set()
    pts = {0}
    for t in seq.tracks:
        for c in t.clips:
            if c.id not in exclude:
                pts.add(c.start)
                pts.add(c.end)
    for m in seq.markers:
        pts.add(m["frame"])
    if playhead:
        pts.add(seq.playhead)
    if seq.in_point is not None:
        pts.add(seq.in_point)
    if seq.out_point is not None:
        pts.add(seq.out_point)
    return sorted(pts)
