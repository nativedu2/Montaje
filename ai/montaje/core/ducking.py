"""Automatic ducking: lowers the music while someone speaks, with volume keyframes you can still adjust by hand."""
from __future__ import annotations

import numpy as np

HOP = 0.02          # seconds per loudness measurement
HOLD = 0.35         # pauses shorter than this keep the music down
MIN_SPEECH = 0.15   # shorter bursts are ignored (clicks, breaths)


def speech_regions(project, seq, voice_track_ids, start: int, end: int) -> list[tuple[int, int]]:
    """Frame ranges where the voice tracks have someone talking. Loudness is measured against their own quiet parts,
    so it works with loud and soft recordings alike."""
    from ..render.audio import AudioEngine
    from ..render.media import MediaPool
    from .model import Sequence
    probe = Sequence.from_dict(seq.to_dict())
    for t in probe.audio_tracks:
        t.muted = t.id not in voice_track_ids
        t.solo = False
    sr, fps = seq.sample_rate, seq.fps
    a, b = int(round(start * sr / fps)), int(round(end * sr / fps))
    pool = MediaPool()
    try:
        engine = AudioEngine(project, pool)
        hop = int(sr * HOP)
        levels = []
        pos = a
        while pos < b:
            n = min(hop * 500, b - pos)
            block = engine.mix(probe, pos, n).mean(axis=1)
            k = len(block) // hop
            if k:
                rms = np.sqrt((block[:k * hop].reshape(k, hop) ** 2).mean(axis=1))
                levels.append(20 * np.log10(np.maximum(rms, 1e-6)))
            pos += n
    finally:
        pool.close()
    if not levels:
        return []
    db = np.concatenate(levels)
    floor = float(np.percentile(db, 10))
    threshold = max(-50.0, floor + 10.0)
    if float(db.max()) < threshold:
        return []
    talking = db > threshold
    runs = _runs(talking)
    hold, shortest = int(HOLD / HOP), int(MIN_SPEECH / HOP)
    merged: list[list[int]] = []
    for r0, r1 in runs:
        if merged and r0 - merged[-1][1] <= hold:
            merged[-1][1] = r1
        else:
            merged.append([r0, r1])
    out = []
    for r0, r1 in merged:
        if r1 - r0 < shortest:
            continue
        f0 = start + int(round(r0 * HOP * fps))
        f1 = start + int(round(r1 * HOP * fps))
        out.append((f0, max(f0 + 1, f1)))
    return out


def _runs(mask: np.ndarray) -> list[tuple[int, int]]:
    m = np.concatenate([[False], mask, [False]]).astype(np.int8)
    d = np.diff(m)
    return list(zip(np.flatnonzero(d == 1), np.flatnonzero(d == -1)))


def duck(seq, music_track_ids, regions, depth_db: float = -12.0, attack: int = 8, release: int = 15) -> int:
    """Adds volume keyframes to every clip on the music tracks. Returns how many clips changed."""
    joined: list[list[int]] = []
    for a, b in sorted(regions):
        if joined and a - attack - release <= joined[-1][1]:
            joined[-1][1] = max(joined[-1][1], b)
        else:
            joined.append([a, b])
    changed = 0
    for t in seq.audio_tracks:
        if t.id not in music_track_ids or t.locked:
            continue
        for clip in t.clips:
            level = clip.fixed("volume").params["level"]
            before = [list(k) for k in level.keys]
            base_value = level.value

            def base(rel):
                if not before:
                    return base_value
                from .model import Param
                return Param(base_value, [list(k) for k in before]).at(rel)
            points: dict[int, float] = {}
            touched = False
            for a, b in joined:
                ra, rb = a - clip.start, b - clip.start
                if rb + release <= 0 or ra - attack >= clip.duration:
                    continue
                touched = True
                for frame, down in ((ra - attack, False), (ra, True), (rb, True), (rb + release, False)):
                    f = min(max(0, frame), clip.duration)
                    value = base(f) + (depth_db if down else 0.0)
                    # Where a ramp is cut by the clip edge, the edge takes the lower value: the music never pops up.
                    points[f] = min(points.get(f, value), value)
            if not touched:
                continue
            for k in before:
                if int(k[0]) not in points:
                    inside = any(a - clip.start <= k[0] <= b - clip.start for a, b in joined)
                    points[int(k[0])] = k[1] + (depth_db if inside else 0.0)
            level.keys = [[f, round(v, 2), "linear"] for f, v in sorted(points.items())]
            changed += 1
    return changed
