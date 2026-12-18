"""Draws the current subtitle on a rendered frame (program monitor and burned-in export)."""
from __future__ import annotations

from functools import lru_cache

import numpy as np

from ..core.captions import at


@lru_cache(maxsize=32)
def _caption_image(w: int, text: str, px: int, font: str, bold: bool, color: str, background: bool):
    """Straight-alpha RGBA float image of the caption block, width w."""
    from PySide6.QtCore import QPointF, QRectF, Qt
    from PySide6.QtGui import QBrush, QColor, QFont, QFontMetricsF, QImage, QPainter, QPainterPath, QPen
    f = QFont(font)
    f.setPixelSize(max(6, px))
    f.setBold(bold)
    fm = QFontMetricsF(f)
    lines = text.split("\n")
    # In a narrow frame (vertical video) the text shrinks until every line fits, instead of being cut at the edges.
    widest = max(fm.horizontalAdvance(line) for line in lines)
    if widest > w * 0.92:
        px = max(6, int(px * w * 0.92 / widest))
        f.setPixelSize(px)
        fm = QFontMetricsF(f)
    line_h = fm.lineSpacing()
    pad = px * 0.35
    h = int(line_h * len(lines) + pad * 2) + 2
    image = QImage(w, h, QImage.Format_ARGB32_Premultiplied)
    image.fill(0)
    p = QPainter(image)
    p.setRenderHint(QPainter.Antialiasing)
    for i, line in enumerate(lines):
        lw = fm.horizontalAdvance(line)
        x = (w - lw) / 2.0
        y = pad + i * line_h
        if background:
            bg = QColor(0, 0, 0)
            bg.setAlphaF(0.62)
            top = y - (pad * 0.5 if i == 0 else 0)
            bottom = y + line_h + (pad * 0.5 if i == len(lines) - 1 else 0)
            p.fillRect(QRectF(x - pad, top, lw + pad * 2, bottom - top), bg)
        path = QPainterPath()
        path.addText(QPointF(x, y + fm.ascent()), f, line)
        if not background:
            pen = QPen(QColor(0, 0, 0), max(1.0, px * 0.12))
            pen.setJoinStyle(Qt.RoundJoin)
            p.strokePath(path, pen)
        p.fillPath(path, QBrush(QColor(color)))
    p.end()
    arr = np.frombuffer(image.constBits(), np.uint8).reshape(h, image.bytesPerLine() // 4, 4)[:, :w]
    arr = arr.astype(np.float32) / 255.0
    a = arr[..., 3:4]
    rgb = arr[..., 2::-1]  # premultiplied BGRA -> premultiplied RGB
    return rgb.copy(), a.copy()


def overlay(rgb: np.ndarray, seq, frame: int, style: dict | None = None) -> np.ndarray:
    """rgb: uint8 HxWx3. Returns a new array with the subtitle at ``frame`` drawn, or the input unchanged."""
    c = at(seq.captions, frame)
    if c is None or not c["text"].strip():
        return rgb
    st = {**seq.caption_style, **(style or {})}
    h, w = rgb.shape[:2]
    px = max(6, int(round(h * float(st.get("size", 4.5)) / 100.0)))
    cap_rgb, cap_a = _caption_image(w, c["text"].strip(), px, st.get("font", "Arial"), bool(st.get("bold", True)),
                                    st.get("color", "#ffffff"), bool(st.get("background", True)))
    ch = cap_rgb.shape[0]
    centre = int(h * float(st.get("position", 88.0)) / 100.0)
    top = min(max(0, centre - ch // 2), max(0, h - ch))
    bottom = min(h, top + ch)
    out = rgb.copy()
    region = out[top:bottom].astype(np.float32) / 255.0
    n = bottom - top
    region = cap_rgb[:n] + region * (1.0 - cap_a[:n])
    out[top:bottom] = (np.clip(region, 0, 1) * 255.0 + 0.5).astype(np.uint8)
    return out
