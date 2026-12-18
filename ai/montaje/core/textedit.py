"""Editing by text: the transcript shown as words; deleting words cuts that stretch out of every track."""
from __future__ import annotations

from . import edit
from .model import Sequence

PARAGRAPH_GAP = 1.2   # seconds of silence that start a new paragraph
TAIL = 0.25           # seconds of a long pause after a cut word that go with it
SHORT_PAUSE = 0.5     # a pause up to this long goes entirely with the cut word


def paragraphs(words: list[dict], fps: float) -> list[list[int]]:
    """Indices of the words, grouped where the speaker pauses."""
    out: list[list[int]] = []
    for i, w in enumerate(words):
        if not out or (w["start"] - words[i - 1]["end"]) / fps > PARAGRAPH_GAP:
            out.append([])
        out[-1].append(i)
    return out


def ranges_for(words: list[dict], indices, fps: float) -> list[tuple[int, int]]:
    """Frame ranges to cut for the chosen words. Each run of consecutive words starts where its first word starts and
    takes the pause after it: all of a short one, only a little of a long silence before the next sentence."""
    chosen = sorted(set(int(i) for i in indices if 0 <= int(i) < len(words)))
    runs: list[list[int]] = []
    for i in chosen:
        if runs and i == runs[-1][-1] + 1:
            runs[-1].append(i)
        else:
            runs.append([i])
    tail, short = int(round(TAIL * fps)), SHORT_PAUSE * fps
    out = []
    for run in runs:
        first, last = words[run[0]], words[run[-1]]
        a = first["start"]
        nxt = words[run[-1] + 1]["start"] if run[-1] + 1 < len(words) else None
        if nxt is not None and nxt - last["end"] <= short:
            b = nxt
        else:
            b = last["end"] + tail
            if nxt is not None:
                b = min(b, nxt)
        if run[0] > 0:
            # Keep the end of the previous word whole.
            a = max(a, words[run[0] - 1]["end"])
        if b > a:
            out.append((a, b))
    merged: list[tuple[int, int]] = []
    for a, b in out:
        if merged and a <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(b, merged[-1][1]))
        else:
            merged.append((a, b))
    return merged


def cut_words(seq: Sequence, indices) -> int:
    """Ripple-deletes the chosen words from the sequence. Returns the frames removed."""
    ranges = ranges_for(seq.transcript, indices, seq.fps)
    removed = 0
    for a, b in reversed(ranges):  # from the end, so earlier ranges keep their positions
        removed += edit.extract_range(seq, a, b)
    seq.normalize()
    return removed


def find(words: list[dict], text: str) -> list[int]:
    """Indices of word runs matching ``text`` (case and punctuation ignored); returns the first word of each match."""
    def norm(t):
        return "".join(ch for ch in t.lower() if ch.isalnum())
    target = [norm(t) for t in text.split() if norm(t)]
    if not target:
        return []
    keys = [norm(w["text"]) for w in words]
    n = len(target)
    return [i for i in range(len(keys) - n + 1) if keys[i:i + n] == target]
