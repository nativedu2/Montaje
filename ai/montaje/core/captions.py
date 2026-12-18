"""Subtitles: SRT reading and writing, and grouping transcribed words into readable captions."""
from __future__ import annotations

import re
from pathlib import Path

from .model import new_id

MAX_CHARS = 42      # per line, the usual broadcast limit
MAX_LINES = 2
MAX_SECONDS = 6.0
MIN_SECONDS = 0.8
GAP_SECONDS = 0.6   # a pause this long starts a new caption

_TIME = re.compile(r"(\d+):(\d{1,2}):(\d{1,2})[,.](\d{1,3})")


def caption(start: int, end: int, text: str) -> dict:
    return {"id": new_id(), "start": int(start), "end": int(end), "text": text.strip()}


def at(captions: list[dict], frame: int) -> dict | None:
    for c in captions:
        if c["start"] <= frame < c["end"]:
            return c
    return None


def _ts(seconds: float) -> str:
    ms = max(0, int(round(seconds * 1000)))
    h, ms = divmod(ms, 3_600_000)
    m, ms = divmod(ms, 60_000)
    s, ms = divmod(ms, 1000)
    return f"{h:02d}:{m:02d}:{s:02d},{ms:03d}"


def _seconds(text: str) -> float:
    m = _TIME.search(text)
    if not m:
        raise ValueError(f"Tiempo no válido: {text!r}")
    h, mi, s, ms = m.groups()
    return int(h) * 3600 + int(mi) * 60 + int(s) + int(ms.ljust(3, "0")) / 1000


def to_srt(captions: list[dict], fps: float, offset: int = 0) -> str:
    """offset: frame that becomes 00:00:00 (the export range start)."""
    out = []
    n = 0
    for c in sorted(captions, key=lambda c: c["start"]):
        start, end = c["start"] - offset, c["end"] - offset
        if end <= 0:
            continue
        n += 1
        out.append(f"{n}\n{_ts(max(0, start) / fps)} --> {_ts(end / fps)}\n{c['text'].strip()}\n")
    return "\n".join(out)


def parse_srt(text: str, fps: float, offset: int = 0) -> list[dict]:
    text = text.lstrip("﻿").replace("\r\n", "\n").replace("\r", "\n")
    result = []
    for block in re.split(r"\n\s*\n", text.strip()):
        lines = [l for l in block.split("\n")]
        idx = next((i for i, l in enumerate(lines) if "-->" in l), None)
        if idx is None:
            continue
        a, b = lines[idx].split("-->", 1)
        body = "\n".join(l.strip() for l in lines[idx + 1:] if l.strip())
        body = re.sub(r"</?[ibu]>|\{\\[^}]*\}", "", body)  # simple formatting tags
        start = int(round(_seconds(a) * fps)) + offset
        end = int(round(_seconds(b) * fps)) + offset
        if end > start and body:
            result.append(caption(start, end, body))
    return sorted(result, key=lambda c: c["start"])


def read_srt(path, fps: float, offset: int = 0) -> list[dict]:
    raw = Path(path).read_bytes()
    for enc in ("utf-8-sig", "cp1252", "latin-1"):
        try:
            return parse_srt(raw.decode(enc), fps, offset)
        except UnicodeDecodeError:
            continue
    return []


def write_srt(path, captions: list[dict], fps: float, offset: int = 0):
    Path(path).write_text(to_srt(captions, fps, offset), encoding="utf-8")


def wrap(text: str, width: int = MAX_CHARS) -> str:
    """Splits into at most two balanced lines."""
    text = " ".join(text.split())
    if len(text) <= width:
        return text
    words = text.split(" ")
    best, best_cost = text, None
    for i in range(1, len(words)):
        a, b = " ".join(words[:i]), " ".join(words[i:])
        cost = max(len(a), len(b))
        if best_cost is None or cost < best_cost:
            best, best_cost = a + "\n" + b, cost
    return best


def from_words(words: list[dict], fps: float, offset: int = 0) -> list[dict]:
    """words: [{"text", "start", "end"}] in seconds. Returns captions in frames (plus offset)."""
    limit = MAX_CHARS * MAX_LINES
    groups, cur = [], []
    for w in words:
        t = w["text"].strip()
        if not t:
            continue
        if cur:
            length = len(" ".join(x["text"].strip() for x in cur)) + 1 + len(t)
            gap = w["start"] - cur[-1]["end"]
            ends_sentence = cur[-1]["text"].strip()[-1:] in ".?!…"
            too_long = w["end"] - cur[0]["start"] > MAX_SECONDS
            if length > limit or gap > GAP_SECONDS or too_long or (ends_sentence and length > MAX_CHARS):
                groups.append(cur)
                cur = []
        cur.append(w)
    if cur:
        groups.append(cur)
    result = []
    for i, g in enumerate(groups):
        start = g[0]["start"]
        end = max(g[-1]["end"], start + MIN_SECONDS)
        if i + 1 < len(groups):
            end = min(end, groups[i + 1][0]["start"])
        text = wrap(" ".join(x["text"].strip() for x in g))
        a = int(round(start * fps)) + offset
        b = max(a + 1, int(round(end * fps)) + offset)
        result.append(caption(a, b, text))
    return result
