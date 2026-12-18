"""The video tasks (same jobs as tasks_video) carried out by ComfyUI. The worker uses these when ComfyUI is installed."""
from __future__ import annotations

import os

import numpy as np

from . import comfy
from .catalog import WAN14_FPS, WAN22_FPS, WAN_FPS
from .models import require_gpu
from .tasks_video import join_parts, pinned_memory_error, write_video


def _read(path) -> np.ndarray:
    import cv2
    img = cv2.imdecode(np.fromfile(str(path), np.uint8), cv2.IMREAD_COLOR)  # fromfile: paths with accents on Windows
    if img is None:
        raise RuntimeError(f"No se pudo leer el fotograma {path}")
    return cv2.cvtColor(img, cv2.COLOR_BGR2RGB)


def _frames(paths):
    for p in paths:
        yield _read(p)


def _save(paths, out: str, fps: int, last: str | None = None):
    if last:
        # The picture first: a finished video file must always have its last frame next to it.
        import shutil
        shutil.copyfile(paths[-1], last + ".part")
        os.replace(last + ".part", last)
    write_video(out, _frames(paths), fps)
    for p in paths:
        try:
            os.unlink(p)
        except OSError:
            pass


class _Session:
    """One ComfyUI server for the whole job; if Windows refuses locked memory it restarts once without it."""

    def __init__(self, progress):
        self.progress = progress
        self.pinned = True
        self.server = None

    def __enter__(self):
        self.server = comfy.Server(lambda t: self.progress(0.06, t), self.pinned).__enter__()
        return self

    def __exit__(self, *exc):
        if self.server:
            self.server.stop()

    def run(self, workflow, on_step, label, on_node=lambda node: None):
        try:
            return self.server.run(workflow, on_step, on_node)
        except Exception as e:
            if not (self.pinned and pinned_memory_error(e)):
                raise
            self.progress(None, f"{label}: memoria bloqueada insuficiente, sigo sin ella")
            self.server.stop()
            self.pinned = False
            self.server = comfy.Server(lambda t: None, False).__enter__()
            return self.server.run(workflow, on_step, on_node)


def _reporter(progress, total):
    last = [0.0]

    def report(value, message):
        if value is None:
            value = last[0]
        last[0] = value
        progress(value, message)
    return report


def _stretches(job, progress, engine, fps, build):
    """Shared loop: items made of stretches; each stretch after the first starts from the previous last frame."""
    gpu = require_gpu()
    items = job["items"]
    progress(0.01, "Comprobando los modelos de ComfyUI")
    names = comfy.ensure_models(engine, lambda got: progress(0.01, f"Descargando {got}. La GPU se usa después."))
    report = _reporter(progress, 1)
    total = sum(len(i.get("segments") or [i["frames"]]) * build.steps(i) for i in items)
    done = 0
    with _Session(report) as session:
        report(0.06, f"ComfyUI listo en {gpu}")
        for n, item in enumerate(items):
            segments = item.get("segments") or [int(item["frames"])]
            steps = build.steps(item)
            image, parts = item.get("image"), []
            for s, frames in enumerate(segments):
                count = len(segments)
                part, last = f"{item['out']}.tramo{s:02d}.mp4", f"{item['out']}.tramo{s:02d}.png"
                label = f"Plano {n + 1} de {len(items)}" + (f", tramo {s + 1} de {count}" if count > 1 else "")
                base = done
                report(0.07 + 0.92 * base / total, label)
                if not os.path.exists(part):
                    uploaded = session.server.upload(image) if image else None

                    state = {"offset": 0, "last": 0}

                    def on_step(value, maximum, base=base, label=label, state=state):
                        # Two samplers in a row (the 14B's two experts) each count from 1: carry the first one's steps.
                        if value < state["last"]:
                            state["offset"] += state["last"]
                        state["last"] = value
                        done_here = min(steps, state["offset"] + value)
                        report(0.07 + 0.92 * (base + done_here) / total, f"{label}: paso {done_here} de {steps}")
                    wf = build(names, item, int(frames), int(item["seed"]) + s, uploaded, f"montaje_{os.getpid()}_{n}_{s}")

                    def on_node(node, base=base, label=label):
                        # After the last step the picture still has to be decoded and saved: say so, so it doesn't
                        # look stuck on "paso 4 de 4".
                        where = 0.07 + 0.92 * (base + steps) / total
                        if node == "decode":
                            report(where, f"{label}: convirtiendo en imágenes (puede tardar un poco)")
                        elif node == "save":
                            report(where, f"{label}: guardando fotogramas")
                    paths = session.run(wf, on_step, label, on_node)
                    _save(paths, part, fps, last)
                done += steps
                parts.append(part)
                image = last if build.chains else item.get("image")
            report(0.07 + 0.92 * done / total, f"Plano {n + 1} de {len(items)}: uniendo")
            join_parts(parts, item["out"], fps)
            for s in range(len(segments)):
                for leftover in (f"{item['out']}.tramo{s:02d}.mp4", f"{item['out']}.tramo{s:02d}.png"):
                    if os.path.exists(leftover):
                        os.unlink(leftover)
    progress(1.0, "Vídeo listo")


class _Wan22:
    chains = True

    @staticmethod
    def steps(item):
        return int(item["steps"])

    def __call__(self, names, item, frames, seed, image, prefix):
        return comfy.wan22_workflow(names, item["prompt"], item["negative"], item["width"], item["height"], frames,
                                    item["steps"], item["guidance"], seed, image, prefix)


class _Wan21:
    chains = False

    @staticmethod
    def steps(item):
        return int(item["steps"])

    def __call__(self, names, item, frames, seed, image, prefix):
        return comfy.wan21_workflow(names, item["prompt"], item["negative"], item["width"], item["height"], frames,
                                    item["steps"], item["guidance"], seed, prefix)


class _Wan21Photo:
    chains = True

    @staticmethod
    def steps(item):
        return max(1, int(int(item["steps"]) * float(item["strength"])))

    def __call__(self, names, item, frames, seed, image, prefix):
        return comfy.wan21_photo_workflow(names, item["prompt"], item["negative"], item["width"], item["height"], frames,
                                          item["steps"], item["guidance"], seed, image, item["strength"], prefix)


class _Wan22Turbo:
    chains = True

    @staticmethod
    def steps(item):
        return int(item["steps"])

    def __call__(self, names, item, frames, seed, image, prefix):
        return comfy.wan22_workflow(names, item["prompt"], item["negative"], item["width"], item["height"], frames,
                                    item["steps"], item["guidance"], seed, image, prefix, turbo=True)


def run_wan22_turbo(job, progress):
    """Wan 2.2 5B Turbo: 4 steps, whole in 8 GB, 720p (Rápida)."""
    if not comfy.gguf_node_installed():
        raise RuntimeError("Falta el complemento ComfyUI-GGUF. Pulsa Actualizar IA en el Estudio IA para instalarlo.")
    _stretches(job, progress, "wan22t", WAN22_FPS, _Wan22Turbo())


class _Wan14:
    chains = True

    @staticmethod
    def steps(item):
        return 4

    def __call__(self, names, item, frames, seed, image, prefix):
        return comfy.wan14_workflow(names, item["prompt"], item["negative"], item["width"], item["height"], frames, seed,
                                    image, prefix)


def run_wan14(job, progress):
    """Wan 2.2 A14B with LightX2V: 4 steps per stretch, from text or a photo, long shots chained (Máxima)."""
    if not comfy.gguf_node_installed():
        raise RuntimeError("Falta el complemento ComfyUI-GGUF. Pulsa Actualizar IA en el Estudio IA para instalarlo.")
    _stretches(job, progress, "wan14", WAN14_FPS, _Wan14())


def run(job, progress):
    """Wan 2.1 1.3B, text to video (Borrador)."""
    _stretches(job, progress, "wan21", WAN_FPS, _Wan21())


def run_photo(job, progress):
    """Wan 2.1 1.3B from a photo (Borrador)."""
    _stretches(job, progress, "wan21", WAN_FPS, _Wan21Photo())


def run_wan22(job, progress):
    """Wan 2.2 5B, from text or a photo, long shots in chained stretches (Normal and Alta)."""
    _stretches(job, progress, "wan22", WAN22_FPS, _Wan22())


# ------------------------------------------------------------------ smooth slow motion
def _chunk_file(frames: list, fps, folder) -> str:
    """Writes source frames as a near-lossless clip in ComfyUI's input folder; returns its name there."""
    import uuid
    name = f"montaje_lenta_{uuid.uuid4().hex[:10]}.mp4"
    write_video(str(folder / name), iter(frames), fps, comment="Montaje: tramo para cámara lenta")
    return name


def source_frames(path: str, start: float, end: float):
    """RGB frames of a file between two times, and its frame rate (a Fraction)."""
    import av
    with av.open(path) as c:
        vs = next(s for s in c.streams.video if not (s.disposition & av.stream.Disposition.attached_pic))
        vs.thread_type = "AUTO"
        rate = vs.average_rate or vs.guessed_rate
        offset = float(c.start_time / av.time_base) if c.start_time else 0.0
        if start > 1.0:
            c.seek(int((start + offset - 1.0) / float(vs.time_base)), stream=vs, backward=True)
        frames = []
        for frame in c.decode(vs):
            t = (float(frame.time) if frame.time is not None else 0.0) - offset
            if t < start - 0.5 / float(rate):
                continue
            if t > end + 0.5 / float(rate):
                break
            frames.append(frame.to_ndarray(format="rgb24"))
    return frames, rate


def run_interpolate(job, progress):
    """job: video, start, end (seconds), multiplier, out. Writes the stretch with new frames in between, at
    multiplier times the frame rate: the same duration, so the editor can slow it down without repeating frames."""
    from fractions import Fraction
    from .catalog import INTERP_CHUNK
    progress(0.01, "Comprobando el modelo de cámara lenta")
    model = comfy.ensure_interpolation_model(lambda got: progress(0.01, f"Descargando {got}"))
    frames, rate = source_frames(job["video"], float(job["start"]), float(job["end"]))
    if len(frames) < 2:
        raise RuntimeError("El tramo es demasiado corto para la cámara lenta.")
    n = int(job["multiplier"])
    chunks = []
    i = 0
    while i < len(frames) - 1:
        chunks.append((i, min(len(frames), i + INTERP_CHUNK + 1)))
        i += INTERP_CHUNK
    report = _reporter(progress, 1)
    out_frames: list[str] = []
    keep = []
    with _Session(report) as session:
        folder = comfy.base_dir() / "input"
        for k, (a, b) in enumerate(chunks):
            report(0.05 + 0.9 * k / len(chunks), f"Cámara lenta ×{n}: tramo {k + 1} de {len(chunks)}")
            name = _chunk_file(frames[a:b], rate, folder)
            keep.append(folder / name)

            def on_step(value, maximum, k=k):
                report(0.05 + 0.9 * (k + value / max(1, maximum)) / len(chunks),
                       f"Cámara lenta ×{n}: tramo {k + 1} de {len(chunks)}")
            paths = session.run(comfy.interpolation_workflow(model, name, n, f"montaje_lenta_{os.getpid()}_{k}"),
                                on_step, "Cámara lenta")
            # Each chunk starts on the frame the previous one ended with.
            out_frames += [str(p) for p in (paths if k == 0 else paths[1:])]
    report(0.96, "Guardando")
    out_rate = Fraction(rate) * n
    _save(out_frames, job["out"], out_rate)
    for f in keep:
        try:
            f.unlink()
        except OSError:
            pass
    progress(1.0, "Cámara lenta lista")
    return {"out": job["out"], "frames": len(out_frames), "fps": float(out_rate)}
