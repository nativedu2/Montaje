"""Final Cut Pro 7 XML (xmeml) import and export: the exchange format Premiere Pro reads and writes.

Clip positions, source ranges, tracks, links, markers, cuts, cross dissolves, audio crossfades,
scale, rotation, position, opacity, audio level and pan travel through it. Anything without an
equivalent is not silently dropped: each export/import returns a list of warnings.
"""
from __future__ import annotations

import uuid
import xml.etree.ElementTree as ET
from math import ceil
from pathlib import Path
from urllib.parse import quote, unquote, urlparse

from ..core import edit
from ..core.model import (UNLIMITED, Clip, Effect, MediaItem, Param, Project, Sequence, Track, Transition,
                          new_id)
from ..core.schema import AUDIO_TRANSITIONS, BLEND_KEYS, VIDEO_TRANSITIONS

DISSOLVES = {"cross_dissolve", "film_dissolve", "additive_dissolve", "dip_black", "dip_white"}
VIDEO_TRANSITION_XML = {
    "cross_dissolve": ("Cross Dissolve", "Cross Dissolve", "Dissolve", 0),
    "film_dissolve": ("Film Dissolve", "Film Dissolve", "Dissolve", 0),
    "additive_dissolve": ("Additive Dissolve", "Additive Dissolve", "Dissolve", 0),
    "dip_black": ("Dip to Color Dissolve", "Dip to Color Dissolve", "Dissolve", 0),
    "dip_white": ("Dip to Color Dissolve", "Dip to Color Dissolve", "Dissolve", 0),
    "wipe": ("Edge Wipe", "Edge Wipe", "Wipe", 1),
    "push": ("Push", "Push", "Slide", 0),
    "slide": ("Center Wipe", "Center Wipe", "Wipe", 0),
    "iris_round": ("Oval Iris", "Oval Iris", "Iris", 19),
    "iris_box": ("Rectangle Iris", "Rectangle Iris", "Iris", 17),
    "clock_wipe": ("Clock Wipe", "Clock Wipe", "Wipe", 21),
    "non_additive_dissolve": ("Non-Additive Dissolve", "Non-Additive Dissolve", "Dissolve", 0),
    "dither_dissolve": ("Dither Dissolve", "Dither Dissolve", "Dissolve", 0),
    "soft_wipe": ("Gradient Wipe", "Gradient Wipe", "Wipe", 0),
    "diagonal_wipe": ("V Wipe", "V Wipe", "Wipe", 0),
    "inset": ("Inset Wipe", "Inset Wipe", "Wipe", 0),
    "venetian": ("Venetian Blind Wipe", "Venetian Blind Wipe", "Wipe", 0),
    "checker": ("Checker Wipe", "Checker Wipe", "Wipe", 0),
    "zigzag": ("Zig Zag Wipe", "Zig Zag Wipe", "Wipe", 0),
    "band_wipe": ("Band Wipe", "Band Wipe", "Wipe", 0),
    "iris_diamond": ("Diamond Iris", "Diamond Iris", "Iris", 0),
    "iris_cross": ("Cross Iris", "Cross Iris", "Iris", 0),
    "iris_star": ("Star Iris", "Star Iris", "Iris", 0),
    "split": ("Split Slide", "Split Slide", "Slide", 0),
    "squeeze": ("Squeeze", "Squeeze", "Stretch", 0),
    "cross_zoom": ("Cross Zoom", "Cross Zoom", "3D Motion", 0),
    "zoom": ("Zoom", "Zoom", "3D Motion", 0),
    "cube_spin": ("Cube Spin", "Cube Spin", "3D Motion", 0),
    "flip": ("Swing", "Swing", "3D Motion", 0),
    "spin": ("Spin Slide", "Spin Slide", "Slide", 0),
    "page_peel": ("Page Peel", "Page Peel", "Page Peel", 0),
}
# Without a counterpart in the format: exported as a cross dissolve, with a warning.
XML_FALLBACK_TRANSITION = "cross_dissolve"
AUDIO_TRANSITION_XML = {
    "constant_power": ("Cross Fade (+3dB)", "KGAudioTransCrossFade3dB"),
    "constant_gain": ("Cross Fade (0dB)", "KGAudioTransCrossFade0dB"),
    "exponential": ("Cross Fade (0dB)", "KGAudioTransCrossFade0dB"),
    "s_curve": ("Cross Fade (+3dB)", "KGAudioTransCrossFade3dB"),
    "logarithmic": ("Cross Fade (+3dB)", "KGAudioTransCrossFade3dB"),
    "dip_silence": ("Cross Fade (0dB)", "KGAudioTransCrossFade0dB"),
}
COMPOSITE = {"normal": "normal", "add": "add", "difference": "difference", "multiply": "multiply",
             "screen": "screen", "overlay": "overlay", "hardlight": "hardlight", "softlight": "softlight",
             "darken": "darken", "lighten": "lighten"}
PX_CONTROL_EFFECTS = {"motion", "opacity", "volume", "pan"}


def _bool(v: bool) -> str:
    return "TRUE" if v else "FALSE"


def _sub(parent, tag, text=None, **attrs):
    e = ET.SubElement(parent, tag, {k: str(v) for k, v in attrs.items()})
    if text is not None:
        e.text = str(text)
    return e


def _rate(parent, num: int, den: int):
    r = _sub(parent, "rate")
    _sub(r, "timebase", round(num / den))
    _sub(r, "ntsc", _bool(den == 1001))
    return r


def path_to_url(path: str) -> str:
    p = str(Path(path).absolute()).replace("\\", "/")
    if not p.startswith("/"):
        p = "/" + p  # Windows drive path
    return "file://localhost" + quote(p, safe="/-_.~")


def url_to_path(url: str) -> str:
    parsed = urlparse(url)
    path = unquote(parsed.path or url)
    if len(path) > 2 and path[0] == "/" and path[2] == ":":
        path = path[1:]
    return path


class _Writer:
    def __init__(self, project: Project):
        self.project = project
        self.file_ids: dict[str, str] = {}
        self.seq_ids: dict[str, str] = {}
        self.written_seqs: set = set()
        self.clip_serial = 0
        self.warnings: list[str] = []

    # ---------------------------------------------------- parameters
    def _param(self, effect_el, pid, name, p: Param, lo=None, hi=None, conv=lambda x: x):
        el = _sub(effect_el, "parameter")
        _sub(el, "parameterid", pid)
        _sub(el, "name", name)
        if lo is not None:
            _sub(el, "valuemin", lo)
            _sub(el, "valuemax", hi)
        if p.keys:
            _sub(el, "value", conv(p.keys[0][1]))
            for k in p.keys:
                ke = _sub(el, "keyframe")
                _sub(ke, "when", int(k[0]))
                _sub(ke, "value", conv(k[1]))
        else:
            _sub(el, "value", conv(p.value))
        return el

    def _effect_header(self, parent, name, eid, cat, etype, media):
        f = _sub(parent, "filter")
        _sub(f, "enabled", "TRUE")
        e = _sub(f, "effect")
        _sub(e, "name", name)
        _sub(e, "effectid", eid)
        _sub(e, "effectcategory", cat)
        _sub(e, "effecttype", etype)
        _sub(e, "mediatype", media)
        return e

    def _video_filters(self, el, seq: Sequence, clip: Clip):
        mo = clip.fixed("motion")
        e = self._effect_header(el, "Basic Motion", "basic", "motion", "motion", "video")
        self._param(e, "scale", "Scale", mo.params["scale"], 0, 1000)
        self._param(e, "rotation", "Rotation", mo.params["rotation"], -8640, 8640)
        cen = _sub(e, "parameter")
        _sub(cen, "parameterid", "center")
        _sub(cen, "name", "Center")
        px, py = mo.params["pos_x"], mo.params["pos_y"]
        val = _sub(cen, "value")
        _sub(val, "horiz", round(float(px.at(0)) / seq.width, 6))
        _sub(val, "vert", round(float(py.at(0)) / seq.height, 6))
        frames = sorted({k[0] for k in px.keys} | {k[0] for k in py.keys})
        for f in frames:
            ke = _sub(cen, "keyframe")
            _sub(ke, "when", int(f))
            v = _sub(ke, "value")
            _sub(v, "horiz", round(float(px.at(f)) / seq.width, 6))
            _sub(v, "vert", round(float(py.at(f)) / seq.height, 6))
        if float(mo.params["scale_w"].value) != 100 or mo.params["scale_w"].keys:
            self.warnings.append(f"{clip.name}: el ancho de escala independiente no se transfiere.")
        if mo.params["anchor_x"].value or mo.params["anchor_y"].value:
            self.warnings.append(f"{clip.name}: el punto de anclaje no se transfiere.")
        op = clip.fixed("opacity").params["opacity"]
        e = self._effect_header(el, "Opacity", "opacity", "motion", "motion", "video")
        self._param(e, "opacity", "opacity", op, 0, 100)

    def _audio_filters(self, el, clip: Clip):
        e = self._effect_header(el, "Audio Levels", "audiolevels", "Audio Levels", "audiolevels", "audio")
        level = clip.fixed("volume").params["level"]
        self._param(e, "level", "Level", level, 0, 3.98109, lambda db: round(10 ** (float(db) / 20.0), 6))
        e = self._effect_header(el, "Audio Pan", "audiopan", "Audio Pan", "audiopan", "audio")
        self._param(e, "pan", "Pan", clip.fixed("pan").params["pan"], -100, 100)

    def _note_lost_effects(self, clip: Clip):
        for fx in clip.effects:
            if fx.type not in PX_CONTROL_EFFECTS:
                self.warnings.append(f"{clip.name}: el efecto «{fx.definition.name}» no tiene equivalente en XML.")

    # ---------------------------------------------------- media
    def _file(self, parent, media: MediaItem, seq: Sequence):
        fid = self.file_ids.get(media.id)
        if fid:
            _sub(parent, "file", id=fid)
            return
        fid = f"file-{len(self.file_ids) + 1}"
        self.file_ids[media.id] = fid
        f = _sub(parent, "file", id=fid)
        _sub(f, "name", media.name)
        _sub(f, "pathurl", path_to_url(media.path))
        num, den = _rate_from_float(media.fps) if media.fps else (seq.fps_num, seq.fps_den)
        _rate(f, num, den)
        _sub(f, "duration", _media_duration(self.project, seq, media))
        tc = _sub(f, "timecode")
        _rate(tc, num, den)
        _sub(tc, "string", "00:00:00:00")
        _sub(tc, "frame", 0)
        _sub(tc, "displayformat", "NDF")
        m = _sub(f, "media")
        if media.has_video or media.kind == "image":
            v = _sub(m, "video")
            sc = _sub(v, "samplecharacteristics")
            _rate(sc, num, den)
            _sub(sc, "width", media.width)
            _sub(sc, "height", media.height)
            _sub(sc, "anamorphic", "FALSE")
            _sub(sc, "pixelaspectratio", "square")
            _sub(sc, "fielddominance", "none")
        if media.has_audio:
            a = _sub(m, "audio")
            sc = _sub(a, "samplecharacteristics")
            _sub(sc, "depth", 16)
            _sub(sc, "samplerate", media.sample_rate or seq.sample_rate)
            _sub(a, "channelcount", media.channels or 2)

    # ---------------------------------------------------- sequence
    def sequence(self, parent, seq: Sequence):
        sid = self.seq_ids.get(seq.id)
        if sid:
            _sub(parent, "sequence", id=sid)
            return
        sid = f"sequence-{len(self.seq_ids) + 1}"
        self.seq_ids[seq.id] = sid
        el = _sub(parent, "sequence", id=sid)
        _sub(el, "uuid", str(uuid.uuid4()))
        _sub(el, "duration", seq.duration)
        _rate(el, seq.fps_num, seq.fps_den)
        _sub(el, "name", seq.name)
        if seq.in_point is not None:
            _sub(el, "in", seq.in_point)
        if seq.out_point is not None:
            _sub(el, "out", seq.out_point)
        media = _sub(el, "media")
        video = _sub(media, "video")
        fmt = _sub(video, "format")
        sc = _sub(fmt, "samplecharacteristics")
        _rate(sc, seq.fps_num, seq.fps_den)
        _sub(sc, "width", seq.width)
        _sub(sc, "height", seq.height)
        _sub(sc, "anamorphic", "FALSE")
        _sub(sc, "pixelaspectratio", "square")
        _sub(sc, "fielddominance", "none")
        _sub(sc, "colordepth", 24)
        items = self._assign_clip_ids(seq)
        for idx, track in enumerate(seq.video_tracks, 1):
            self._track(video, seq, track, idx, items)
        audio = _sub(media, "audio")
        _sub(audio, "numOutputChannels", 2)
        fmt = _sub(audio, "format")
        sc = _sub(fmt, "samplecharacteristics")
        _sub(sc, "depth", 16)
        _sub(sc, "samplerate", seq.sample_rate)
        outs = _sub(audio, "outputs")
        for i in (1, 2):
            g = _sub(outs, "group")
            _sub(g, "index", i)
            _sub(g, "numchannels", 1)
            _sub(g, "downmix", 0)
            c = _sub(g, "channel")
            _sub(c, "index", i)
        for idx, track in enumerate(seq.audio_tracks, 1):
            self._track(audio, seq, track, idx, items)
        tc = _sub(el, "timecode")
        _rate(tc, seq.fps_num, seq.fps_den)
        _sub(tc, "string", "00:00:00:00")
        _sub(tc, "frame", 0)
        _sub(tc, "displayformat", "DF" if seq.fps_den == 1001 else "NDF")
        for m in seq.markers:
            me = _sub(el, "marker")
            _sub(me, "comment", m.get("comment", ""))
            _sub(me, "name", m.get("name", ""))
            _sub(me, "in", m["frame"])
            _sub(me, "out", m["frame"] + m["duration"] if m.get("duration") else -1)

    def _assign_clip_ids(self, seq: Sequence) -> dict:
        items = {}
        for kind, tracks in (("video", seq.video_tracks), ("audio", seq.audio_tracks)):
            for ti, t in enumerate(tracks, 1):
                for ci, c in enumerate(t.clips, 1):
                    self.clip_serial += 1
                    items[c.id] = {"xid": f"clipitem-{self.clip_serial}", "kind": kind, "track": ti, "index": ci}
        return items

    def _track(self, parent, seq: Sequence, track: Track, idx: int, items: dict):
        attrs = {}
        if track.kind == "audio":
            attrs = {"premiereTrackType": "Stereo", "currentExplodedTrackIndex": 0, "totalExplodedTrackCount": 1}
        t = _sub(parent, "track", **attrs)
        before = {tr.clip_b: tr for tr in track.transitions if tr.clip_b}
        after = {tr.clip_a: tr for tr in track.transitions if tr.clip_a}
        for clip in track.clips:
            tr = before.get(clip.id)
            if tr is not None and not tr.clip_a:
                self._transition(t, seq, track, tr)
            self._clip(t, seq, track, clip, before.get(clip.id), after.get(clip.id), items)
            tr = after.get(clip.id)
            if tr is not None:
                self._transition(t, seq, track, tr)
        _sub(t, "enabled", _bool(not track.muted))
        _sub(t, "locked", _bool(track.locked))

    def _transition(self, parent, seq: Sequence, track: Track, tr: Transition):
        rng = track.transition_range(tr)
        if rng is None:
            return
        el = _sub(parent, "transitionitem")
        _rate(el, seq.fps_num, seq.fps_den)
        _sub(el, "start", rng[0])
        _sub(el, "end", rng[1])
        if tr.clip_a and tr.clip_b:
            align = {"center": "center", "start": "start", "end": "end"}[tr.align]
        else:
            align = "end-black" if tr.clip_a else "start-black"
        _sub(el, "alignment", align)
        e = _sub(el, "effect")
        if track.kind == "video":
            if tr.type not in VIDEO_TRANSITION_XML:
                self.warnings.append(f"La transición «{VIDEO_TRANSITIONS[tr.type][0]}» no existe en XML; se exporta como disolución cruzada.")
            name, eid, cat, wipe = VIDEO_TRANSITION_XML.get(tr.type, VIDEO_TRANSITION_XML[XML_FALLBACK_TRANSITION])
            _sub(e, "name", name)
            _sub(e, "effectid", eid)
            _sub(e, "effectcategory", cat)
            _sub(e, "effecttype", "transition")
            _sub(e, "mediatype", "video")
            _sub(e, "wipecode", wipe)
            _sub(e, "wipeaccuracy", 100)
            _sub(e, "startratio", 0)
            _sub(e, "endratio", 1)
            _sub(e, "reverse", "FALSE")
        else:
            if tr.type in ("s_curve", "logarithmic", "dip_silence"):
                self.warnings.append(f"El fundido «{AUDIO_TRANSITIONS[tr.type][0]}» se exporta como fundido cruzado estándar.")
            name, eid = AUDIO_TRANSITION_XML[tr.type]
            _sub(e, "name", name)
            _sub(e, "effectid", eid)
            _sub(e, "effecttype", "transition")
            _sub(e, "mediatype", "audio")

    def _clip(self, parent, seq, track, clip: Clip, tr_before, tr_after, items):
        info = items[clip.id]
        if clip.generator is not None:
            return self._generator(parent, seq, clip, info)
        media = self.project.media_by_id(clip.media_id)
        el = _sub(parent, "clipitem", id=info["xid"])
        if track.kind == "audio":
            el.set("premiereChannelType", "stereo")
        if media is not None and media.kind != "sequence":
            _sub(el, "masterclipid", f"masterclip-{media.id}")
        _sub(el, "name", clip.name)
        _sub(el, "enabled", _bool(clip.enabled))
        length = _media_duration(self.project, seq, media) if media else clip.duration
        _sub(el, "duration", length)
        _rate(el, seq.fps_num, seq.fps_den)
        # When a transition touches an edge the spec writes -1 and the range includes the overlap.
        s_in = int(round(clip.source_in / clip.speed))
        s_out = s_in + clip.duration
        start, end = clip.start, clip.end
        if tr_before is not None:
            rng = track.transition_range(tr_before)
            if rng:
                s_in -= clip.start - rng[0]
                start = -1
        if tr_after is not None:
            rng = track.transition_range(tr_after)
            if rng:
                s_out += rng[1] - clip.end
                end = -1
        _sub(el, "start", start)
        _sub(el, "end", end)
        _sub(el, "in", max(0, s_in))
        _sub(el, "out", s_out)
        if track.kind == "video":
            _sub(el, "alphatype", "none" if media is None or media.kind != "image" else "straight")
            _sub(el, "pixelaspectratio", "square")
            _sub(el, "anamorphic", "FALSE")
            if media is not None and media.kind == "image":
                _sub(el, "stillframe", "TRUE")
        if media is not None and media.kind == "sequence":
            nested = self.project.sequence_by_id(media.sequence_id)
            if nested is not None:
                self.sequence(el, nested)
        elif media is not None:
            self._file(el, media, seq)
        if track.kind == "audio":
            st = _sub(el, "sourcetrack")
            _sub(st, "mediatype", "audio")
            _sub(st, "trackindex", 1)
        if track.kind == "video":
            blend = clip.fixed("opacity").params["blend"].value
            mode = COMPOSITE.get(blend)
            if mode is None:
                self.warnings.append(f"{clip.name}: el modo de fusión «{blend}» se exporta como normal.")
                mode = "normal"
            _sub(el, "compositemode", mode)
        if clip.speed != 1.0 or clip.reverse:
            self._speed_filter(el, clip)
        if track.kind == "video":
            self._video_filters(el, seq, clip)
        else:
            self._audio_filters(el, clip)
        self._note_lost_effects(clip)
        self._links(el, seq, clip, items)

    def _speed_filter(self, el, clip):
        e = self._effect_header(el, "Time Remap", "timeremap", "motion", "motion", "video")
        p = _sub(e, "parameter")
        _sub(p, "parameterid", "speed")
        _sub(p, "name", "speed")
        _sub(p, "value", round(clip.speed * 100.0, 4))
        p = _sub(e, "parameter")
        _sub(p, "parameterid", "reverse")
        _sub(p, "name", "reverse")
        _sub(p, "value", _bool(clip.reverse))

    def _links(self, el, seq, clip, items):
        linked = seq.linked(clip)
        if len(linked) < 2:
            return
        for other in sorted(linked, key=lambda c: (c.kind != "video", items[c.id]["track"])):
            info = items[other.id]
            ln = _sub(el, "link")
            _sub(ln, "linkclipref", info["xid"])
            _sub(ln, "mediatype", info["kind"])
            _sub(ln, "trackindex", info["track"])
            _sub(ln, "clipindex", info["index"])

    def _generator(self, parent, seq, clip, info):
        gen = clip.generator
        el = _sub(parent, "generatoritem", id=info["xid"])
        _sub(el, "name", clip.name)
        _sub(el, "enabled", _bool(clip.enabled))
        _sub(el, "duration", max(clip.source_in + clip.duration, 1))
        _rate(el, seq.fps_num, seq.fps_den)
        _sub(el, "start", clip.start)
        _sub(el, "end", clip.end)
        _sub(el, "in", clip.source_in)
        _sub(el, "out", clip.source_in + clip.duration)
        e = _sub(el, "effect")
        if gen.type == "text":
            _sub(e, "name", "Text")
            _sub(e, "effectid", "Text")
            _sub(e, "effectcategory", "Text")
            _sub(e, "effecttype", "generator")
            _sub(e, "mediatype", "video")
            p = _sub(e, "parameter")
            _sub(p, "parameterid", "str")
            _sub(p, "name", "Text")
            _sub(p, "value", gen.params["text"].value)
            p = _sub(e, "parameter")
            _sub(p, "parameterid", "fontsize")
            _sub(p, "name", "Size")
            _sub(p, "value", gen.params["size"].at(0))
            self.warnings.append(f"{clip.name}: el texto se transfiere con estilo básico; revisa su aspecto.")
        else:
            _sub(e, "name", "Color")
            _sub(e, "effectid", "Color")
            _sub(e, "effectcategory", "Matte")
            _sub(e, "effecttype", "generator")
            _sub(e, "mediatype", "video")
            if gen.type == "color_matte":
                hexv = gen.params["color"].value.lstrip("#")
                p = _sub(e, "parameter")
                _sub(p, "parameterid", "fillcolor")
                _sub(p, "name", "Color")
                v = _sub(p, "value")
                _sub(v, "alpha", 255)
                _sub(v, "red", int(hexv[0:2], 16))
                _sub(v, "green", int(hexv[2:4], 16))
                _sub(v, "blue", int(hexv[4:6], 16))
            else:
                self.warnings.append(f"{clip.name}: el generador «{gen.definition.name}» se transfiere como mate de color.")
        self._video_filters(el, seq, clip)
        self._note_lost_effects(clip)


def _rate_from_float(fps: float) -> tuple[int, int]:
    for num, den in ((24000, 1001), (30000, 1001), (60000, 1001)):
        if abs(fps - num / den) < 0.005:
            return num, den
    return int(round(fps)) or 25, 1


def _media_duration(project: Project, seq: Sequence, media) -> int:
    if media is None:
        return 0
    n = edit.media_length_frames(project, seq, media)
    return 108000 if n >= UNLIMITED else n


def export_xml(project: Project, seq: Sequence, path: str) -> list[str]:
    root = ET.Element("xmeml", version="4")
    writer = _Writer(project)
    writer.sequence(root, seq)
    ET.indent(root, space="  ")
    body = ET.tostring(root, encoding="unicode")
    Path(path).write_text('<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE xmeml>\n' + body + "\n", encoding="utf-8")
    # A repeated warning about one clip is noise.
    return list(dict.fromkeys(writer.warnings))


# ==================================================================== import
def _txt(el, path, default=None):
    if el is None:
        return default
    found = el.find(path)
    return found.text if found is not None and found.text is not None else default


def _int(el, path, default=0):
    try:
        return int(float(_txt(el, path, default)))
    except (TypeError, ValueError):
        return default


def _read_rate(el) -> tuple[int, int] | None:
    r = el.find("rate") if el is not None else None
    if r is None:
        return None
    base = _int(r, "timebase", 0)
    if not base:
        return None
    if (_txt(r, "ntsc", "FALSE") or "").upper() == "TRUE":
        return base * 1000, 1001
    return base, 1


class _Reader:
    def __init__(self, project: Project, media_search: str | None = None):
        self.project = project
        self.search = media_search
        self.files: dict[str, MediaItem] = {}
        self.seqs: dict[str, Sequence] = {}
        self.warnings: list[str] = []
        self.unknown_effects: set = set()

    def read(self, root) -> list[Sequence]:
        # File definitions may be nested anywhere; collect them before reading references.
        for f in root.iter("file"):
            if f.get("id") and (f.find("pathurl") is not None or f.find("name") is not None):
                self._make_file(f)
        out = []
        for s in root.findall("sequence") + root.findall("project/children/sequence"):
            out.append(self.sequence(s))
        if not out:
            for s in root.iter("sequence"):
                if s.find("media") is not None:
                    out.append(self.sequence(s))
                    break
        return out

    def _make_file(self, f) -> MediaItem:
        fid = f.get("id")
        if fid in self.files:
            return self.files[fid]
        url = _txt(f, "pathurl", "")
        path = url_to_path(url) if url else ""
        name = _txt(f, "name", Path(path).name if path else "archivo")
        if path and not Path(path).exists() and self.search:
            alt = Path(self.search) / Path(path).name
            if alt.exists():
                path = str(alt)
        media = None
        if path and Path(path).exists():
            try:
                from ..render.media import probe
                media = probe(path)
            except Exception as e:
                self.warnings.append(f"No se pudo analizar {name}: {e}")
        if media is None:
            rate = _read_rate(f) or (25, 1)
            vid = f.find("media/video/samplecharacteristics")
            has_a = f.find("media/audio") is not None
            has_v = f.find("media/video") is not None
            dur = _int(f, "duration", 0) / (rate[0] / rate[1])
            media = MediaItem("video" if has_v else "audio", path, name, duration=dur,
                              width=_int(vid, "width", 0) if vid is not None else 0,
                              height=_int(vid, "height", 0) if vid is not None else 0,
                              fps=rate[0] / rate[1], has_video=has_v, has_audio=has_a, channels=2,
                              sample_rate=48000)
            self.warnings.append(f"Medio sin conexión: {name}")
        existing = next((m for m in self.project.media if m.path and m.path == media.path), None)
        if existing is not None:
            media = existing
        else:
            self.project.media.append(media)
        self.files[fid] = media
        return media

    def sequence(self, el) -> Sequence:
        sid = el.get("id")
        if sid in self.seqs:
            return self.seqs[sid]
        rate = _read_rate(el) or (25, 1)
        vfmt = el.find("media/video/format/samplecharacteristics")
        afmt = el.find("media/audio/format/samplecharacteristics")
        seq = Sequence(_txt(el, "name", "Secuencia importada"),
                       _int(vfmt, "width", 1920) or 1920, _int(vfmt, "height", 1080) or 1080,
                       rate[0], rate[1], _int(afmt, "samplerate", 48000) or 48000,
                       video_tracks=[], audio_tracks=[])
        if sid:
            self.seqs[sid] = seq
        in_p, out_p = _int(el, "in", -1), _int(el, "out", -1)
        seq.in_point = in_p if in_p >= 0 else None
        seq.out_point = out_p if out_p >= 0 else None
        self.project.add_sequence(seq)
        link_groups = []
        for i, t in enumerate(el.findall("media/video/track"), 1):
            seq.video_tracks.append(self._track(t, seq, "video", f"V{i}", link_groups))
        for i, t in enumerate(el.findall("media/audio/track"), 1):
            seq.audio_tracks.append(self._track(t, seq, "audio", f"A{i}", link_groups))
        if not seq.video_tracks:
            seq.video_tracks.append(Track("video", "V1"))
        if not seq.audio_tracks:
            seq.audio_tracks.append(Track("audio", "A1"))
        self._collapse_exploded_stereo(seq)
        self._apply_links(seq, link_groups)
        for m in el.findall("marker"):
            frame = _int(m, "in", 0)
            out = _int(m, "out", -1)
            edit.add_marker(seq, frame, _txt(m, "name", "") or "", _txt(m, "comment", "") or "",
                            duration=max(0, out - frame) if out >= 0 else 0)
        seq.normalize()
        return seq

    def _track(self, el, seq, kind, name, link_groups) -> Track:
        track = Track(kind, name)
        track.muted = (_txt(el, "enabled", "TRUE") or "").upper() == "FALSE"
        track.locked = (_txt(el, "locked", "FALSE") or "").upper() == "TRUE"
        children = [c for c in el if c.tag in ("clipitem", "generatoritem", "transitionitem")]
        made: list[tuple[int, Clip]] = []
        for i, child in enumerate(children):
            if child.tag == "transitionitem":
                continue
            prev_tr = children[i - 1] if i > 0 and children[i - 1].tag == "transitionitem" else None
            next_tr = children[i + 1] if i + 1 < len(children) and children[i + 1].tag == "transitionitem" else None
            clip = self._clip(child, seq, kind, prev_tr, next_tr, link_groups)
            if clip is not None:
                track.clips.append(clip)
                made.append((i, clip))
        by_index = dict(made)
        for i, child in enumerate(children):
            if child.tag == "transitionitem":
                self._transition(child, track, by_index.get(i - 1), by_index.get(i + 1), kind)
        return track

    @staticmethod
    def _cut(tr) -> int:
        s, e = _int(tr, "start"), _int(tr, "end")
        a = (_txt(tr, "alignment", "center") or "center").lower()
        if a in ("end", "end-black"):
            return e
        if a in ("start", "start-black"):
            return s
        return (s + e) // 2

    def _clip(self, el, seq, kind, prev_tr, next_tr, link_groups) -> Clip | None:
        start, end = _int(el, "start", 0), _int(el, "end", 0)
        s_in, s_out = _int(el, "in", 0), _int(el, "out", 0)
        if start < 0 and prev_tr is not None:
            cut = self._cut(prev_tr)
            s_in += cut - _int(prev_tr, "start")
            start = cut
        if end < 0 and next_tr is not None:
            cut = self._cut(next_tr)
            s_out -= _int(next_tr, "end") - cut
            end = cut
        if start < 0 or end <= start:
            self.warnings.append(f"Clip omitido por un rango no válido: {_txt(el, 'name', '?')}")
            return None
        rate = _read_rate(el) or (seq.fps_num, seq.fps_den)
        conv = (seq.fps_num / seq.fps_den) / (rate[0] / rate[1])
        name = _txt(el, "name", "Clip") or "Clip"
        clip = Clip(kind, None, start, end - start, int(round(s_in * conv)), name)
        clip.enabled = (_txt(el, "enabled", "TRUE") or "").upper() != "FALSE"
        if el.tag == "generatoritem":
            self._read_generator(el, clip)
            self._read_filters(el, clip, seq)
            return clip
        nested = el.find("sequence")
        if nested is not None:
            inner = self.sequence(nested) if nested.find("media") is not None else self.seqs.get(nested.get("id"))
            if inner is not None:
                media = next((m for m in self.project.media if m.sequence_id == inner.id), None)
                clip.media_id = media.id if media else None
        else:
            f = el.find("file")
            if f is not None:
                media = self.files.get(f.get("id"))
                if media is None:
                    media = self._make_file(f)
                clip.media_id = media.id
        if el.get("premiereChannelType") or kind == "audio":
            clip._source_track = _int(el, "sourcetrack/trackindex", 1)
        self._read_filters(el, clip, seq)
        if clip.speed != 1.0:
            clip.source_in = int(round(clip.source_in * clip.speed))
        refs = [ln.findtext("linkclipref") for ln in el.findall("link") if ln.findtext("linkclipref")]
        clip._xml_id = el.get("id")
        if refs:
            link_groups.append((clip, set(refs) | {el.get("id")}))
        cm = _txt(el, "compositemode")
        if cm and kind == "video" and cm in BLEND_KEYS:
            clip.fixed("opacity").params["blend"].value = cm
        return clip

    def _read_generator(self, el, clip: Clip):
        eff = el.find("effect")
        name = (_txt(eff, "name", "") or "").lower()
        if "text" in name or "title" in name:
            gen = Effect("text")
            for p in eff.findall("parameter") if eff is not None else []:
                pid = (_txt(p, "parameterid", "") or "").lower()
                if pid == "str":
                    gen.params["text"].value = _txt(p, "value", "") or ""
                elif pid == "fontsize":
                    try:
                        gen.params["size"].value = float(_txt(p, "value", "96"))
                    except ValueError:
                        pass
        else:
            gen = Effect("color_matte")
            for p in eff.findall("parameter") if eff is not None else []:
                v = p.find("value")
                if v is not None and v.find("red") is not None:
                    gen.params["color"].value = "#{:02x}{:02x}{:02x}".format(
                        _int(v, "red"), _int(v, "green"), _int(v, "blue"))
        clip.generator = gen

    def _read_keys(self, p_el, conv=float):
        keys = []
        for k in p_el.findall("keyframe"):
            try:
                keys.append([_int(k, "when"), conv(_txt(k, "value")), "linear"])
            except (TypeError, ValueError):
                pass
        keys.sort(key=lambda k: k[0])
        return keys

    def _set_param(self, target: Param, p_el, conv=float):
        try:
            target.value = conv(_txt(p_el, "value"))
        except (TypeError, ValueError):
            pass
        target.keys = self._read_keys(p_el, conv)

    def _read_filters(self, el, clip: Clip, seq: Sequence):
        for f in el.findall("filter"):
            e = f.find("effect")
            if e is None:
                continue
            eid = (_txt(e, "effectid", "") or "").lower()
            params = {(_txt(p, "parameterid", "") or "").lower(): p for p in e.findall("parameter")}
            if eid == "basic" and clip.kind == "video":
                mo = clip.fixed("motion")
                if "scale" in params:
                    self._set_param(mo.params["scale"], params["scale"])
                if "rotation" in params:
                    self._set_param(mo.params["rotation"], params["rotation"])
                if "center" in params:
                    self._read_center(params["center"], mo, seq)
            elif eid == "opacity" and clip.kind == "video":
                if "opacity" in params:
                    self._set_param(clip.fixed("opacity").params["opacity"], params["opacity"])
            elif eid == "audiolevels" and clip.kind == "audio":
                if "level" in params:
                    self._set_param(clip.fixed("volume").params["level"], params["level"], _linear_to_db)
            elif eid == "audiopan" and clip.kind == "audio":
                if "pan" in params:
                    self._set_param(clip.fixed("pan").params["pan"], params["pan"])
            elif eid == "timeremap":
                try:
                    speed = float(_txt(params.get("speed"), "value", "100"))
                except (TypeError, ValueError):
                    speed = 100.0
                clip.speed = max(0.01, abs(speed) / 100.0)
                clip.reverse = speed < 0 or (_txt(params.get("reverse"), "value", "FALSE") or "").upper() == "TRUE"
            else:
                label = _txt(e, "name", eid)
                if label not in self.unknown_effects:
                    self.unknown_effects.add(label)
                    self.warnings.append(f"Efecto no compatible ignorado: {label}")

    def _read_center(self, p_el, mo: Effect, seq: Sequence):
        v = p_el.find("value")
        if v is not None:
            mo.params["pos_x"].value = float(_txt(v, "horiz", "0")) * seq.width
            mo.params["pos_y"].value = float(_txt(v, "vert", "0")) * seq.height
        kx, ky = [], []
        for k in p_el.findall("keyframe"):
            val = k.find("value")
            if val is None:
                continue
            when = _int(k, "when")
            kx.append([when, float(_txt(val, "horiz", "0")) * seq.width, "linear"])
            ky.append([when, float(_txt(val, "vert", "0")) * seq.height, "linear"])
        mo.params["pos_x"].keys, mo.params["pos_y"].keys = kx, ky

    def _transition(self, el, track: Track, a: Clip | None, b: Clip | None, kind: str):
        cut = self._cut(el)
        ca = a if a is not None and a.end == cut else None
        cb = b if b is not None and b.start == cut else None
        if ca is None and cb is None:
            return
        e = el.find("effect")
        eid = (_txt(e, "effectid", "") or "")
        name = (_txt(e, "name", "") or "").lower()
        if kind == "audio":
            type_ = "constant_gain" if "0db" in eid.lower() or "0db" in name.replace(" ", "") else "constant_power"
        else:
            type_ = next((k for k, v in VIDEO_TRANSITION_XML.items() if v[1].lower() == eid.lower()), None)
            if type_ is None:
                self.warnings.append(f"Transición «{_txt(e, 'name', eid)}» importada como disolución cruzada.")
                type_ = "cross_dissolve"
        align = (_txt(el, "alignment", "center") or "center").lower()
        align = {"start": "start", "end": "end"}.get(align, "center")
        track.transitions.append(Transition(type_, ca.id if ca else None, cb.id if cb else None,
                                            max(2, _int(el, "end") - _int(el, "start")), align))

    @staticmethod
    def _collapse_exploded_stereo(seq: Sequence):
        """Premiere writes a stereo file as two mono clips; the engine reads files as stereo, so one is enough."""
        seen = {}
        for t in seq.audio_tracks:
            for c in list(t.clips):
                key = (c.media_id, c.start, c.end, c.source_in)
                if key in seen and getattr(c, "_source_track", 1) != getattr(seen[key], "_source_track", 1):
                    t.clips.remove(c)
                    c._collapsed_into = seen[key]
                else:
                    seen.setdefault(key, c)
        # Clear track slots that only held the second half of a stereo pair.
        kept = [t for t in seq.audio_tracks if t.clips]
        seq.audio_tracks[:] = kept or [Track("audio", "A1")]
        for i, t in enumerate(seq.audio_tracks, 1):
            t.name = f"A{i}"

    @staticmethod
    def _apply_links(seq: Sequence, groups):
        ids = {}
        for clip, refs in groups:
            existing = next((ids[r] for r in refs if r in ids), None)
            link = existing or new_id()
            for r in refs:
                ids[r] = link
        for clip, refs in groups:
            if seq.find(clip.id)[1] is not None:
                clip.link_id = ids[clip._xml_id]
        for c in seq.all_clips():
            if c.link_id and len(seq.linked(c)) < 2:
                c.link_id = None


def _linear_to_db(v) -> float:
    from math import log10
    x = float(v)
    return -96.0 if x <= 0.0000159 else round(20.0 * log10(x), 3)


def import_xml(project: Project, path: str, media_search: str | None = None) -> tuple[list[Sequence], list[str]]:
    root = ET.parse(path).getroot()
    if root.tag != "xmeml":
        raise ValueError("No es un archivo XML de Final Cut Pro (xmeml)")
    reader = _Reader(project, media_search or str(Path(path).parent))
    seqs = reader.read(root)
    if not seqs:
        raise ValueError("El XML no contiene secuencias")
    return seqs, list(dict.fromkeys(reader.warnings))
