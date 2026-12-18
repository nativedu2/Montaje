"""Singing shots for videoclips: the singer's lips follow the song.

1. The vocals are separated from the song once with Demucs (htdemucs, MIT) and cached next to the AI output.
2. For each timeline clip that sings, the piece of the AI shot it shows is cut (at the clip's speed) and the piece of the
   vocals that sounds under it is taken.
3. MuseTalk (tasks_lipsync) moves the mouth to those vocals. Clips where the voice is silent are skipped, so the mouth
   rests during instrumental bars.

job: {"song": path, "min_voice_db": -38,
      "items": [{"id", "video", "src_start", "src_seconds", "song_start", "seconds", "out"}]}
result: {"items": [{"id", "out" or null, "skipped": "silencio" | "sin cara" | "", "faces": n}]}
"""
from __future__ import annotations

import hashlib
import math
import os
import re
from pathlib import Path

import numpy as np

from ..paths import ai_output_dir
from .catalog import LIP_FPS
from .models import best_device, prepare_environment


def _digest(path: str) -> str:
    h = hashlib.sha1()
    st = os.stat(path)
    h.update(f"{path}|{st.st_size}|{int(st.st_mtime)}".encode())
    return h.hexdigest()[:16]


def _read_audio(path: str):
    import av
    with av.open(path) as c:
        s = c.streams.audio[0]
        rate = s.rate or 44100
        res = av.AudioResampler(format="fltp", layout="stereo", rate=rate)
        chunks = []
        for frame in c.decode(s):
            for f in res.resample(frame):
                chunks.append(f.to_ndarray())
        for f in res.resample(None):
            chunks.append(f.to_ndarray())
    return (np.concatenate(chunks, axis=1) if chunks else np.zeros((2, 0), np.float32)), rate


def vocals(song: str, progress) -> tuple[np.ndarray, int]:
    """Mono vocals of the song (cached), and their sample rate."""
    import soundfile as sf
    cache = ai_output_dir() / f"voz_{_digest(song)}.wav"
    if cache.exists():
        data, rate = sf.read(str(cache), dtype="float32")
        return data, rate
    import torch
    try:
        from demucs.apply import apply_model
        from demucs.pretrained import get_model
    except ImportError as e:
        raise RuntimeError("Falta Demucs (separar la voz de la canción). Ejecuta IA → Instalar el sonido y la voz con IA.") from e
    progress(0.02, "Separando la voz de la canción (Demucs, una sola vez)")
    model = get_model("htdemucs")
    device = best_device()
    model.to(device).eval()
    wav, rate = _read_audio(song)
    if rate != model.samplerate:
        import torchaudio
        wav = torchaudio.functional.resample(torch.from_numpy(wav), rate, model.samplerate).numpy()
        rate = model.samplerate
    x = torch.from_numpy(wav).float()
    ref = x.mean(0)
    mean, std = ref.mean(), ref.std() + 1e-8
    with torch.inference_mode():
        out = apply_model(model, ((x - mean) / std)[None].to(device), device=device, split=True, overlap=0.25, progress=False)[0]
    voc = (out[model.sources.index("vocals")] * std + mean).cpu().numpy().mean(axis=0).astype(np.float32)
    sf.write(str(cache), voc, rate, subtype="FLOAT")
    del model
    if device == "cuda":
        torch.cuda.empty_cache()
    return voc, rate


def _cut_video(video: str, start: float, src_seconds: float, seconds: float, out: str) -> bool:
    """The part of the shot the clip shows, retimed to the clip's length, at LIP_FPS."""
    import av
    from .tasks_video import write_video
    frames, times = [], []
    with av.open(video) as c:
        vs = c.streams.video[0]
        offset = float(c.start_time / av.time_base) if c.start_time else 0.0
        if start > 1.0:
            c.seek(int((start + offset - 1.0) / float(vs.time_base)), stream=vs, backward=True)
        for frame in c.decode(vs):
            t = (float(frame.time) if frame.time is not None else 0.0) - offset
            if t < start - 0.1:
                continue
            if t > start + src_seconds + 0.1:
                break
            frames.append(frame.to_ndarray(format="rgb24"))
            times.append(t)
    if not frames:
        return False
    n = max(1, int(round(seconds * LIP_FPS)))
    picked = []
    for i in range(n):
        want = start + (i / LIP_FPS) * (src_seconds / max(seconds, 1e-6))
        k = min(range(len(times)), key=lambda j: abs(times[j] - want))
        picked.append(frames[k])
    write_video(out, picked, LIP_FPS, comment="Montaje: tramo para sincronizar labios")
    return True


def run(job, progress):
    prepare_environment()
    import soundfile as sf
    from . import tasks_lipsync
    voc, rate = vocals(job["song"], progress)
    min_db = float(job.get("min_voice_db", -38))
    work, results = [], []
    tmp = ai_output_dir() / "labios_tmp"
    tmp.mkdir(parents=True, exist_ok=True)
    for item in job["items"]:
        a = int(float(item["song_start"]) * rate)
        b = a + int(float(item["seconds"]) * rate)
        seg = voc[max(0, a):max(0, b)]
        level = 20 * math.log10(float(np.sqrt((seg ** 2).mean())) + 1e-9) if len(seg) else -120
        if level < min_db:
            results.append({"id": item["id"], "out": None, "skipped": "silencio", "faces": 0})
            continue
        safe = re.sub(r"[^\w-]", "_", str(item["id"]))  # ids carry ":" (sequence:clip), not valid in Windows names
        wav = str(tmp / f"{safe}.wav")
        clip = str(tmp / f"{safe}.mp4")
        sf.write(wav, seg, rate)
        if not _cut_video(item["video"], float(item["src_start"]), float(item["src_seconds"]), float(item["seconds"]), clip):
            results.append({"id": item["id"], "out": None, "skipped": "sin vídeo", "faces": 0})
            continue
        work.append({"id": item["id"], "video": clip, "audio": wav, "out": item["out"], "seconds": float(item["seconds"])})
    if work:
        base = 0.15

        def sub(v, m=""):
            progress(base + 0.84 * float(v), m or "Moviendo los labios con la voz")
        report = tasks_lipsync.run({"items": [{k: w[k] for k in ("video", "audio", "out", "seconds")} for w in work]}, sub)
        for w, r in zip(work, report.get("items", [])):
            faces = int(r.get("frames_with_face", 0))
            results.append({"id": w["id"], "out": w["out"] if faces else None, "skipped": "" if faces else "sin cara", "faces": faces})
        for w in work:
            for f in (w["video"], w["audio"]):
                try:
                    os.remove(f)
                except OSError:
                    pass
    progress(1.0, "Terminado")
    return {"items": results}
