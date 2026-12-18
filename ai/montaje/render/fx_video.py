"""Video effects, generators and transitions.

Effects take and return float32 straight-alpha RGBA in [0, 1] (HDR values may exceed 1 until the
final clip). Pixel-based parameters are multiplied by ``ctx.scale`` so preview resolution does not
change how the result looks.
"""
from __future__ import annotations

import json
import math
from functools import lru_cache
from pathlib import Path

import cv2
import numpy as np

from ..core.model import Effect

LUMA = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


class Ctx:
    def __init__(self, scale: float, frame: float, fps: float, media: str | None = None, seconds: float | None = None):
        self.scale = scale
        self.frame = frame  # frame relative to the clip
        self.fps = fps
        self.media = media  # file the clip shows, for effects that analyse it (stabilizer)
        self.seconds = seconds  # position in that file


def hex_rgb(s: str) -> np.ndarray:
    s = (s or "#000000").lstrip("#")
    return np.array([int(s[i:i + 2], 16) / 255.0 for i in (0, 2, 4)], dtype=np.float32)


def luma(rgb):
    return rgb[..., 0] * LUMA[0] + rgb[..., 1] * LUMA[1] + rgb[..., 2] * LUMA[2]


def smooth(a, b, x):
    t = np.clip((x - a) / max(1e-6, b - a), 0, 1)
    return t * t * (3 - 2 * t)


def blur(img, sigma):
    if sigma < 0.3:
        return img
    return cv2.GaussianBlur(img, (0, 0), float(sigma), borderType=cv2.BORDER_REPLICATE)


# ------------------------------------------------------------------ LUTs and curves
@lru_cache(maxsize=16)
def load_cube(path: str):
    size = None
    is_3d = True
    dmin = [0.0, 0.0, 0.0]
    dmax = [1.0, 1.0, 1.0]
    values = []
    for line in Path(path).read_text(encoding="utf-8", errors="ignore").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        head = line.split()
        key = head[0].upper()
        if key == "LUT_3D_SIZE":
            size, is_3d = int(head[1]), True
        elif key == "LUT_1D_SIZE":
            size, is_3d = int(head[1]), False
        elif key == "DOMAIN_MIN":
            dmin = [float(x) for x in head[1:4]]
        elif key == "DOMAIN_MAX":
            dmax = [float(x) for x in head[1:4]]
        elif key == "TITLE":
            continue
        else:
            try:
                values.append([float(x) for x in head[:3]])
            except ValueError:
                continue
    if not size or len(values) < (size ** 3 if is_3d else size):
        raise ValueError(f"LUT no válida: {path}")
    arr = np.array(values, dtype=np.float32)
    arr = arr.reshape(size, size, size, 3) if is_3d else arr[:size]
    return arr, is_3d, np.array(dmin, np.float32), np.array(dmax, np.float32)


def apply_lut(rgb: np.ndarray, path: str, mix: float) -> np.ndarray:
    try:
        lut, is_3d, dmin, dmax = load_cube(path)
    except Exception:
        return rgb
    x = np.clip((rgb - dmin) / np.maximum(dmax - dmin, 1e-6), 0, 1)
    n = lut.shape[0] - 1
    if not is_3d:
        pos = np.linspace(0, 1, n + 1)
        out = np.stack([np.interp(x[..., i], pos, lut[..., i]) for i in range(3)], axis=-1).astype(np.float32)
    else:
        p = x * n
        i0 = np.floor(p).astype(np.int32)
        i1 = np.minimum(i0 + 1, n)
        f = p - i0
        r0, g0, b0 = i0[..., 0], i0[..., 1], i0[..., 2]
        r1, g1, b1 = i1[..., 0], i1[..., 1], i1[..., 2]
        fr, fg, fb = f[..., 0:1], f[..., 1:2], f[..., 2:3]
        # .cube data: red changes fastest, so the array is indexed [blue, green, red].
        c00 = lut[b0, g0, r0] * (1 - fr) + lut[b0, g0, r1] * fr
        c01 = lut[b1, g0, r0] * (1 - fr) + lut[b1, g0, r1] * fr
        c10 = lut[b0, g1, r0] * (1 - fr) + lut[b0, g1, r1] * fr
        c11 = lut[b1, g1, r0] * (1 - fr) + lut[b1, g1, r1] * fr
        c0 = c00 * (1 - fg) + c10 * fg
        c1 = c01 * (1 - fg) + c11 * fg
        out = c0 * (1 - fb) + c1 * fb
    return rgb + (out - rgb) * mix


@lru_cache(maxsize=64)
def curve_table(points_json: str) -> np.ndarray | None:
    """Monotone cubic through the curve's points, sampled to a 1024-entry table."""
    try:
        pts = sorted(json.loads(points_json))
    except Exception:
        return None
    if len(pts) < 2 or pts == [[0, 0], [1, 1]]:
        return None
    from scipy.interpolate import PchipInterpolator
    xs = np.array([p[0] for p in pts], dtype=np.float64)
    ys = np.array([p[1] for p in pts], dtype=np.float64)
    keep = np.concatenate([[True], np.diff(xs) > 1e-6])
    t = np.linspace(0, 1, 1024)
    values = PchipInterpolator(xs[keep], ys[keep], extrapolate=False)(np.clip(t, xs[0], xs[-1]))
    return np.clip(np.nan_to_num(values), 0, 1).astype(np.float32)


def apply_curve(chan: np.ndarray, table: np.ndarray) -> np.ndarray:
    idx = np.clip(chan, 0, 1) * 1023.0
    i0 = idx.astype(np.int32)
    i1 = np.minimum(i0 + 1, 1023)
    f = idx - i0
    return table[i0] * (1 - f) + table[i1] * f


def _vignette(img, amount, mid, feather):
    h, w = img.shape[:2]
    y, x = np.ogrid[:h, :w]
    nx = (x - (w - 1) / 2) / (w / 2)
    ny = (y - (h - 1) / 2) / (h / 2)
    d = np.sqrt(nx * nx + ny * ny).astype(np.float32)
    inner = 0.3 + mid / 100.0 * 1.0
    width = 0.05 + feather / 100.0
    m = smooth(inner, inner + width, d)[..., None]
    if amount >= 0:
        img[..., :3] *= 1 - m * (amount / 100.0)
    else:
        img[..., :3] = img[..., :3] + (1 - img[..., :3]) * m * (-amount / 100.0)
    return img


# ------------------------------------------------------------------ effect functions
def fx_lumetri(img, v, ctx):
    rgb = img[..., :3].copy()
    if v["exposure"]:
        rgb *= 2.0 ** v["exposure"]
    t, tn = v["temperature"] / 100.0, v["tint"] / 100.0
    if t or tn:
        rgb[..., 0] *= 1 + 0.30 * t + 0.08 * tn
        rgb[..., 1] *= 1 - 0.16 * tn
        rgb[..., 2] *= 1 - 0.30 * t + 0.08 * tn
    h, s, w, b = v["highlights"], v["shadows"], v["whites"], v["blacks"]
    if h or s or w or b:
        l = np.clip(luma(rgb), 0, 1)[..., None]
        if h:
            rgb += (h / 100.0) * 0.45 * smooth(0.45, 1.0, l)
        if s:
            rgb += (s / 100.0) * 0.45 * (1 - smooth(0.0, 0.55, l))
        if w:
            rgb += (w / 100.0) * 0.35 * l ** 3
        if b:
            rgb += (b / 100.0) * 0.25 * (1 - l) ** 3
    if v["contrast"]:
        c = 1.0 + v["contrast"] / 100.0 * (1.0 if v["contrast"] > 0 else 0.8)
        rgb = (rgb - 0.5) * c + 0.5
    lift = np.array([v["lift_r"], v["lift_g"], v["lift_b"]], np.float32)
    gamma = np.array([v["gamma_r"], v["gamma_g"], v["gamma_b"]], np.float32)
    gain = np.array([v["gain_r"], v["gain_g"], v["gain_b"]], np.float32)
    if lift.any() or gamma.any() or gain.any():
        x = np.clip(rgb, 0, None)
        x = (x + lift * 0.4 * (1 - np.clip(x, 0, 1))) * (1 + gain * 0.6)
        rgb = np.power(np.clip(x, 1e-5, None), 2.0 ** (-gamma))
    for name, chan in (("curve_m", None), ("curve_r", 0), ("curve_g", 1), ("curve_b", 2)):
        table = curve_table(v[name])
        if table is not None:
            if chan is None:
                rgb = apply_curve(rgb, table)
            else:
                rgb[..., chan] = apply_curve(rgb[..., chan], table)
    if v["lut"]:
        rgb = apply_lut(np.clip(rgb, 0, 1), v["lut"], v["lut_mix"] / 100.0)
    if v["faded"]:
        f = v["faded"] / 100.0 * 0.22
        rgb = rgb * (1 - f) + f
    sat = v["saturation"] / 100.0
    vib = v["vibrance"] / 100.0
    if sat != 1.0 or vib:
        l = luma(rgb)[..., None]
        k = sat
        if vib:
            chroma = (rgb.max(axis=-1, keepdims=True) - rgb.min(axis=-1, keepdims=True))
            k = sat * (1 + vib * (1 - np.clip(chroma, 0, 1)))
        rgb = l + (rgb - l) * k
    if v["sharpen"]:
        rgb = rgb + (rgb - blur(rgb, 1.2 * max(ctx.scale, 0.5))) * (v["sharpen"] / 100.0 * 1.5)
    out = img.copy()
    out[..., :3] = rgb
    if v["vig_amount"]:
        out = _vignette(out, v["vig_amount"], v["vig_mid"], v["vig_feather"])
    return out


def fx_brightness_contrast(img, v, ctx):
    rgb = img[..., :3] + v["brightness"] / 100.0 * 0.5
    c = v["contrast"]
    if c:
        rgb = (rgb - 0.5) * (1 + c / 100.0) + 0.5
    return np.dstack([rgb, img[..., 3]])


def fx_hue_sat(img, v, ctx):
    rgb = np.clip(img[..., :3], 0, 1).astype(np.float32)
    if v["hue"] or v["saturation"] != 100:
        hsv = cv2.cvtColor(rgb, cv2.COLOR_RGB2HSV)
        hsv[..., 0] = (hsv[..., 0] + v["hue"]) % 360
        hsv[..., 1] = np.clip(hsv[..., 1] * v["saturation"] / 100.0, 0, 1)
        rgb = cv2.cvtColor(hsv, cv2.COLOR_HSV2RGB)
    if v["lightness"]:
        l = v["lightness"] / 100.0
        rgb = rgb * (1 - l) + l if l > 0 else rgb * (1 + l)
    return np.dstack([rgb, img[..., 3]])


def fx_levels(img, v, ctx):
    lo, hi = v["black"] / 255.0, max(v["white"], v["black"] + 1) / 255.0
    x = np.clip((img[..., :3] - lo) / (hi - lo), 0, 1)
    return np.dstack([np.power(x, 1.0 / max(v["gamma"], 0.01)), img[..., 3]])


def fx_black_white(img, v, ctx):
    a = v["amount"] / 100.0
    l = luma(img)[..., None]
    return np.dstack([img[..., :3] * (1 - a) + l * a, img[..., 3]])


def fx_tint(img, v, ctx):
    a = v["amount"] / 100.0
    l = np.clip(luma(img), 0, 1)[..., None]
    tinted = hex_rgb(v["black"]) * (1 - l) + hex_rgb(v["white"]) * l
    return np.dstack([img[..., :3] * (1 - a) + tinted * a, img[..., 3]])


def fx_invert(img, v, ctx):
    a = v["amount"] / 100.0
    return np.dstack([img[..., :3] * (1 - a) + (1 - img[..., :3]) * a, img[..., 3]])


def fx_posterize(img, v, ctx):
    n = max(2, int(v["levels"]))
    return np.dstack([np.round(np.clip(img[..., :3], 0, 1) * (n - 1)) / (n - 1), img[..., 3]])


def fx_threshold(img, v, ctx):
    t = (luma(img) >= v["level"] / 255.0).astype(np.float32)
    return np.dstack([t, t, t, img[..., 3]])


def fx_gaussian_blur(img, v, ctx):
    r = v["radius"] * ctx.scale
    if r <= 0:
        return img
    # Blur premultiplied so transparent edges do not bring in black fringes.
    a = img[..., 3:4]
    pm = np.dstack([img[..., :3] * a, a])
    pm = blur(pm, r / 2.0)
    pa = np.clip(pm[..., 3:4], 1e-5, 1)
    return np.dstack([pm[..., :3] / pa, pm[..., 3]])


def fx_directional_blur(img, v, ctx):
    n = int(v["length"] * ctx.scale)
    if n < 2:
        return img
    size = n | 1
    kernel = np.zeros((size, size), np.float32)
    c = size // 2
    ang = math.radians(v["angle"])
    dx, dy = math.cos(ang), math.sin(ang)
    for i in range(-c, c + 1):
        kernel[int(round(c + dy * i)), int(round(c + dx * i))] = 1
    kernel /= kernel.sum()
    return cv2.filter2D(img, -1, kernel, borderType=cv2.BORDER_REPLICATE)


def fx_sharpen(img, v, ctx):
    rgb = img[..., :3]
    return np.dstack([rgb + (rgb - blur(rgb, 1.5 * max(ctx.scale, 0.5))) * v["amount"] / 100.0, img[..., 3]])


def fx_crop(img, v, ctx):
    h, w = img.shape[:2]
    y, x = np.ogrid[:h, :w]
    l, r = v["left"] / 100.0 * w, w - v["right"] / 100.0 * w
    t, b = v["top"] / 100.0 * h, h - v["bottom"] / 100.0 * h
    f = max(0.5, v["feather"] * ctx.scale)
    mx = np.clip((x + 0.5 - l) / f, 0, 1) * np.clip((r - x - 0.5) / f, 0, 1)
    my = np.clip((y + 0.5 - t) / f, 0, 1) * np.clip((b - y - 0.5) / f, 0, 1)
    out = img.copy()
    out[..., 3] *= (mx * my).astype(np.float32)
    return out


def fx_flip_h(img, v, ctx):
    return img[:, ::-1].copy()


def fx_flip_v(img, v, ctx):
    return img[::-1].copy()


def fx_corner_pin(img, v, ctx):
    h, w = img.shape[:2]
    src = np.float32([[0, 0], [w, 0], [0, h], [w, h]])
    dst = np.float32([[v["tl_x"] * w / 100, v["tl_y"] * h / 100], [v["tr_x"] * w / 100, v["tr_y"] * h / 100],
                      [v["bl_x"] * w / 100, v["bl_y"] * h / 100], [v["br_x"] * w / 100, v["br_y"] * h / 100]])
    if np.allclose(src, dst):
        return img
    m = cv2.getPerspectiveTransform(src, dst)
    a = img[..., 3:4]
    pm = np.dstack([img[..., :3] * a, a])
    out = cv2.warpPerspective(pm, m, (w, h), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=0)
    pa = np.clip(out[..., 3:4], 1e-5, 1)
    return np.dstack([out[..., :3] / pa, out[..., 3]])


def fx_wave(img, v, ctx):
    h, w = img.shape[:2]
    amp = v["amplitude"] * ctx.scale
    if amp <= 0:
        return img
    lam = max(1.0, v["wavelength"] * ctx.scale)
    phase = ctx.frame / max(ctx.fps, 1) * v["speed"] * 2 * math.pi
    xs, ys = np.meshgrid(np.arange(w, dtype=np.float32), np.arange(h, dtype=np.float32))
    my = ys + amp * np.sin(2 * np.pi * xs / lam + phase).astype(np.float32)
    return cv2.remap(img, xs, my, cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)


def fx_mosaic(img, v, ctx):
    s = max(1.0, v["size"] * ctx.scale)
    h, w = img.shape[:2]
    small = cv2.resize(img, (max(1, int(w / s)), max(1, int(h / s))), interpolation=cv2.INTER_AREA)
    return cv2.resize(small, (w, h), interpolation=cv2.INTER_NEAREST)


def fx_glow(img, v, ctx):
    rgb = img[..., :3]
    t = v["threshold"] / 100.0
    bright = rgb * smooth(t, min(1.0, t + 0.2), luma(rgb))[..., None]
    return np.dstack([rgb + blur(bright, v["radius"] * ctx.scale / 2.0) * v["intensity"] / 100.0, img[..., 3]])


def fx_find_edges(img, v, ctx):
    l = np.clip(luma(img), 0, 1).astype(np.float32)
    gx = cv2.Sobel(l, cv2.CV_32F, 1, 0, ksize=3)
    gy = cv2.Sobel(l, cv2.CV_32F, 0, 1, ksize=3)
    e = np.clip(np.sqrt(gx * gx + gy * gy), 0, 1)[..., None]
    m = v["mix"] / 100.0
    return np.dstack([img[..., :3] * (1 - m) + e * m, img[..., 3]])


def fx_noise(img, v, ctx):
    h, w = img.shape[:2]
    # Seeded per frame so a re-render of the same frame is identical.
    rng = np.random.default_rng(int(ctx.frame) & 0xFFFFFFFF)
    n = rng.standard_normal((h, w, 1), dtype=np.float32) * v["amount"] / 100.0 * 0.5
    return np.dstack([img[..., :3] + n, img[..., 3]])


def fx_vignette(img, v, ctx):
    return _vignette(img.copy(), v["amount"], v["mid"], v["feather"])


def fx_drop_shadow(img, v, ctx):
    a = img[..., 3]
    if a.min() > 0.999:
        return img  # Nothing outside an opaque rectangle to cast the shadow onto.
    ang = math.radians(v["angle"])
    d = v["distance"] * ctx.scale
    m = np.float32([[1, 0, -math.cos(ang) * d * -1], [0, 1, math.sin(ang) * d]])
    h, w = a.shape
    sh = cv2.warpAffine(a, m, (w, h), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=0)
    sh = blur(sh, v["softness"] * ctx.scale / 2.0) * v["opacity"] / 100.0
    color = hex_rgb(v["color"])
    oa = a + sh * (1 - a)
    pm = img[..., :3] * a[..., None] + color * (sh * (1 - a))[..., None]
    return np.dstack([pm / np.clip(oa, 1e-5, 1)[..., None], oa])


def fx_chroma_key(img, v, ctx):
    key = hex_rgb(v["key"])
    rgb = np.clip(img[..., :3], 0, 1).astype(np.float32)
    ycc = cv2.cvtColor(rgb, cv2.COLOR_RGB2YCrCb)
    k = cv2.cvtColor(key.reshape(1, 1, 3), cv2.COLOR_RGB2YCrCb)[0, 0]
    dist = np.sqrt((ycc[..., 1] - k[1]) ** 2 + (ycc[..., 2] - k[2]) ** 2)
    tol = v["tolerance"] / 100.0 * 0.5
    soft = max(1e-3, v["softness"] / 100.0 * 0.5)
    alpha = smooth(tol, tol + soft, dist)
    out = img.copy()
    out[..., 3] = img[..., 3] * alpha
    spill = v["spill"] / 100.0
    if spill:
        dominant = int(np.argmax(key))
        others = [i for i in range(3) if i != dominant]
        limit = rgb[..., others].max(axis=-1)
        excess = np.clip(rgb[..., dominant] - limit, 0, None)
        out[..., dominant] = rgb[..., dominant] - excess * spill
    return out


def fx_luma_key(img, v, ctx):
    l = luma(img)
    t = v["threshold"] / 100.0
    alpha = smooth(t, t + max(1e-3, v["softness"] / 100.0), l)
    if v["invert"]:
        alpha = 1 - alpha
    out = img.copy()
    out[..., 3] = img[..., 3] * alpha
    return out


def region_mask(h: int, w: int, v) -> np.ndarray:
    """Soft 0..1 mask of an ellipse or rectangle given in % of the picture (centre, size, rotation, feather)."""
    m = np.zeros((h, w), np.uint8)
    cx, cy = v["cx"] / 100 * w, v["cy"] / 100 * h
    rw, rh = max(0.5, v["w"] / 100 * w / 2), max(0.5, v["h"] / 100 * h / 2)
    if v["shape"] == "rect":
        box = cv2.boxPoints(((cx, cy), (rw * 2, rh * 2), float(v["rotation"])))
        cv2.fillPoly(m, [np.round(box * 16).astype(np.int32)], 255, cv2.LINE_AA, shift=4)
    else:
        cv2.ellipse(m, (int(round(cx * 16)), int(round(cy * 16))), (int(round(rw * 16)), int(round(rh * 16))),
                    float(v["rotation"]), 0, 360, 255, -1, cv2.LINE_AA, shift=4)
    out = m.astype(np.float32) / 255.0
    sigma = v["feather"] / 100 * min(w, h) / 2
    if sigma > 0.3:
        out = cv2.GaussianBlur(out, (0, 0), sigma)
    return out


def fx_mask(img, v, ctx):
    h, w = img.shape[:2]
    m = region_mask(h, w, v)
    if v["invert"]:
        m = 1.0 - m
    keep = np.clip(1.0 - (1.0 - m) * (v["opacity"] / 100.0), 0.0, 1.0)
    out = img.copy()
    out[..., 3] = img[..., 3] * keep
    return out


def fx_hide_area(img, v, ctx):
    h, w = img.shape[:2]
    m = region_mask(h, w, v)[..., None]
    if not m.any():
        return img
    if v["mode"] == "black":
        hidden = np.zeros_like(img)
        hidden[..., 3] = img[..., 3]
    elif v["mode"] == "pixelate":
        hidden = fx_mosaic(img, {"size": v["amount"]}, ctx)
    else:
        hidden = fx_gaussian_blur(img, {"radius": v["amount"]}, ctx)
    return img * (1.0 - m) + hidden * m


def fx_stabilize(img, v, ctx):
    if not ctx.media or ctx.seconds is None:
        return img
    from . import stabilize
    data = stabilize.load(ctx.media)
    if data is None:
        return img  # not analysed yet: shown as it is until the analysis finishes
    dx, dy, da = stabilize.correction(data, ctx.seconds, max(1, int(v["smooth"])))
    k = img.shape[1] / max(1, data["width"])  # analysis offsets are in the file's pixels
    return stabilize.warp(img, dx * k, dy * k, da, max(1.0, v["zoom"] / 100.0))


VIDEO_FX = {name[3:]: fn for name, fn in list(globals().items()) if name.startswith("fx_")}


def apply_effect(img: np.ndarray, effect: Effect, ctx: Ctx) -> np.ndarray:
    fn = VIDEO_FX.get(effect.type)
    if fn is None:
        return img
    values = {k: p.at(ctx.frame) for k, p in effect.params.items()}
    return fn(img.astype(np.float32, copy=False), values, ctx).astype(np.float32, copy=False)


# ------------------------------------------------------------------ generators
@lru_cache(maxsize=48)
def _visible(text: str, reveal: float) -> int:
    """How many characters a typewriter reveal shows (line breaks don't count as letters)."""
    letters = len(text.replace("\n", ""))
    return max(0, min(letters, int(round(letters * float(reveal) / 100.0))))


def _text_image(key) -> np.ndarray:
    from PySide6.QtCore import QPointF, QRectF, Qt
    from PySide6.QtGui import QBrush, QColor, QFont, QFontMetricsF, QImage, QPainter, QPainterPath, QPen
    (w, h, text, font_name, size, bold, italic, align, tracking, color, stroke_color, stroke, shadow,
     shadow_color, shadow_off, box, box_color, box_op, box_pad, place, margin, visible, roll) = key
    image = QImage(w, h, QImage.Format_ARGB32_Premultiplied)
    image.fill(0)
    font = QFont(font_name)
    font.setPixelSize(max(1, int(round(size))))
    font.setBold(bold)
    font.setItalic(italic)
    if tracking:
        font.setLetterSpacing(QFont.AbsoluteSpacing, tracking)
    fm = QFontMetricsF(font)
    lines = text.split("\n") if text else [""]
    widths = [fm.horizontalAdvance(line) for line in lines]  # the full text, so a typewriter reveal doesn't shift
    block_w = max(widths) if widths else 0.0
    line_h = fm.lineSpacing()
    block_h = line_h * len(lines)
    mx, my = w * margin / 100.0 + box_pad, h * margin / 100.0 + box_pad
    if place == "roll":  # 0 %: the block's top at the bottom edge; 100 %: its bottom at the top edge
        top = h - (h + block_h) * roll / 100.0
    elif place.startswith("bottom"):
        top = h - my - block_h
    elif place.startswith("top"):
        top = my
    else:
        top = (h - block_h) / 2.0
    if place.endswith("_left"):
        left = mx
    elif place.endswith("_right"):
        left = w - mx - block_w
    else:
        left = (w - block_w) / 2.0
    path = QPainterPath()
    remaining = visible
    for i, line in enumerate(lines):
        shown = line[:max(0, remaining)]
        remaining -= len(line)
        if align == "left":
            x = left
        elif align == "right":
            x = left + block_w - widths[i]
        else:
            x = left + (block_w - widths[i]) / 2.0
        if shown:
            path.addText(QPointF(x, top + i * line_h + fm.ascent()), font, shown)
    p = QPainter(image)
    p.setRenderHint(QPainter.Antialiasing)
    if box:
        c = QColor(box_color)
        c.setAlphaF(box_op)
        p.fillRect(QRectF(left - box_pad, top - box_pad, block_w + box_pad * 2, block_h + box_pad * 2), c)
    if shadow:
        p.fillPath(path.translated(shadow_off, shadow_off), QBrush(QColor(shadow_color)))
    if stroke > 0:
        pen = QPen(QColor(stroke_color), stroke * 2)
        pen.setJoinStyle(Qt.RoundJoin)
        p.strokePath(path, pen)
    p.fillPath(path, QBrush(QColor(color)))
    p.end()
    ptr = image.constBits()
    # Little-endian ARGB32 is BGRA in memory; premultiplied, so divide alpha back out below.
    arr = np.frombuffer(ptr, np.uint8).reshape(h, image.bytesPerLine() // 4, 4)[:, :w].astype(np.float32) / 255.0
    a = arr[..., 3:4]
    rgb = arr[..., 2::-1] / np.clip(a, 1e-5, 1)
    out = np.dstack([rgb, a])
    out.setflags(write=False)
    return out


def _bars(w, h):
    colors = np.array([[.75, .75, .75], [.75, .75, 0], [0, .75, .75], [0, .75, 0],
                       [.75, 0, .75], [.75, 0, 0], [0, 0, .75]], np.float32)
    idx = np.minimum((np.arange(w) * 7) // w, 6)
    img = np.zeros((h, w, 4), np.float32)
    img[..., :3] = colors[idx]
    img[..., 3] = 1
    return img


def generate(effect: Effect, w: int, h: int, ctx: Ctx) -> np.ndarray:
    t = effect.type
    at = lambda name: effect.params[name].at(ctx.frame)
    if t == "text":
        s = ctx.scale
        key = (w, h, at("text"), at("font"), round(at("size") * s, 2), bool(at("bold")), bool(at("italic")),
               at("align"), round(at("tracking") * s, 2), at("color"), at("stroke_color"), round(at("stroke") * s, 2),
               bool(at("shadow")), at("shadow_color"), round(at("shadow_offset") * s, 2), bool(at("box")),
               at("box_color"), at("box_opacity") / 100.0, round(at("box_padding") * s, 2),
               at("place"), float(at("margin")), _visible(at("text"), at("reveal")), round(float(at("roll")), 3))
        return _text_image(key)
    if t == "color_matte":
        img = np.ones((h, w, 4), np.float32)
        img[..., :3] = hex_rgb(at("color"))
        return img
    if t == "gradient":
        ang = math.radians(at("angle"))
        y, x = np.mgrid[0:h, 0:w].astype(np.float32)
        dx, dy = math.cos(ang), math.sin(ang)
        d = x * dx + y * dy
        lo, hi = d.min(), d.max()
        k = ((d - lo) / max(hi - lo, 1e-6))[..., None]
        img = np.ones((h, w, 4), np.float32)
        img[..., :3] = hex_rgb(at("start")) * (1 - k) + hex_rgb(at("end")) * k
        return img
    if t == "bars":
        return _bars(w, h)
    img = np.zeros((h, w, 4), np.float32)
    return img


# ------------------------------------------------------------------ transitions (premultiplied RGBA)
def _mask_wipe(w, h, p, direction, soft=0.0):
    if direction in ("left", "right"):
        x = (np.arange(w, dtype=np.float32) + 0.5) / w
        d = x if direction == "left" else 1 - x
        return (d < p).astype(np.float32)[None, :, None]
    y = (np.arange(h, dtype=np.float32) + 0.5) / h
    d = y if direction == "up" else 1 - y
    return (d < p).astype(np.float32)[:, None, None]


def _translate(img, dx, dy):
    m = np.float32([[1, 0, dx], [0, 1, dy]])
    return cv2.warpAffine(img, m, (img.shape[1], img.shape[0]), flags=cv2.INTER_LINEAR,
                          borderMode=cv2.BORDER_CONSTANT, borderValue=0)


@lru_cache(maxsize=8)
def _grid(w: int, h: int):
    """Normalised pixel-centre coordinates, shared because transitions ask for them every frame."""
    x = (np.arange(w, dtype=np.float32) + 0.5) / w
    y = (np.arange(h, dtype=np.float32) + 0.5) / h
    xx, yy = np.meshgrid(x, y)
    xx.setflags(write=False)
    yy.setflags(write=False)
    return xx, yy


@lru_cache(maxsize=8)
def _noise(w: int, h: int, cols: int, rows: int) -> np.ndarray:
    grid = np.random.default_rng(1234).random((rows, cols), dtype=np.float32)
    return cv2.resize(grid, (w, h), interpolation=cv2.INTER_NEAREST)


def _reveal(a, b, mask):
    """Shows B wherever the mask is on. Boolean or 0-1 float."""
    m = mask.astype(np.float32)[..., None]
    return a * (1 - m) + b * m


def _axis(direction, xx, yy):
    """Distance along the direction of travel, 0 where the transition starts."""
    return {"left": xx, "right": 1 - xx, "up": yy, "down": 1 - yy}[direction]


def _fast_blur(img, sigma):
    """Large blurs run at low resolution: the result looks the same and is far quicker."""
    if sigma < 0.3:
        return img
    h, w = img.shape[:2]
    k = max(1, int(sigma / 4))
    if k == 1:
        return cv2.GaussianBlur(img, (0, 0), float(sigma), borderType=cv2.BORDER_REPLICATE)
    small = cv2.resize(img, (max(1, w // k), max(1, h // k)), interpolation=cv2.INTER_AREA)
    small = cv2.GaussianBlur(small, (0, 0), float(sigma) / k, borderType=cv2.BORDER_REPLICATE)
    return cv2.resize(small, (w, h), interpolation=cv2.INTER_LINEAR)


def _scaled(img, sx, sy=None, angle=0.0):
    """Scales and rotates around the centre, on a canvas of the same size."""
    sy = sx if sy is None else sy
    h, w = img.shape[:2]
    if sx <= 1e-3 or sy <= 1e-3:
        return np.zeros_like(img)
    th = math.radians(angle)
    c, s = math.cos(th), math.sin(th)
    cx, cy = w / 2.0, h / 2.0
    m = np.float32([[c * sx, -s * sy, cx - (c * sx * cx - s * sy * cy)],
                    [s * sx, c * sy, cy - (s * sx * cx + c * sy * cy)]])
    return cv2.warpAffine(img, m, (w, h), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=0)


def _over(top, bottom):
    return top + bottom * (1 - top[..., 3:4])


def _quad(img, left, right, top_left, bottom_left, top_right, bottom_right):
    """Maps the image into a trapezoid: the columns at x=left and x=right with their own heights."""
    h, w = img.shape[:2]
    if right - left < 0.5:
        return np.zeros_like(img)
    src = np.float32([[0, 0], [w, 0], [0, h], [w, h]])
    dst = np.float32([[left, top_left], [right, top_right], [left, bottom_left], [right, bottom_right]])
    return cv2.warpPerspective(img, cv2.getPerspectiveTransform(src, dst), (w, h), flags=cv2.INTER_LINEAR,
                               borderMode=cv2.BORDER_CONSTANT, borderValue=0)


def _oriented(fn, a, b, p, direction):
    """Writes a transition once, moving from right to left, and reuses it for the other directions."""
    if direction == "left":
        return fn(a, b, p)
    if direction == "right":
        return fn(a[:, ::-1].copy(), b[:, ::-1].copy(), p)[:, ::-1].copy()
    ta, tb = np.transpose(a, (1, 0, 2)).copy(), np.transpose(b, (1, 0, 2)).copy()
    if direction == "up":
        return np.transpose(fn(ta, tb, p), (1, 0, 2)).copy()
    return np.transpose(fn(ta[:, ::-1].copy(), tb[:, ::-1].copy(), p)[:, ::-1], (1, 0, 2)).copy()


def _tr_split(a, b, p):
    h, w = a.shape[:2]
    half = w // 2
    left = a.copy()
    left[:, half:] = 0
    right = a.copy()
    right[:, :half] = 0
    return _over(_translate(left, -half * p, 0) + _translate(right, (w - half) * p, 0), b)


def _tr_squeeze(a, b, p):
    h, w = a.shape[:2]
    wa = int(round(w * (1 - p)))
    out = np.zeros_like(a)
    if wa > 0:
        out[:, :wa] = cv2.resize(a, (wa, h), interpolation=cv2.INTER_AREA)
    if w - wa > 0:
        out[:, wa:] = cv2.resize(b, (w - wa, h), interpolation=cv2.INTER_AREA)
    return out


def _tr_whip(a, b, p):
    h, w = a.shape[:2]
    # Eased so the camera accelerates into the move and settles at the end.
    e = p * p * (3 - 2 * p)
    out = _over(_translate(a, -w * e, 0), _translate(b, w * (1 - e), 0))
    size = int(math.sin(math.pi * p) * w * 0.25)
    return cv2.blur(out, (size | 1, 1), borderType=cv2.BORDER_REPLICATE) if size >= 3 else out


def _tr_cube(a, b, p):
    h, w = a.shape[:2]
    th = p * math.pi / 2
    width_a, width_b = w * math.cos(th), w * math.sin(th)
    # Both faces fill the frame; the shared edge is the part nearest the viewer.
    total = width_a + width_b
    edge = width_a / total * w
    shrink = 0.22 * math.sin(th * 2)
    far_a = h * shrink * math.sin(th)
    far_b = h * shrink * math.cos(th)
    fa = _quad(a, 0, edge, far_a, h - far_a, 0, h)
    fb = _quad(b, edge, w, 0, h, far_b, h - far_b)
    return fa + fb * (1 - fa[..., 3:4])


def _tr_flip(a, b, p):
    h, w = a.shape[:2]
    first = p < 0.5
    img = a if first else b
    width = w * abs(math.cos(p * math.pi))
    tilt = h * 0.12 * math.sin(p * math.pi)
    left = (w - width) / 2
    # The near edge grows and the far one shrinks; they swap sides halfway through.
    near, far = (-tilt, tilt) if first else (tilt, -tilt)
    return _quad(img, left, left + width, near, h - near, far, h - far)


def _tr_peel(a, b, p):
    h, w = a.shape[:2]
    line = int(round(w * (1 - p)))
    fold = int(w * 0.14 * math.sin(math.pi * min(1.0, p * 1.0)))
    out = b.copy()
    if line > 0:
        out[:, :line] = a[:, :line]
    if fold > 0 and line < w:
        end = min(w, line + fold)
        # The turned page: mirrored around the fold line and lightened, as its back catches light.
        source = np.clip(2 * line - np.arange(line, end) - 1, 0, w - 1)
        back = a[:, source].copy()
        back[..., :3] = back[..., :3] * 0.65 + back[..., 3:4] * 0.3
        shade = np.linspace(1.0, 0.75, end - line, dtype=np.float32)[None, :, None]
        back[..., :3] *= shade
        out[:, line:end] = back
    return out


def transition_extra(type_, a, b, p, direction):
    """Returns the frame for the transitions added to the first set, or None for an unknown name."""
    h, w = a.shape[:2]
    xx, yy = _grid(w, h)
    if type_ == "non_additive_dissolve":
        return np.maximum(a * (1 - p), b * p)
    if type_ == "luma_dissolve":
        la = np.clip(luma(a), 0, 1)
        return _reveal(a, b, np.clip((p * 1.25 - (1 - la)) / 0.25, 0, 1))
    if type_ == "dither_dissolve":
        return _reveal(a, b, _noise(w, h, w, h) <= p)
    if type_ == "blur_dissolve":
        s = math.sin(math.pi * p) * w * 0.02
        return _fast_blur(a, s) * (1 - p) + _fast_blur(b, s) * p
    if type_ == "soft_wipe":
        return _reveal(a, b, np.clip((p * 1.2 - _axis(direction, xx, yy)) / 0.2, 0, 1))
    if type_ == "diagonal_wipe":
        u = {"left": xx + yy, "right": 2 - xx - yy, "up": xx + 1 - yy, "down": 1 - xx + yy}[direction] / 2
        return _reveal(a, b, np.clip((p * 1.1 - u) / 0.1, 0, 1))
    if type_ == "barn_doors":
        u = np.abs(xx - 0.5) * 2 if direction in ("left", "right") else np.abs(yy - 0.5) * 2
        return _reveal(a, b, u <= p)
    if type_ == "inset":
        ux = xx if direction in ("left", "up") else 1 - xx
        uy = yy if direction in ("left", "right") else 1 - yy
        return _reveal(a, b, np.maximum(ux, uy) <= p)
    if type_ == "venetian":
        u = {"left": xx, "right": 1 - xx, "up": yy, "down": 1 - yy}[direction]
        return _reveal(a, b, np.mod(u * 10, 1.0) <= p)
    if type_ == "band_wipe":
        along, across = (xx, yy) if direction in ("left", "right") else (yy, xx)
        odd = np.floor(across * 8).astype(np.int32) % 2 == 1
        start_low = odd if direction in ("right", "down") else ~odd
        return _reveal(a, b, np.where(start_low, along, 1 - along) <= p)
    if type_ == "checker":
        odd = (np.floor(xx * 8) + np.floor(yy * 6)).astype(np.int32) % 2
        return _reveal(a, b, np.mod(xx * 8, 1.0) <= np.clip(p * 2 - odd, 0, 1))
    if type_ == "zigzag":
        rows = 6
        row = np.minimum(np.floor(yy * rows), rows - 1)
        along = np.where(row.astype(np.int32) % 2 == 0, xx, 1 - xx)
        return _reveal(a, b, (row + along) / rows <= p)
    if type_ == "random_blocks":
        return _reveal(a, b, _noise(w, h, 24, 14) <= p)
    if type_ == "iris_diamond":
        return _reveal(a, b, np.abs(xx - 0.5) + np.abs(yy - 0.5) <= p)
    if type_ == "iris_cross":
        return _reveal(a, b, np.minimum(np.abs(xx - 0.5), np.abs(yy - 0.5)) * 2 <= p)
    if type_ == "iris_star":
        dx, dy = (xx - 0.5) * w / h, yy - 0.5
        r = np.hypot(dx, dy)
        ang = np.arctan2(dy, dx) + np.pi / 2
        arm = 0.62 + 0.38 * np.cos(ang * 5)
        d = r / arm
        return _reveal(a, b, d <= p * float(d.max()))
    if type_ == "split":
        return _oriented(_tr_split, a, b, p, direction)
    if type_ == "squeeze":
        return _oriented(_tr_squeeze, a, b, p, direction)
    if type_ == "whip_pan":
        return _oriented(_tr_whip, a, b, p, direction)
    if type_ == "cube_spin":
        return _oriented(_tr_cube, a, b, p, direction)
    if type_ == "flip":
        return _oriented(_tr_flip, a, b, p, direction)
    if type_ == "page_peel":
        return _oriented(_tr_peel, a, b, p, direction)
    if type_ == "cross_zoom":
        k = float(np.clip((p - 0.35) / 0.3, 0, 1))
        k = k * k * (3 - 2 * k)
        amount = 0.9 * math.sin(math.pi * p)
        steps = 5
        # Averaging several zoom levels gives the radial streaks of a fast zoom.
        fa = sum(_scaled(a, 1 + p * 1.5 + amount * i / steps) for i in range(steps)) / steps
        fb = sum(_scaled(b, 1 + (1 - p) * 1.5 + amount * i / steps) for i in range(steps)) / steps
        return fa * (1 - k) + fb * k
    if type_ == "zoom":
        return _over(_scaled(b, p), a)
    if type_ == "spin":
        return _over(_scaled(a, 1 - p, angle=p * 270.0), b)
    if type_ == "pixelate":
        size = 1.0 + math.sin(math.pi * p) * w / 18.0
        k = float(np.clip((p - 0.4) / 0.2, 0, 1))
        mixed = a * (1 - k) + b * k
        if size < 1.5:
            return mixed
        small = cv2.resize(mixed, (max(1, int(w / size)), max(1, int(h / size))), interpolation=cv2.INTER_AREA)
        return cv2.resize(small, (w, h), interpolation=cv2.INTER_NEAREST)
    if type_ == "flash":
        level = (1 - abs(2 * p - 1)) ** 2
        base = (a if p < 0.5 else b) * (1 - level)
        base[..., :3] += level
        base[..., 3] += level
        return base
    if type_ == "glitch":
        rng = np.random.default_rng(int(p * 40))
        strength = math.sin(math.pi * p)
        rows = np.repeat(rng.integers(0, max(1, h // 18), 24), h // 24 + 1)[:h]
        bands = np.cumsum(rows > max(1, h // 36))[:h] % 7
        chosen = rng.random(8)[bands] <= p
        src = np.where(chosen[:, None, None], b, a)
        shift = (rng.normal(0, 1, 8)[bands] * w * 0.08 * strength).astype(np.int32)
        cols = (np.arange(w)[None, :] + shift[:, None]) % w
        out = src[np.arange(h)[:, None], cols]
        split = int(strength * w * 0.012)
        if split:
            out = out.copy()
            out[..., 0] = np.roll(out[..., 0], split, axis=1)
            out[..., 2] = np.roll(out[..., 2], -split, axis=1)
        return out
    return None


def transition(type_: str, a: np.ndarray, b: np.ndarray, p: float, direction: str = "left") -> np.ndarray:
    h, w = a.shape[:2]
    if type_ == "cross_dissolve":
        return a * (1 - p) + b * p
    if type_ == "film_dissolve":
        g = 2.2
        la, lb = np.power(np.clip(a, 0, None), g), np.power(np.clip(b, 0, None), g)
        return np.power(la * (1 - p) + lb * p, 1 / g)
    if type_ == "additive_dissolve":
        return np.clip(a * min(1.0, 2 * (1 - p)) + b * min(1.0, 2 * p), 0, 1)
    if type_ in ("dip_black", "dip_white"):
        fill = np.zeros_like(a)
        fill[..., 3] = 1
        if type_ == "dip_white":
            fill[..., :3] = 1
        if p < 0.5:
            k = p * 2
            return a * (1 - k) + fill * k
        k = (p - 0.5) * 2
        return fill * (1 - k) + b * k
    if type_ == "wipe":
        m = _mask_wipe(w, h, p, direction)
        return a * (1 - m) + b * m
    if type_ in ("push", "slide"):
        sign = {"left": (1, 0), "right": (-1, 0), "up": (0, 1), "down": (0, -1)}[direction]
        # "left" = from the left: B enters from the left side.
        bx, by = -sign[0] * w * (1 - p), -sign[1] * h * (1 - p)
        bb = _translate(b, bx, by)
        if type_ == "push":
            aa = _translate(a, sign[0] * w * p, sign[1] * h * p)
        else:
            aa = a
        ba = bb[..., 3:4]
        return bb + aa * (1 - ba)
    if type_ == "iris_round":
        y, x = np.ogrid[:h, :w]
        d = np.sqrt((x - (w - 1) / 2) ** 2 + (y - (h - 1) / 2) ** 2) / math.hypot(w / 2, h / 2)
        m = (d <= p).astype(np.float32)[..., None]
        return a * (1 - m) + b * m
    if type_ == "iris_box":
        y, x = np.ogrid[:h, :w]
        d = np.maximum(np.abs(x - (w - 1) / 2) / (w / 2), np.abs(y - (h - 1) / 2) / (h / 2))
        m = (d <= p).astype(np.float32)[..., None]
        return a * (1 - m) + b * m
    if type_ == "clock_wipe":
        y, x = np.mgrid[0:h, 0:w].astype(np.float32)
        ang = (np.arctan2(x - (w - 1) / 2, -(y - (h - 1) / 2)) / (2 * np.pi)) % 1.0
        m = (ang < p).astype(np.float32)[..., None]
        return a * (1 - m) + b * m
    extra = transition_extra(type_, a, b, p, direction)
    return extra if extra is not None else a * (1 - p) + b * p
