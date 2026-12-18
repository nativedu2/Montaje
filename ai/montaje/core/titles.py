"""Animated title templates: ready-made titles built from the ordinary text generator and the clip's own Motion and
Opacity keyframes, so everything a template does stays editable afterwards (and travels in the FCP XML)."""
from __future__ import annotations

from dataclasses import dataclass, field

from . import edit
from .model import Clip, Sequence


@dataclass
class Template:
    key: str
    name: str
    description: str
    seconds: float
    fields: list  # (label, default text); lines of the title
    build: object = field(repr=False, default=None)


def _keys(param, frames_values, interp="ease"):
    param.keys = []
    for f, v in frames_values:
        param.set_key(int(round(f)), float(v), interp)


def _fade(clip: Clip, fps: float, fade_in: float = 0.5, fade_out: float = 0.5):
    d = clip.duration
    i, o = max(1, round(fade_in * fps)), max(1, round(fade_out * fps))
    _keys(clip.fixed("opacity").params["opacity"], [(0, 0), (min(i, d // 2), 100), (max(d - o, d // 2), 100), (d, 0)])


def _lower_third(seq, clip, fps, texts):
    g = clip.generator.params
    g["text"].value = "\n".join(texts)
    for k, v in {"place": "bottom_left", "align": "left", "size": seq.height * 0.05, "bold": True, "box": True,
                 "box_color": "#14161b", "box_opacity": 78.0, "box_padding": seq.height * 0.018, "margin": 7.0}.items():
        g[k].value = v
    slide = max(2, round(0.5 * fps))
    _keys(clip.fixed("motion").params["pos_x"], [(0, -seq.width * 0.35), (slide, 0)])
    _fade(clip, fps, 0.35, 0.4)


def _title_zoom(seq, clip, fps, texts):
    g = clip.generator.params
    g["text"].value = "\n".join(texts)
    for k, v in {"size": seq.height * 0.12, "bold": True, "shadow": True, "shadow_offset": seq.height * 0.006,
                 "tracking": seq.height * 0.004}.items():
        g[k].value = v
    _keys(clip.fixed("motion").params["scale"], [(0, 86), (clip.duration, 100)], "linear")
    _fade(clip, fps, 0.7, 0.6)


def _title_fade(seq, clip, fps, texts):
    g = clip.generator.params
    g["text"].value = "\n".join(texts)
    g["size"].value = seq.height * 0.1
    g["bold"].value = False
    _fade(clip, fps, 1.0, 1.0)


def _typewriter(seq, clip, fps, texts):
    g = clip.generator.params
    text = "\n".join(texts)
    g["text"].value = text
    for k, v in {"place": "bottom", "size": seq.height * 0.055, "bold": False, "box": True, "box_opacity": 65.0,
                 "box_padding": seq.height * 0.015, "font": "Monospace"}.items():
        g[k].value = v
    # About 14 letters a second, at most two thirds of the clip, so it stays readable once complete.
    typing = min(clip.duration * 2 / 3, max(fps * 0.5, len(text) / 14 * fps))
    _keys(g["reveal"], [(0, 0), (typing, 100)], "linear")
    _fade(clip, fps, 0.15, 0.4)


def _pop(seq, clip, fps, texts):
    g = clip.generator.params
    g["text"].value = "\n".join(texts)
    for k, v in {"size": seq.height * 0.085, "bold": True, "box": True, "box_color": "#ffd23f", "box_opacity": 100.0,
                 "color": "#111111", "box_padding": seq.height * 0.02}.items():
        g[k].value = v
    d = clip.duration
    up, settle, out = round(0.22 * fps), round(0.38 * fps), max(1, round(0.25 * fps))
    _keys(clip.fixed("motion").params["scale"], [(0, 0), (up, 115), (settle, 100), (d - out, 100), (d, 0)])


def _credits(seq, clip, fps, texts):
    g = clip.generator.params
    g["text"].value = "\n".join(texts)
    for k, v in {"place": "roll", "size": seq.height * 0.045, "bold": False, "align": "center"}.items():
        g[k].value = v
    _keys(g["roll"], [(0, 0), (clip.duration, 100)], "linear")


TEMPLATES = [
    Template("lower_third", "Rótulo inferior", "Nombre y cargo abajo a la izquierda, entra deslizándose.", 5,
             [("Nombre", "Laura Martín"), ("Cargo", "Directora de fotografía")], _lower_third),
    Template("title_zoom", "Título con acercamiento", "Título grande que aparece y se acerca despacio.", 4,
             [("Título", "EL VIAJE")], _title_zoom),
    Template("title_fade", "Título con fundido", "Texto centrado con fundido de entrada y salida.", 4,
             [("Texto", "Capítulo uno")], _title_fade),
    Template("typewriter", "Máquina de escribir", "El texto aparece letra a letra en la parte inferior.", 5,
             [("Texto", "Madrid, 1987")], _typewriter),
    Template("pop", "Texto destacado", "Caja de color que salta, para redes sociales.", 3,
             [("Texto", "¡NUEVO!")], _pop),
    Template("credits", "Créditos finales", "Rodillo de créditos de abajo arriba.", 12,
             [("Créditos (una línea por renglón)",
               "Dirección\nLaura Martín\n\nMontaje\nPablo Ruiz\n\nMúsica\nAna Gil\n\nGracias por ver")], _credits),
]
BY_KEY = {t.key: t for t in TEMPLATES}


def add_title(seq: Sequence, key: str, at: int, texts: list[str] | None = None, seconds: float | None = None,
              track_index: int | None = None) -> Clip:
    """Places a template as one text clip. Each entry of ``texts`` is a field; a field may span lines."""
    t = BY_KEY[key]
    texts = [x for x in (texts if texts is not None else [d for _, d in t.fields])]
    duration = max(2, int(round((seconds or t.seconds) * seq.fps)))
    clip = edit.add_generator(seq, "text", at, duration, track_index, name=t.name)
    t.build(seq, clip, seq.fps, texts)
    return clip
