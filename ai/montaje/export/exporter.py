"""Exports a sequence to a media file. The engine is GUI-free so it also works from the terminal."""
from __future__ import annotations

import os

os.environ.setdefault("SVT_LOG", "1")

from dataclasses import dataclass, field
from fractions import Fraction
from pathlib import Path
from typing import Callable, Optional

import av
import cv2
import numpy as np

from ..core.model import Project, Sequence
from ..render.audio import AudioEngine
from ..render.compositor import Renderer
from ..render.media import MediaPool


@dataclass
class Preset:
    key: str
    label: str
    ext: str
    container: Optional[str] = None
    vcodec: Optional[str] = None
    pix_fmt: str = "yuv420p"
    acodec: Optional[str] = "aac"
    vopts: dict = field(default_factory=dict)
    audio_bitrate: int = 320_000
    crf: Optional[int] = None
    kind: str = "av"  # av | audio | images | still


PRESETS = {p.key: p for p in [
    Preset("h264", "H.264 MP4 (alta calidad)", "mp4", "mp4", "libx264", crf=18, vopts={"preset": "medium"}),
    Preset("h264_fast", "H.264 MP4 (borrador rápido)", "mp4", "mp4", "libx264", crf=24, vopts={"preset": "veryfast"}, audio_bitrate=192_000),
    Preset("youtube_1080", "Web 1080p H.264", "mp4", "mp4", "libx264", crf=20, vopts={"preset": "slow"}),
    Preset("h265", "H.265/HEVC MP4", "mp4", "mp4", "libx265", crf=22, vopts={"preset": "medium", "tag": "hvc1"}),
    # The NVIDIA card's encoder: several times faster, quality set with CQ (like CRF). Only listed if it really opens.
    Preset("h264_nvenc", "H.264 MP4 con la GPU NVIDIA (NVENC)", "mp4", "mp4", "h264_nvenc", crf=19,
           vopts={"preset": "p5", "tune": "hq", "rc": "vbr", "b:v": "0", "spatial-aq": "1"}),
    Preset("hevc_nvenc", "H.265/HEVC MP4 con la GPU NVIDIA (NVENC)", "mp4", "mp4", "hevc_nvenc", crf=21,
           vopts={"preset": "p5", "tune": "hq", "rc": "vbr", "b:v": "0", "spatial-aq": "1", "tag": "hvc1"}),
    Preset("prores_422", "Apple ProRes 422 MOV", "mov", "mov", "prores_ks", "yuv422p10le", "pcm_s16le", {"profile": "2"}),
    Preset("prores_hq", "Apple ProRes 422 HQ MOV", "mov", "mov", "prores_ks", "yuv422p10le", "pcm_s16le", {"profile": "3"}),
    Preset("prores_4444", "Apple ProRes 4444 MOV", "mov", "mov", "prores_ks", "yuv444p10le", "pcm_s16le", {"profile": "4"}),
    Preset("dnxhr_hq", "DNxHR HQ MOV", "mov", "mov", "dnxhd", "yuv422p", "pcm_s16le", {"profile": "dnxhr_hq"}),
    Preset("dnxhr_sq", "DNxHR SQ MXF", "mxf", "mxf", "dnxhd", "yuv422p", "pcm_s16le", {"profile": "dnxhr_sq"}),
    Preset("vp9", "VP9 WebM", "webm", "webm", "libvpx-vp9", "yuv420p", "libopus", {"row-mt": "1", "deadline": "good", "cpu-used": "3"}, 160_000, crf=30),
    Preset("av1", "AV1 MP4", "mp4", "mp4", "libsvtav1", "yuv420p", "aac", {"preset": "8"}, crf=30),
    Preset("mpeg2", "MPEG-2", "mpg", "mpeg", "mpeg2video", "yuv420p", "mp2", audio_bitrate=224_000),
    Preset("wav", "Solo audio WAV", "wav", "wav", None, acodec="pcm_s16le", kind="audio"),
    Preset("aac", "Solo audio AAC", "m4a", "ipod", None, acodec="aac", kind="audio"),
    Preset("mp3", "Solo audio MP3", "mp3", "mp3", None, acodec="libmp3lame", kind="audio"),
    Preset("flac", "Solo audio FLAC", "flac", "flac", None, acodec="flac", kind="audio"),
    Preset("ac3", "Solo audio AC-3 (Dolby Digital, para 5.1)", "ac3", "ac3", None, acodec="ac3", kind="audio",
           audio_bitrate=640_000),
    Preset("png_seq", "Secuencia de imágenes PNG", "png", kind="images"),
    Preset("jpg_seq", "Secuencia de imágenes JPEG", "jpg", kind="images"),
    Preset("png_still", "Fotograma actual PNG", "png", kind="still"),
]}


@dataclass
class ExportSettings:
    preset: str = "h264"
    output: str = ""
    start: Optional[int] = None  # frames; None = in point or sequence start
    end: Optional[int] = None
    width: Optional[int] = None
    height: Optional[int] = None
    crf: Optional[int] = None
    video_bitrate: Optional[int] = None  # bits per second, overrides CRF
    audio_bitrate: Optional[int] = None
    include_video: bool = True
    include_audio: bool = True
    still_frame: Optional[int] = None
    burn_captions: bool = False  # draw the subtitles into the picture
    srt_sidecar: bool = False    # write name.srt next to the file


class ExportCancelled(Exception):
    pass


_HW_OK: dict[str, bool] = {}


def hardware_encoder_works(name: str) -> bool:
    """FFmpeg lists NVENC even without an NVIDIA card or driver, so a tiny frame is really encoded once."""
    if name not in _HW_OK:
        try:
            ctx = av.codec.CodecContext.create(name, "w")
            ctx.width, ctx.height, ctx.pix_fmt = 256, 256, "yuv420p"
            ctx.time_base = Fraction(1, 25)
            ctx.open()
            frame = av.VideoFrame(256, 256, "yuv420p")
            frame.pts = 0
            ctx.encode(frame)
            ctx.encode(None)
            _HW_OK[name] = True
        except Exception:
            _HW_OK[name] = False
    return _HW_OK[name]


def available_presets() -> list[Preset]:
    """Only the presets whose encoders exist in the installed FFmpeg build (and, for the GPU ones, on this machine)."""
    out = []
    for p in PRESETS.values():
        ok = True
        for name in (p.vcodec, p.acodec if p.kind in ("av", "audio") else None):
            if name:
                try:
                    av.codec.Codec(name, "w")
                except Exception:
                    ok = False
        if ok and p.vcodec and p.vcodec.endswith("_nvenc"):
            ok = hardware_encoder_works(p.vcodec)
        if ok:
            out.append(p)
    return out


STEREO_ONLY = {"libmp3lame", "mp2"}


def audio_layout(seq, preset) -> str:
    """"5.1" when the sequence is 5.1 and the codec can carry it; otherwise stereo (5.1 is folded down)."""
    return "5.1" if getattr(seq, "audio_layout", "stereo") == "5.1" and preset.acodec not in STEREO_ONLY else "stereo"


def export_range(seq: Sequence, settings: ExportSettings) -> tuple[int, int]:
    a = settings.start if settings.start is not None else (seq.in_point if seq.in_point is not None else 0)
    default_end = seq.out_point if seq.out_point is not None else seq.duration
    b = settings.end if settings.end is not None else default_end
    return max(0, a), max(a, b)


def _prepare_video_stream(container, preset: Preset, seq: Sequence, w: int, h: int, s: ExportSettings):
    rate = Fraction(seq.fps_num, seq.fps_den)
    stream = container.add_stream(preset.vcodec, rate=rate)
    stream.width, stream.height = w, h
    stream.pix_fmt = preset.pix_fmt
    options = dict(preset.vopts)
    tag = options.pop("tag", None)
    if tag:
        stream.codec_context.codec_tag = tag
    if s.video_bitrate:
        stream.bit_rate = s.video_bitrate
        if preset.vcodec.endswith("_nvenc"):
            options.pop("b:v", None)  # "0" means "no limit, use CQ"; a chosen bit rate replaces that
        if preset.vcodec in ("libvpx-vp9",):
            options["b:v"] = str(s.video_bitrate)
    else:
        crf = s.crf if s.crf is not None else preset.crf
        if crf is not None and preset.vcodec.endswith("_nvenc"):
            options["cq"] = str(crf)
        elif crf is not None:
            options["crf"] = str(crf)
            if preset.vcodec == "libvpx-vp9":
                options["b:v"] = "0"
        elif preset.vcodec == "mpeg2video":
            stream.bit_rate = int(w * h * float(rate) * 0.25)
    if preset.vcodec == "libx265":
        options["x265-params"] = "log-level=error"
    stream.options = options
    cc = stream.codec_context
    cc.time_base = Fraction(seq.fps_den, seq.fps_num)
    cc.colorspace = 1
    cc.color_primaries = 1
    cc.color_trc = 1
    cc.color_range = 1
    if preset.vcodec == "dnxhd" and h % 2:
        raise ValueError("DNx requiere altura par")
    return stream


def run_export(project: Project, seq: Sequence, s: ExportSettings,
               progress: Callable[[float, str], None] | None = None,
               cancelled: Callable[[], bool] | None = None) -> str:
    preset = PRESETS[s.preset]
    out = Path(s.output)
    if preset.kind in ("av", "audio") and out.suffix.lower() != f".{preset.ext}":
        out = out.with_suffix(f".{preset.ext}")
    out.parent.mkdir(parents=True, exist_ok=True)
    pool = MediaPool()
    report = progress or (lambda p, m: None)
    stop = cancelled or (lambda: False)
    try:
        if s.srt_sidecar and seq.captions and preset.kind != "still":
            from ..core.captions import write_srt
            a, _ = export_range(seq, s)
            write_srt(out.with_suffix(".srt") if out.suffix else out / "subtitulos.srt", seq.captions, seq.fps, a)
        if preset.kind == "still":
            return _export_still(project, seq, s, out, pool)
        if preset.kind == "images":
            return _export_images(project, seq, s, preset, out, pool, report, stop)
        return _export_av(project, seq, s, preset, out, pool, report, stop)
    finally:
        pool.close()


def _output_size(seq, s, preset) -> tuple[int, int]:
    w = s.width or seq.width
    h = s.height or seq.height
    if preset.pix_fmt in ("yuv420p", "yuv422p", "yuv422p10le"):
        w += w % 2
    if preset.pix_fmt in ("yuv420p",):
        h += h % 2
    return w, h


def _captioned(rgb, seq, frame, s):
    if not s.burn_captions or not seq.captions:
        return rgb
    from ..render.captions import overlay
    return overlay(rgb, seq, frame)


def _resize_if_needed(rgb, w, h):
    if rgb.shape[1] == w and rgb.shape[0] == h:
        return rgb
    interp = cv2.INTER_AREA if w < rgb.shape[1] else cv2.INTER_CUBIC
    return cv2.resize(rgb, (w, h), interpolation=interp)


def _export_still(project, seq, s, out, pool):
    r = Renderer(project, 1.0, pool)
    frame = s.still_frame if s.still_frame is not None else seq.playhead
    rgb = _captioned(r.render(seq, frame), seq, frame, s)
    ok, data = cv2.imencode(".png", cv2.cvtColor(rgb, cv2.COLOR_RGB2BGR))
    if not ok:
        raise ValueError("No se pudo codificar el PNG")
    data.tofile(str(out))
    return str(out)


def _export_images(project, seq, s, preset, out, pool, report, stop):
    r = Renderer(project, 1.0, pool)
    a, b = export_range(seq, s)
    if b <= a:
        raise ValueError("El intervalo de exportación está vacío")
    out = out if out.suffix else out / f"frame.{preset.ext}"
    w = s.width or seq.width
    h = s.height or seq.height
    stem = out.stem
    for i, f in enumerate(range(a, b)):
        if stop():
            raise ExportCancelled()
        rgb = _captioned(_resize_if_needed(r.render(seq, f), w, h), seq, f, s)
        ok, data = cv2.imencode(out.suffix, cv2.cvtColor(rgb, cv2.COLOR_RGB2BGR))
        if not ok:
            raise ValueError("No se pudo codificar la imagen")
        data.tofile(str(out.with_name(f"{stem}_{i:06d}{out.suffix}")))
        report((i + 1) / (b - a), f"Fotograma {i + 1}/{b - a}")
    return str(out.parent)


def _export_av(project, seq, s, preset, out, pool, report, stop):
    a, b = export_range(seq, s)
    if b <= a:
        raise ValueError("El intervalo de exportación está vacío")
    want_video = preset.kind == "av" and s.include_video and preset.vcodec
    want_audio = s.include_audio and preset.acodec
    if not want_video and not want_audio:
        raise ValueError("No hay nada que exportar")
    w, h = _output_size(seq, s, preset)
    tmp = out.with_name(out.stem + ".partial" + out.suffix)
    container = av.open(str(tmp), "w", format=preset.container)
    vstream = astream = None
    try:
        if want_video:
            vstream = _prepare_video_stream(container, preset, seq, w, h, s)
        if want_audio:
            layout = audio_layout(seq, preset)
            rate = seq.sample_rate
            astream = container.add_stream(preset.acodec, rate=rate, layout=layout)
            if preset.acodec not in ("pcm_s16le", "flac"):
                astream.bit_rate = s.audio_bitrate or preset.audio_bitrate
            resampler = av.AudioResampler(format=astream.codec_context.format or "s16",
                                          layout=layout, rate=rate)
            audio_pts = 0
        renderer = Renderer(project, 1.0, pool)
        engine = AudioEngine(project, pool)
        sr, fps = seq.sample_rate, seq.fps
        total = b - a

        def write_audio(frame_a, frame_b):
            nonlocal audio_pts
            s0 = int(round(frame_a * sr / fps))
            s1 = int(round(frame_b * sr / fps))
            pos = s0
            while pos < s1:
                count = min(4096, s1 - pos)
                data = engine.mix_channels(seq, pos, count) if layout == "5.1" else engine.mix(seq, pos, count)
                data = np.clip(data, -1, 1)
                af = av.AudioFrame.from_ndarray(np.ascontiguousarray(data.T).astype(np.float32), format="fltp", layout=layout)
                af.sample_rate = sr
                af.time_base = Fraction(1, sr)
                af.pts = audio_pts
                audio_pts += count
                for rf in resampler.resample(af):
                    for pkt in astream.encode(rf):
                        container.mux(pkt)
                pos += count

        for i, f in enumerate(range(a, b)):
            if stop():
                raise ExportCancelled()
            if vstream is not None:
                rgb = _captioned(_resize_if_needed(renderer.render(seq, f), w, h), seq, f, s)
                vf = av.VideoFrame.from_ndarray(rgb, format="rgb24")
                vf = vf.reformat(format=vstream.pix_fmt, dst_colorspace=1, dst_color_range=1,
                                 interpolation="BICUBIC")
                vf.colorspace = 1
                vf.color_range = 1
                vf.pts = i
                vf.time_base = Fraction(seq.fps_den, seq.fps_num)
                for pkt in vstream.encode(vf):
                    container.mux(pkt)
            if astream is not None:
                write_audio(f, f + 1)
            if i % 4 == 0 or i == total - 1:
                report((i + 1) / total, f"Fotograma {i + 1}/{total}")
        if vstream is not None:
            for pkt in vstream.encode():
                container.mux(pkt)
        if astream is not None:
            for rf in resampler.resample(None):
                for pkt in astream.encode(rf):
                    container.mux(pkt)
            for pkt in astream.encode():
                container.mux(pkt)
    except BaseException:
        container.close()
        tmp.unlink(missing_ok=True)
        raise
    container.close()
    tmp.replace(out)
    report(1.0, "Terminado")
    return str(out)
