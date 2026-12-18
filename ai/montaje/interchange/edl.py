"""CMX3600 EDL import and export. EDL only carries one video track and basic audio, by design."""
from __future__ import annotations

import re
from pathlib import Path

from ..core import edit
from ..core.model import Clip, Effect, MediaItem, Project, Sequence, Track, Transition, new_id
from ..core.schema import VIDEO_TRANSITIONS
from ..core.timecode import frames_to_tc, nominal_rate, tc_to_frames

RECORD_OFFSET_HOURS = 1
EVENT_RE = re.compile(
    r"^(\d+)\s+(\S+)\s+(V|A|A2|AA|AA/V|B|NONE)\s+(C|D|W\d+)\s+(?:(\d+)\s+)?"
    r"(\d\d[:;]\d\d[:;]\d\d[:;]\d\d)\s+(\d\d[:;]\d\d[:;]\d\d[:;]\d\d)\s+"
    r"(\d\d[:;]\d\d[:;]\d\d[:;]\d\d)\s+(\d\d[:;]\d\d[:;]\d\d[:;]\d\d)", re.I)


def export_edl(project: Project, seq: Sequence, path: str, video_index: int = 0, audio_index: int = 0) -> list[str]:
    n, d = seq.fps_num, seq.fps_den
    offset = RECORD_OFFSET_HOURS * 3600 * nominal_rate(n, d)
    if d == 1001:
        offset = tc_to_frames("01:00:00;00" if n in (30000, 60000) else "01:00:00:00", n, d)
    tc = lambda f: frames_to_tc(f, n, d)
    drop = d == 1001 and n in (30000, 60000)
    lines = [f"TITLE: {seq.name}", f"FCM: {'DROP FRAME' if drop else 'NON-DROP FRAME'}", ""]
    warnings = []
    event = 0
    tracks = []
    if video_index < len(seq.video_tracks):
        tracks.append((seq.video_tracks[video_index], "V"))
    if audio_index < len(seq.audio_tracks):
        tracks.append((seq.audio_tracks[audio_index], "AA"))
    extra_v = [t for i, t in enumerate(seq.video_tracks) if i != video_index and t.clips]
    extra_a = [t for i, t in enumerate(seq.audio_tracks) if i != audio_index and t.clips]
    if extra_v or extra_a:
        warnings.append("EDL solo admite una pista de vídeo y una de audio: " +
                        ", ".join(t.name for t in extra_v + extra_a) + " no se incluye(n).")
    for track, chan in tracks:
        for idx, clip in enumerate(track.clips):
            name = clip.name or "BL"
            media = project.media_by_id(clip.media_id)
            if clip.generator is not None:
                warnings.append(f"{clip.name}: los generadores no existen en EDL; se escribe como negro.")
            tr_in = next((t for t in track.transitions if t.clip_b == clip.id and t.clip_a), None)
            tr_out = next((t for t in track.transitions if t.clip_a == clip.id and t.clip_b), None)
            rec_start, rec_end, s_in = clip.start, clip.end, clip.source_in
            if tr_out is not None:
                rng = track.transition_range(tr_out)
                rec_end = rng[0]
            if tr_in is not None:
                rng = track.transition_range(tr_in)
                rec_start = rng[0]
                s_in = clip.source_in - int(round((clip.start - rng[0]) * clip.speed))
                s_in = max(0, s_in)
            s_out = s_in + int(round((rec_end - rec_start) * clip.speed))
            reel = "BL" if clip.generator is not None else "AX"
            event += 1
            if tr_in is not None:
                prev = track.clip_by_id(tr_in.clip_a)
                prev_out = prev.source_in + int(round((track.transition_range(tr_in)[0] - prev.start) * prev.speed))
                lines.append(f"{event:03d}  {'AX':<8} {chan:<5} C        {tc(prev_out)} {tc(prev_out)} "
                             f"{tc(rec_start + offset)} {tc(rec_start + offset)}")
                dissolve = track.kind == "audio" or VIDEO_TRANSITIONS[tr_in.type][1] == "Disolución"
                code = "D   " if dissolve else "W001"
                if code != "D   " and tr_in.type != "wipe":
                    warnings.append(f"La transición de {clip.name} se escribe como barrido estándar.")
                lines.append(f"{event:03d}  {reel:<8} {chan:<5} {code} {tr_in.duration:03d} {tc(s_in)} {tc(s_out)} "
                             f"{tc(rec_start + offset)} {tc(rec_end + offset)}")
            else:
                lines.append(f"{event:03d}  {reel:<8} {chan:<5} C        {tc(s_in)} {tc(s_out)} "
                             f"{tc(rec_start + offset)} {tc(rec_end + offset)}")
            if clip.speed != 1.0 and clip.generator is None:
                fps_val = nominal_rate(n, d) * clip.speed * (-1 if clip.reverse else 1)
                lines.append(f"M2   {reel:<8} {fps_val:05.1f}      {tc(s_in)}")
            lines.append(f"* FROM CLIP NAME: {name}")
            if media is not None and media.path:
                lines.append(f"* SOURCE FILE: {media.path}")
            lines.append("")
    Path(path).write_text("\n".join(lines), encoding="utf-8", newline="\r\n")
    return list(dict.fromkeys(warnings))


def import_edl(project: Project, path: str, fps_num: int = 25, fps_den: int = 1, width: int = 1920,
               height: int = 1080, media_search: str | None = None) -> tuple[Sequence, list[str]]:
    from ..render.media import probe
    warnings: list[str] = []
    text = Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
    title = next((l.split(":", 1)[1].strip() for l in text if l.upper().startswith("TITLE:")), Path(path).stem)
    if any(EVENT_RE.match(l.strip()) for l in text) is False:
        raise ValueError("El archivo no contiene eventos EDL válidos")
    events: list[dict] = []
    for raw in text:
        line = raw.strip()
        m = EVENT_RE.match(line)
        if m:
            events.append(dict(num=int(m[1]), reel=m[2], chan=m[3].upper(), kind=m[4].upper(),
                               dur=int(m[5]) if m[5] else 0,
                               s_in=tc_to_frames(m[6], fps_num, fps_den), s_out=tc_to_frames(m[7], fps_num, fps_den),
                               r_in=tc_to_frames(m[8], fps_num, fps_den), r_out=tc_to_frames(m[9], fps_num, fps_den),
                               name=None, file=None, speed=None))
            continue
        if not events:
            continue
        upper = line.upper()
        if upper.startswith("* FROM CLIP NAME:"):
            for e in reversed(events):
                if e["num"] != events[-1]["num"]:
                    break
                e["name"] = line.split(":", 1)[1].strip()
        elif upper.startswith("* SOURCE FILE:"):
            for e in reversed(events):
                if e["num"] != events[-1]["num"]:
                    break
                e["file"] = line.split(":", 1)[1].strip()
        elif upper.startswith("M2"):
            parts = line.split()
            if len(parts) >= 3:
                try:
                    events[-1]["speed"] = float(parts[2])
                except ValueError:
                    pass
    if not events:
        raise ValueError("El archivo no contiene eventos EDL válidos")
    origin = min(e["r_in"] for e in events)
    seq = Sequence(title, width, height, fps_num, fps_den, video_tracks=[Track("video", "V1")],
                   audio_tracks=[Track("audio", "A1"), Track("audio", "A2")])
    project.add_sequence(seq)
    base = nominal_rate(fps_num, fps_den)
    cache: dict[str, MediaItem] = {}

    def get_media(e) -> MediaItem | None:
        key = e["file"] or e["name"] or e["reel"]
        if e["reel"].upper() == "BL" and not e["file"]:
            return None
        if key in cache:
            return cache[key]
        path_guess = e["file"]
        candidates = []
        if path_guess:
            candidates.append(Path(path_guess))
            candidates.append(Path(media_search or Path(path).parent) / Path(path_guess).name)
        if e["name"]:
            candidates.append(Path(media_search or Path(path).parent) / e["name"])
        found = next((c for c in candidates if c.exists()), None)
        existing = next((m for m in project.media if m.name == (e["name"] or "") or (m.path and m.path == path_guess)), None)
        if existing is not None:
            media = existing
        elif found is not None:
            media = probe(str(found))
            project.media.append(media)
        else:
            media = MediaItem("video", path_guess or "", e["name"] or e["reel"], fps=fps_num / fps_den, duration=10800.0,
                              has_video=True, has_audio=True, width=width, height=height, channels=2, sample_rate=48000)
            project.media.append(media)
            warnings.append(f"Medio sin conexión: {media.name}")
        cache[key] = media
        return media

    last_clip: dict[str, Clip] = {}
    for e in events:
        duration = e["r_out"] - e["r_in"]
        if duration <= 0:
            continue
        media = get_media(e)
        targets = []
        if e["chan"] in ("V", "AA/V", "B"):
            targets.append(("video", seq.video_tracks[0]))
        if e["chan"] in ("A", "AA", "AA/V", "B"):
            targets.append(("audio", seq.audio_tracks[0]))
        if e["chan"] == "A2":
            targets.append(("audio", seq.audio_tracks[1]))
        link = None
        for kind, track in targets:
            clip = Clip(kind, media.id if media else None, e["r_in"] - origin, duration, e["s_in"],
                        e["name"] or e["reel"])
            if media is None:
                if kind != "video":
                    continue
                clip.generator = Effect("color_matte")
                clip.generator.params["color"].value = "#000000"
            if e["speed"]:
                clip.speed = max(0.01, abs(e["speed"]) / base)
                clip.reverse = e["speed"] < 0
            if len(targets) > 1:
                link = link or new_id()
                clip.link_id = link
            track.clips.append(clip)
            prev = last_clip.get(track.id)
            if e["kind"] != "C" and prev is not None and prev.end == clip.start:
                if kind == "video":
                    type_ = "cross_dissolve" if e["kind"] == "D" else "wipe"
                else:
                    type_ = "constant_power"
                track.transitions.append(Transition(type_, prev.id, clip.id, max(2, e["dur"]), "start"))
            last_clip[track.id] = clip
    seq.normalize()
    return seq, warnings
