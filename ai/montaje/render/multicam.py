"""Multicam: several cameras that filmed the same moment, lined up by their sound and stacked in one sequence.

Each camera goes on its own video track of a "multicam" sequence; in the edit, a clip of that sequence shows one
camera at a time (Clip.angle), and the number keys cut to another camera at the playhead."""
from __future__ import annotations

import av
import numpy as np

from ..core import edit
from ..core.model import Project, Sequence

RATE = 4000          # Hz: plenty to line up speech and music, and fast to compare
MAX_SECONDS = 180.0  # only the start of each recording is compared


def _audio(path: str, seconds: float = MAX_SECONDS) -> np.ndarray:
    with av.open(path) as c:
        if not c.streams.audio:
            return np.zeros(0, np.float32)
        s = c.streams.audio[0]
        res = av.AudioResampler(format="flt", layout="mono", rate=RATE)
        chunks, total = [], 0
        for frame in c.decode(s):
            for out in res.resample(frame):
                a = out.to_ndarray().reshape(-1)
                chunks.append(a)
                total += len(a)
            if total >= seconds * RATE:
                break
    x = np.concatenate(chunks) if chunks else np.zeros(0, np.float32)
    return x[: int(seconds * RATE)].astype(np.float32)


def _envelope(x: np.ndarray) -> np.ndarray:
    """Loudness changes, not waveforms: cameras far apart hear the same events but not the same wave."""
    if len(x) == 0:
        return x
    hop = RATE // 100  # 10 ms
    n = len(x) // hop
    e = np.sqrt((x[: n * hop].reshape(n, hop) ** 2).mean(axis=1) + 1e-9)
    e = np.log(e)
    d = np.diff(e, prepend=e[0])
    return np.maximum(d, 0).astype(np.float32)  # onsets


def offset_seconds(reference: np.ndarray, other: np.ndarray) -> tuple[float, float]:
    """How much later ``other`` started recording than ``reference`` (seconds; negative = earlier), and how clear the
    match is (peak against the rest, about 1 means no real match)."""
    a, b = _envelope(reference), _envelope(other)
    if len(a) < 10 or len(b) < 10:
        return 0.0, 0.0
    a = (a - a.mean()) / (a.std() + 1e-9)
    b = (b - b.mean()) / (b.std() + 1e-9)
    n = 1
    while n < len(a) + len(b):
        n *= 2
    corr = np.fft.irfft(np.fft.rfft(a, n) * np.conj(np.fft.rfft(b, n)), n)
    # Index k: other[t] matches reference[t + k].
    corr = np.concatenate([corr[-(len(b) - 1):], corr[: len(a)]])
    lag = int(np.argmax(corr)) - (len(b) - 1)
    peak = float(corr.max())
    rest = float(np.median(np.abs(corr)) + 1e-9)
    return lag / 100.0, peak / rest / 10.0


def sync(paths: list[str], progress=None, cancelled=None) -> list[tuple[float, float]]:
    """Start of each recording relative to the first one (seconds), with the confidence of each match."""
    ref = _audio(paths[0])
    out = [(0.0, 99.0)]
    for i, p in enumerate(paths[1:], 1):
        if cancelled and cancelled():
            break
        if progress:
            progress(i / len(paths))
        out.append(offset_seconds(ref, _audio(p)))
    return out


def build(project: Project, media_items: list, offsets: list[float], name: str, template: Sequence) -> Sequence:
    """The multicam sequence: camera n on video track n, all starting where they line up. The first camera's sound is
    on A1; the others' sound is kept on muted tracks, to switch to by unmuting."""
    seq = Sequence(name, template.width, template.height, template.fps_num, template.fps_den, template.sample_rate,
                   video_tracks=[], audio_tracks=[])
    for _ in media_items:
        edit.add_track(seq, "video")
        edit.add_track(seq, "audio")
    earliest = min(offsets)
    for i, (m, off) in enumerate(zip(media_items, offsets)):
        at = int(round((off - earliest) * seq.fps))
        edit.place_media(project, seq, m, at, v_index=i, a_index=i)
        seq.video_tracks[i].name = f"Cám {i + 1}"
        seq.audio_tracks[i].muted = i > 0
    project.add_sequence(seq)
    return seq


def angle_count(project: Project, clip) -> int:
    media = project.media_by_id(clip.media_id) if clip.media_id else None
    nested = project.sequence_by_id(media.sequence_id) if media is not None and media.kind == "sequence" else None
    return len(nested.video_tracks) if nested else 0


def switch_angle(project: Project, seq: Sequence, frame: int, angle: int) -> bool:
    """Cuts the multicam clip under ``frame`` there and shows camera ``angle`` from that point on."""
    for t in seq.video_tracks:
        clip = t.clip_at(frame)
        if clip is None or clip.angle is None or t.locked:
            continue
        if not 0 <= angle < angle_count(project, clip):
            raise edit.EditError(f"Esta multicámara no tiene cámara {angle + 1}.")
        if clip.angle == angle:
            return True
        target = clip
        if frame > clip.start:
            target = edit.razor(seq, clip.id, frame) or clip
        target.angle = angle  # the cut stays, as in Premiere, so it can be moved later with the rolling tool
        seq.normalize()
        return True
    return False
