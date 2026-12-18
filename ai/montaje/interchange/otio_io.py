"""Exchange through OpenTimelineIO: AAF (Avid Media Composer, Premiere, DaVinci Resolve) and OTIO files.

What travels: the cuts on every track, gaps, media files with their in and out points, cross dissolves, clip speed,
markers and the sequence's frame rate and size. What doesn't: Montaje's effects, titles and colour (titles arrive as
named placeholders so their place in the edit is kept)."""
from __future__ import annotations

from pathlib import Path

from ..core.model import Clip, MediaItem, Project, Sequence, Track, Transition

FORMATS = {".aaf": "AAF", ".otio": "otio_json"}


def _otio():
    import opentimelineio as otio
    return otio


def _rt(frames, rate):
    return _otio().opentime.RationalTime(frames, rate)


def _range(start, duration, rate):
    return _otio().opentime.TimeRange(_rt(start, rate), _rt(duration, rate))


def to_timeline(project: Project, seq: Sequence, warnings: list[str] | None = None):
    otio = _otio()
    warnings = warnings if warnings is not None else []
    rate = seq.fps
    tl = otio.schema.Timeline(name=seq.name, global_start_time=_rt(seq.start_tc, rate))
    tl.metadata["montaje"] = {"width": seq.width, "height": seq.height, "fps_num": seq.fps_num, "fps_den": seq.fps_den}
    refs: dict[str, object] = {}

    def reference(media: MediaItem):
        if media.id not in refs:
            length = int(round(media.duration * rate)) if media.duration else None
            refs[media.id] = (media, length)
        m, length = refs[media.id]
        ref = otio.schema.ExternalReference(target_url=Path(m.path).resolve().as_uri() if m.path else "")
        if length:
            ref.available_range = _range(0, length, rate)
        ref.name = m.name
        return ref

    for kind, tracks in (("Video", seq.video_tracks), ("Audio", seq.audio_tracks)):
        for t in tracks:
            if not t.clips:
                continue
            ot = otio.schema.Track(name=t.name, kind=getattr(otio.schema.TrackKind, kind))
            pos = 0
            dissolves = {(tr.clip_a, tr.clip_b): tr for tr in t.transitions if tr.clip_a and tr.clip_b}
            prev = None
            for c in sorted(t.clips, key=lambda c: c.start):
                if c.start > pos:
                    ot.append(otio.schema.Gap(source_range=_range(0, c.start - pos, rate)))
                    prev = None
                tr = dissolves.get((prev.id, c.id)) if prev is not None else None
                if tr is not None:
                    half = tr.duration // 2
                    ot.append(otio.schema.Transition(name=tr.type, in_offset=_rt(tr.duration - half, rate),
                                                     out_offset=_rt(half, rate),
                                                     transition_type=otio.schema.TransitionTypes.SMPTE_Dissolve,
                                                     metadata=_aaf_dissolve(kind, tr.duration - half)))
                ot.append(_clip(project, seq, c, reference, warnings))
                pos = c.end
                prev = c
            tl.tracks.append(ot)
    for m in seq.markers:
        marker = otio.schema.Marker(name=m.get("name") or "Marcador", marked_range=_range(m["frame"], max(0, m.get("duration", 0)), rate),
                                    color=otio.schema.MarkerColor.GREEN)
        if m.get("comment"):
            marker.metadata["comment"] = m["comment"]
        tl.tracks.markers.append(marker)
    return tl


# The standard AAF dissolve effects, which Avid and Premiere recognise, with the details the AAF writer asks for.
_DISSOLVE = {"Video": ("0c3bea41-fc05-11d2-8a29-0050040ef7d2", "Video Dissolve", "Picture"),
             "Audio": ("0c3bea43-fc05-11d2-8a29-0050040ef7d2", "Mono Audio Dissolve", "Sound")}


def _aaf_dissolve(kind: str, cut: int) -> dict:
    ident, name, data = _DISSOLVE[kind]
    return {"AAF": {"PointList": [{"Value": 0, "Time": 0}, {"Value": 1, "Time": 1}], "CutPoint": int(cut),
                    "OperationGroup": {"Operation": {"Identification": ident, "Name": name, "Description": name,
                                                     "IsTimeWarp": False, "Bypass": 1, "NumberInputs": 2,
                                                     "OperationCategory": "OperationCategory_Effect",
                                                     "DataDefinition": {"Name": data}}}}}


def _clip(project, seq, c: Clip, reference, warnings):
    otio = _otio()
    rate = seq.fps
    media = project.media_by_id(c.media_id) if c.media_id else None
    if media is None or media.kind == "sequence":
        what = "anidada" if media is not None else (c.generator.definition.name if c.generator else "sin medio")
        warnings.append(f"«{c.name}» ({what}) se exporta como hueco con nombre.")
        return otio.schema.Gap(name=c.name, source_range=_range(0, c.duration, rate))
    speed = c.speed
    if c.remap:
        speed = c.ramp_distance(c.duration) / max(1, c.duration) * c.speed
        warnings.append(f"La rampa de velocidad de «{c.name}» se exporta como su velocidad media.")
    src_dur = c.duration if abs(speed - 1.0) < 1e-6 else max(1, int(round(c.duration * speed)))
    clip = otio.schema.Clip(name=c.name or media.name, media_reference=reference(media),
                            source_range=_range(int(round(c.source_in)), src_dur, rate))
    if abs(speed - 1.0) > 1e-6 or c.reverse:
        clip.effects.append(otio.schema.LinearTimeWarp(time_scalar=-speed if c.reverse else speed))
        # The clip still takes c.duration on the timeline; editors read that from the time warp.
        clip.source_range = _range(int(round(c.source_in)), c.duration, rate)
        clip.metadata["montaje"] = {"source_frames": src_dur}
    if not c.enabled:
        clip.enabled = False
    return clip


def export_file(project: Project, seq: Sequence, path: str) -> list[str]:
    warnings: list[str] = []
    tl = to_timeline(project, seq, warnings)
    adapter = FORMATS[Path(path).suffix.lower()]
    if adapter == "AAF":
        _check_aaf(tl, warnings)
        # One master clip per file, as Avid expects: every use of the same file shares its id.
        import aaf2
        ids: dict[str, str] = {}
        for c in tl.find_clips():
            url = c.media_reference.target_url
            ids.setdefault(url, str(aaf2.mobid.MobID.new()))
            c.media_reference.metadata["AAF"] = {"MobID": ids[url]}
    _otio().adapters.write_to_file(tl, path, adapter_name=adapter)
    return warnings


def _check_aaf(tl, warnings):
    if any(isinstance(e, _otio().schema.LinearTimeWarp) for c in tl.find_clips() for e in c.effects):
        warnings.append("Los cambios de velocidad pasan como efecto de velocidad; revísalos en el otro programa.")


# ------------------------------------------------------------------ import
def import_file(project: Project, path: str, width: int = 1920, height: int = 1080) -> tuple[Sequence, list[str]]:
    otio = _otio()
    from ..render.media import probe
    warnings: list[str] = []
    adapter = FORMATS.get(Path(path).suffix.lower())
    if adapter is None:
        raise ValueError("Formato no reconocido: usa .aaf u .otio")
    result = otio.adapters.read_from_file(path, adapter_name=adapter)
    tl = result if isinstance(result, otio.schema.Timeline) else next(iter(result.find_children(
        descended_from_type=otio.schema.Timeline)), None)
    if tl is None:
        raise ValueError("El archivo no contiene ninguna secuencia")
    meta = tl.metadata.get("montaje", {}) if hasattr(tl.metadata, "get") else {}
    rate = _guess_rate(tl)
    num, den = (int(meta["fps_num"]), int(meta["fps_den"])) if "fps_num" in meta else _rate_pair(rate)
    seq = Sequence(tl.name or Path(path).stem, int(meta.get("width", width)), int(meta.get("height", height)), num, den,
                   video_tracks=[], audio_tracks=[])
    fps = seq.fps
    cache: dict[str, MediaItem | None] = {}

    def media_for(ref) -> MediaItem | None:
        url = getattr(ref, "target_url", "") or ""
        if not url:
            return None
        if url not in cache:
            p = _url_path(url)
            item = None
            if p and Path(p).exists():
                existing = next((m for m in project.media if m.path and Path(m.path) == Path(p)), None)
                item = existing or probe(p)
                if existing is None:
                    project.media.append(item)
            else:
                warnings.append(f"No se encuentra {p or url}: el clip queda sin conectar.")
            cache[url] = item
        return cache[url]

    for ot in tl.tracks:
        kind = "video" if ot.kind == otio.schema.TrackKind.Video else "audio"
        track = Track(kind, ot.name or "")
        (seq.video_tracks if kind == "video" else seq.audio_tracks).append(track)
        pos = 0
        pending = None
        for item in ot:
            if isinstance(item, otio.schema.Transition):
                pending = item
                continue
            dur = int(round(item.duration().rescaled_to(fps).value))
            if isinstance(item, otio.schema.Clip):
                media = media_for(item.media_reference)
                speed, reverse = 1.0, False
                for e in item.effects:
                    if isinstance(e, otio.schema.LinearTimeWarp):
                        speed, reverse = abs(e.time_scalar) or 1.0, e.time_scalar < 0
                start_src = int(round(item.source_range.start_time.rescaled_to(fps).value)) if item.source_range else 0
                clip = Clip(kind, media.id if media else None, pos, dur, start_src, item.name, speed=speed,
                            reverse=reverse, enabled=item.enabled)
                if media is None:
                    clip.name = f"{item.name} (sin conectar)"
                elif kind == "video":
                    from ..core.edit import fit_scale
                    s = fit_scale(media.width, media.height, seq)
                    if abs(s - 100.0) > 0.001:
                        clip.fixed("motion").params["scale"].value = round(s, 3)
                if media is not None or kind == "video":
                    track.clips.append(clip)
                if pending is not None and len(track.clips) >= 2:
                    total = int(round((pending.in_offset + pending.out_offset).rescaled_to(fps).value))
                    track.transitions.append(Transition("cross_dissolve", track.clips[-2].id, clip.id, max(2, total)))
                pending = None
            pos += dur
    for m in tl.tracks.markers:
        seq.markers.append({"id": __import__("uuid").uuid4().hex[:12],
                            "frame": int(round(m.marked_range.start_time.rescaled_to(fps).value)),
                            "name": m.name, "comment": str(m.metadata.get("comment", "")), "color": "#3fb950",
                            "duration": int(round(m.marked_range.duration.rescaled_to(fps).value))})
    _link_pairs(seq)
    seq.normalize()
    project.add_sequence(seq)
    return seq, warnings


def _link_pairs(seq: Sequence):
    """Video and audio of the same file at the same place are linked, as when they were edited."""
    from ..core.model import new_id
    for v in (c for t in seq.video_tracks for c in t.clips):
        for a in (c for t in seq.audio_tracks for c in t.clips):
            if a.link_id is None and v.link_id is None and v.media_id and v.media_id == a.media_id \
                    and v.start == a.start and v.duration == a.duration:
                v.link_id = a.link_id = new_id()


def _guess_rate(tl) -> float:
    for c in tl.find_clips():
        if c.source_range is not None:
            return c.source_range.duration.rate
    return 25.0


def _rate_pair(rate: float) -> tuple[int, int]:
    for num, den in ((24000, 1001), (30000, 1001), (60000, 1001)):
        if abs(rate - num / den) < 0.01:
            return num, den
    return int(round(rate)), 1


def _url_path(url: str) -> str:
    from urllib.parse import unquote, urlparse
    if not url.startswith("file:"):
        return url
    p = urlparse(url)
    path = unquote(p.path)
    if p.netloc and p.netloc not in ("", "localhost"):
        return f"//{p.netloc}{path}"
    if len(path) > 2 and path[0] == "/" and path[2] == ":":  # /C:/... on Windows
        path = path[1:]
    return path
