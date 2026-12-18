"""SMPTE timecode, including drop-frame for 29.97 and 59.94."""
from __future__ import annotations


def is_drop_rate(num: int, den: int) -> bool:
    return den == 1001 and num in (30000, 60000)


def nominal_rate(num: int, den: int) -> int:
    return round(num / den)


def frames_to_tc(frame: int, num: int, den: int, drop: bool | None = None) -> str:
    base = nominal_rate(num, den)
    if drop is None:
        drop = is_drop_rate(num, den)
    negative = frame < 0
    f = abs(int(frame))
    sep = ":"
    if drop and is_drop_rate(num, den):
        sep = ";"
        d = 2 * base // 30
        per_10 = base * 60 * 10 - d * 9
        per_1 = base * 60 - d
        tens, rem = divmod(f, per_10)
        f = f + d * 9 * tens
        if rem >= base * 60:
            f += d * (1 + (rem - base * 60) // per_1)
    h = f // (base * 3600)
    m = f // (base * 60) % 60
    s = f // base % 60
    ff = f % base
    return f"{'-' if negative else ''}{h:02d}:{m:02d}:{s:02d}{sep}{ff:02d}"


def tc_to_frames(tc: str, num: int, den: int) -> int:
    t = tc.strip()
    negative = t.startswith("-")
    t = t.lstrip("-")
    drop = ";" in t
    parts = [int(x or 0) for x in t.replace(";", ":").replace(".", ":").split(":")]
    while len(parts) < 4:
        parts.insert(0, 0)
    h, m, s, f = parts[-4:]
    base = nominal_rate(num, den)
    total = (h * 3600 + m * 60 + s) * base + f
    if drop and is_drop_rate(num, den):
        d = 2 * base // 30
        minutes = h * 60 + m
        total -= d * (minutes - minutes // 10)
    return -total if negative else total


def parse_user_tc(text: str, num: int, den: int) -> int:
    """Accepts '1:02:03:04', '12:05' or the pack style '1200' (12 s, 0 f)."""
    t = text.strip()
    if not t:
        raise ValueError("timecode vacío")
    if any(c in t for c in ":;."):
        return tc_to_frames(t, num, den)
    if not t.lstrip("+-").isdigit():
        raise ValueError(f"timecode no válido: {text}")
    sign = -1 if t.startswith("-") else 1
    digits = t.lstrip("+-").zfill(8)
    return sign * tc_to_frames(f"{digits[-8:-6]}:{digits[-6:-4]}:{digits[-4:-2]}:{digits[-2:]}", num, den)
