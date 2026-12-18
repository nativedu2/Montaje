"""Turns a script into media files, running one AI process after another. Runs in the editor's environment.

Order matters on an 8 GB card and for the film itself: voices first (their length decides each shot's),
then video, then lips. Each result is stored under a hash of what produced it, so changing one shot
only regenerates that shot, and a stopped run carries on where it was.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import time
import wave
from fractions import Fraction
from pathlib import Path
from typing import Callable

import av
import numpy as np

from ..core.model import new_id
from ..paths import MODELS, ROOT, ai_output_dir, env_python, logs_dir, temp_dir, voices_dir
from .catalog import (DEFAULT_NEGATIVE, LIP_FPS, NATURAL_SAMPLE, NATURAL_VOICES, PHOTO_DEFAULT_PROMPT, PHOTO_PROFILES, PIPER_VOICES,
                      PROFILES, WAN_FPS, chained, engine, frames_for, photo_segments, photo_size, video_size)

IA_ENV = "ia"
VOICE_ENV = "voz"
TASK_ENV = {"tts": IA_ENV, "video": IA_ENV, "video_photo": IA_ENV, "video22": IA_ENV, "video14": IA_ENV, "video22t": IA_ENV, "lipsync": IA_ENV, "youtube": IA_ENV, "download": IA_ENV,
            "doctor": IA_ENV, "transcribe": IA_ENV, "interpolate": IA_ENV, "clone": VOICE_ENV, "clone_es": IA_ENV, "sound": IA_ENV, "enhance": IA_ENV, "sing": IA_ENV}


class PipelineError(Exception):
    """A failure whose message is meant for the user."""


class Cancelled(Exception):
    pass


def new_script() -> dict:
    return {"style": "", "characters": "", "negative": DEFAULT_NEGATIVE, "profile": "rapida", "aspect": "16:9", "clone_engine": "es",
            "make_sequence": False, "shots": []}


def random_seed() -> int:
    import secrets
    return secrets.randbelow(2_000_000_000) + 1


def new_shot(index: int = 0) -> dict:
    """A new shot with a random seed: each one comes out different. The seed is kept, so regenerating gives the same
    shot unless the seed is changed."""
    return {"id": new_id(), "prompt": "", "dialogue": "", "voice": "sharvard_f", "lipsync": True, "seconds": 4.0,
            "seed": random_seed(), "speed": 1.0, "photo": "", "photo_motion": "ai"}


def installed(env: str = IA_ENV) -> bool:
    return env_python(env).exists()


def _ia_package(name: str) -> bool:
    """Whether the AI environment's site-packages has a package (Lib on Windows, lib/pythonX.Y elsewhere)."""
    root = env_python(IA_ENV).parent.parent
    return any(root.glob(f"Lib/site-packages/{name}")) or any(root.glob(f"lib/python3*/site-packages/{name}"))


def spain_voices_installed() -> bool:
    """The F5 castellano engine."""
    return _ia_package("f5_tts")


def voice_cleanup_installed() -> bool:
    """MossFormer2's code ships with Montaje; it only needs this library in the AI environment."""
    return _ia_package("rotary_embedding_torch")


# ------------------------------------------------------------------ voices
def list_voices() -> list[dict]:
    """Cloned voices live in data/voces, one folder each, so that every project can use them."""
    out = []
    root = voices_dir()
    for folder in sorted(root.iterdir()):
        meta = folder / "voz.json"
        if meta.exists():
            try:
                info = json.loads(meta.read_text(encoding="utf-8"))
            except ValueError:
                continue
            info["id"] = "clon:" + folder.name
            info["reference"] = str(folder / "referencia.wav")
            out.append(info)
    return out


def voice_label(voice_id: str) -> str:
    if voice_id in PIPER_VOICES:
        return PIPER_VOICES[voice_id]["label"]
    if voice_id in NATURAL_VOICES:
        return NATURAL_VOICES[voice_id]["label"]
    for v in list_voices():
        if v["id"] == voice_id:
            return v["name"] + " (clonada)"
    return voice_id


def save_cloned_voice(name: str, samples: np.ndarray, rate: int, source: str, start: float, end: float) -> str:
    """Stores the selected audio with where it came from. The permission was confirmed in the dialog."""
    folder = voices_dir() / new_id()
    folder.mkdir(parents=True)
    peak = float(np.abs(samples).max()) or 1.0
    pcm = (samples / peak * 0.9 * 32767).astype(np.int16)
    with wave.open(str(folder / "referencia.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.tobytes())
    meta = {"name": name, "source": source, "start": round(start, 3), "end": round(end, 3),
            "permission_confirmed": True, "created": time.strftime("%Y-%m-%d %H:%M:%S")}
    (folder / "voz.json").write_text(json.dumps(meta, ensure_ascii=False, indent=1), encoding="utf-8")
    return "clon:" + folder.name


def _file_digest(path: str) -> str:
    h = hashlib.sha1()
    with open(path, "rb") as f:
        h.update(f.read(1 << 22))
    return h.hexdigest()


def _key(*parts) -> str:
    return hashlib.sha1(json.dumps(parts, ensure_ascii=False, sort_keys=True).encode()).hexdigest()[:16]


def wav_seconds(path: str) -> float:
    with wave.open(path, "rb") as w:
        return w.getnframes() / w.getframerate()


# ------------------------------------------------------------------ running the AI processes
class Runner:
    """Launches one worker and reports its progress. ``command`` can be replaced in tests."""

    def __init__(self, on_progress: Callable[[float, str], None], should_stop: Callable[[], bool] | None = None,
                 command: Callable[[str, str], list] | None = None):
        self.on_progress = on_progress
        self.should_stop = should_stop or (lambda: False)
        self.command = command or self._default_command
        self.log_path = logs_dir() / "ia.log"

    @staticmethod
    def _default_command(task: str, job_path: str) -> list:
        return [str(env_python(TASK_ENV[task])), "-s", "-m", "montaje.ai.worker", task, job_path]

    def run(self, task: str, job: dict, span=(0.0, 1.0)) -> dict:
        job_path = temp_dir() / f"job_{new_id()}.json"
        job_path.write_text(json.dumps(job, ensure_ascii=False), encoding="utf-8")
        env = dict(os.environ, PYTHONPATH=str(ROOT), PYTHONUTF8="1", PYTHONIOENCODING="utf-8", PYTHONNOUSERSITE="1",
                   HF_HOME=str(MODELS / "huggingface"), TEMP=str(temp_dir()), TMP=str(temp_dir()))
        env.pop("PYTHONHOME", None)
        flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        result, error = None, None
        tail: list[str] = []
        with open(self.log_path, "a", encoding="utf-8") as log:
            log.write(f"\n--- {time.strftime('%Y-%m-%d %H:%M:%S')} {task}\n")
            proc = subprocess.Popen(self.command(task, str(job_path)), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, encoding="utf-8", errors="replace", env=env, cwd=str(ROOT),
                                    creationflags=flags, bufsize=1)
            watcher = _Watchdog(proc, self.should_stop)
            watcher.start()
            try:
                for line in proc.stdout:
                    line = line.rstrip()
                    message = _parse(line)
                    if message is None:
                        log.write(line + "\n")
                        log.flush()
                        tail = (tail + [line])[-8:]
                    elif message["type"] == "progress":
                        self.on_progress(span[0] + (span[1] - span[0]) * message["value"], message.get("message", ""))
                    elif message["type"] == "done":
                        result = message.get("result", {})
                    elif message["type"] == "error":
                        error = message.get("message", "Error desconocido")
                proc.wait()
            finally:
                watcher.finish()
                job_path.unlink(missing_ok=True)
        if watcher.stopped:
            raise Cancelled()
        if error:
            raise PipelineError(error)
        if proc.returncode != 0 or result is None:
            detail = "\n".join(tail[-4:])
            raise PipelineError(f"El proceso de IA se cerró inesperadamente (código {proc.returncode}). "
                                f"Revisa data/logs/ia.log.\n{detail}")
        return result


def _parse(line: str):
    if not line.startswith("{"):
        return None
    try:
        data = json.loads(line)
    except ValueError:
        return None
    return data if isinstance(data, dict) and "type" in data else None


class _Watchdog:
    """Kills the worker on cancel. Polled from a thread because the reader blocks on its output."""

    def __init__(self, proc, should_stop):
        import threading
        self.proc, self.should_stop = proc, should_stop
        self.stopped = False
        self._done = threading.Event()
        self.thread = threading.Thread(target=self._loop, daemon=True)

    def start(self):
        self.thread.start()

    def _loop(self):
        while not self._done.wait(0.2):
            if self.should_stop() and self.proc.poll() is None:
                self.stopped = True
                self.proc.kill()
                return

    def finish(self):
        self._done.set()


# ------------------------------------------------------------------ final file for the library
def _ping_pong_index(i: int, n: int) -> int:
    if n <= 1:
        return 0
    period = 2 * (n - 1)
    k = i % period
    return k if k < n else period - k


def mux_shot(video_path: str, audio_path: str | None, out: str, seconds: float, fps: int = LIP_FPS) -> str:
    """Final clip: constant frame rate, H.264 and AAC. A shot shorter than its dialogue plays back and forth."""
    Path(out).parent.mkdir(parents=True, exist_ok=True)
    tmp = out + ".part.mp4"
    with av.open(video_path) as source:
        stream = source.streams.video[0]
        frames = [f.to_ndarray(format="rgb24") for f in source.decode(stream)]
        rate = float(stream.average_rate or WAN_FPS)
    if not frames:
        raise PipelineError(f"El vídeo generado está vacío: {video_path}")
    audio, audio_rate = None, 48000
    if audio_path:
        with wave.open(audio_path, "rb") as w:
            audio_rate = w.getframerate()
            audio = np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(np.float32) / 32768.0
        seconds = max(seconds, len(audio) / audio_rate)
    total = max(1, int(round(seconds * fps)))
    h, w = frames[0].shape[:2]
    with av.open(tmp, "w", format="mp4") as c:
        c.metadata["comment"] = "Generado con IA (Montaje)"
        vs = c.add_stream("libx264", rate=Fraction(fps, 1))
        vs.width, vs.height = w - w % 2, h - h % 2
        vs.pix_fmt = "yuv420p"
        vs.options = {"crf": "16", "preset": "medium"}
        vs.codec_context.colorspace = 1
        vs.codec_context.color_primaries = 1
        vs.codec_context.color_trc = 1
        vs.codec_context.color_range = 1
        astream = None
        if audio is not None:
            astream = c.add_stream("aac", rate=48000, layout="stereo")
            astream.bit_rate = 192000
        for i in range(total):
            index = _ping_pong_index(int(i / fps * rate), len(frames))
            f = av.VideoFrame.from_ndarray(frames[index][:vs.height, :vs.width], format="rgb24")
            f = f.reformat(format="yuv420p", dst_colorspace=1, dst_color_range=1)
            f.colorspace = 1
            f.color_range = 1
            f.pts = i
            f.time_base = Fraction(1, fps)
            for pkt in vs.encode(f):
                c.mux(pkt)
        for pkt in vs.encode():
            c.mux(pkt)
        if astream is not None:
            resampler = av.AudioResampler(format=astream.codec_context.format or "fltp", layout="stereo", rate=48000)
            frame = av.AudioFrame.from_ndarray(audio[None, :], format="fltp", layout="mono")
            frame.sample_rate = audio_rate
            frame.pts = 0
            frame.time_base = Fraction(1, audio_rate)
            for rf in list(resampler.resample(frame)) + list(resampler.resample(None)):
                for pkt in astream.encode(rf):
                    c.mux(pkt)
            for pkt in astream.encode():
                c.mux(pkt)
    os.replace(tmp, out)
    return out


# ------------------------------------------------------------------ starting from a photo
def read_photo(path: str) -> np.ndarray:
    """RGB, upright. Read through NumPy because OpenCV can't open paths with accents on Windows."""
    import cv2
    try:
        image = cv2.imdecode(np.fromfile(path, np.uint8), cv2.IMREAD_COLOR)
    except OSError:
        image = None
    if image is None:
        raise PipelineError(f"No se puede abrir la foto: {path}")
    return cv2.cvtColor(image, cv2.COLOR_BGR2RGB)


def fit_photo(image: np.ndarray, width: int, height: int) -> np.ndarray:
    """Fills the frame without distorting: whatever sticks out is cropped equally on both sides."""
    import cv2
    h, w = image.shape[:2]
    scale = max(width / w, height / h)
    resized = cv2.resize(image, (max(width, round(w * scale)), max(height, round(h * scale))),
                         interpolation=cv2.INTER_AREA if scale < 1 else cv2.INTER_LANCZOS4)
    top, left = (resized.shape[0] - height) // 2, (resized.shape[1] - width) // 2
    return resized[top:top + height, left:left + width]


def write_photo(path: str, image: np.ndarray):
    import cv2
    ok, data = cv2.imencode(".png", cv2.cvtColor(image, cv2.COLOR_RGB2BGR))
    if not ok:
        raise PipelineError("No se pudo preparar la foto.")
    tmp = path + ".part"
    data.tofile(tmp)
    os.replace(tmp, path)


def still_clip(image: np.ndarray, out: str, seconds: float, fps: int = LIP_FPS, zoom: float = 0.05):
    """A slow push-in on the photo. It uses no GPU, and a face that barely moves is what lip sync does best."""
    import cv2
    from .tasks_video import write_video
    h, w = image.shape[:2]
    total = max(2, int(round(seconds * fps)))

    def frames():
        for i in range(total):
            scale = 1.0 + zoom * i / (total - 1)
            matrix = np.array([[scale, 0, (1 - scale) * w / 2], [0, scale, (1 - scale) * h / 2]], np.float32)
            yield cv2.warpAffine(image, matrix, (w, h), flags=cv2.INTER_CUBIC)

    write_video(out, frames(), fps)


# ------------------------------------------------------------------ the film
class FilmJob:
    """Generates the shots. ``voices_only`` stops after speech, for trying lines without touching the GPU."""

    def __init__(self, script: dict, project_id: str, runner: Runner, voices_only: bool = False):
        self.script = script
        self.runner = runner
        self.voices_only = voices_only
        self.dir = ai_output_dir() / project_id
        self.dir.mkdir(parents=True, exist_ok=True)
        self.notes: list[str] = []

    def full_prompt(self, shot: dict) -> str:
        parts = [self.script.get("characters", "").strip(), shot["prompt"].strip(), self.script.get("style", "").strip()]
        return ". ".join(p for p in parts if p)

    def _photo_shot(self, shot: dict, seconds: float, profile: str, negative: str) -> tuple[str, dict | None]:
        """Path of the shot's video, and what the AI must generate for it, if anything."""
        photo = shot["photo"]
        if not os.path.isfile(photo):
            raise PipelineError(f"La foto del plano ya no está: {photo}")
        digest = _file_digest(photo)
        image = read_photo(photo)
        width, height = photo_size(image.shape[1], image.shape[0], profile)
        if shot.get("photo_motion") == "still":
            path = self.dir / f"fija_{_key(digest, width, height, seconds)}.mp4"
            if not path.exists():
                still_clip(fit_photo(image, width, height), str(path), seconds)
            return str(path), None
        wan22 = chained(profile)
        info = PROFILES[profile] if wan22 else PHOTO_PROFILES[profile]
        segments = photo_segments(seconds, profile)
        frames = sum(segments) - (len(segments) - 1)
        prompt = self.full_prompt(shot) or PHOTO_DEFAULT_PROMPT
        seed = int(shot.get("seed", 0))
        strength = None if wan22 else info["strength"]
        path = self.dir / f"foto_{_key(digest, prompt, negative, width, height, frames, info['steps'], info['guidance'], strength, seed, engine(profile))}.mp4"
        if path.exists():
            return str(path), None
        prepared = self.dir / f"entrada_{_key(digest, width, height)}.png"
        if not prepared.exists():
            write_photo(str(prepared), fit_photo(image, width, height))
        return str(path), {"image": str(prepared), "prompt": prompt, "negative": negative, "width": width, "height": height,
                           "frames": frames, "segments": segments, "steps": info["steps"], "guidance": info["guidance"], "strength": strength, "seed": seed,
                           "out": str(path), "wan22": wan22}

    def _voice_items(self, shots):
        """One speech item per dialogue line, split by engine."""
        piper, clone, by_shot = [], [], {}
        known = {v["id"]: v for v in list_voices()}
        spain = self.script.get("clone_engine", "es") != "multi"
        if spain and self.runner.command == self.runner._default_command and not spain_voices_installed():
            spain = False  # not installed yet: the multilingual engine meanwhile (the panel offers the update)
        self._spain = spain
        tag = "es2" if spain else ""  # es2: after the F5 base-layout fix, so garbled "es" takes are never reused; part of the file name, so a different engine makes the voices again
        for shot in shots:
            text = shot.get("dialogue", "").strip()
            if not text:
                continue
            voice = shot.get("voice", "sharvard_f")
            speed = float(shot.get("speed", 1.0))
            if voice in PIPER_VOICES:
                path = self.dir / f"voz_{_key(text, voice, speed)}.wav"
                if not path.exists():
                    piper.append({"text": text, "voice": voice, "speed": speed, "out": str(path)})
            elif voice in NATURAL_VOICES:
                base = NATURAL_VOICES[voice]["base"]
                reference = voices_dir() / f"_muestra_{base}.wav"
                if not reference.exists() and not any(p["out"] == str(reference) for p in piper):
                    piper.append({"text": NATURAL_SAMPLE, "voice": base, "speed": 1.0, "out": str(reference)})
                path = self.dir / f"voz_{_key(text, voice, NATURAL_SAMPLE, tag)}.wav"
                if not path.exists():
                    clone.append({"text": text, "reference": str(reference), "out": str(path), "expressiveness": 0.55, "pace": 0.5})
            elif voice in known:
                reference = known[voice]["reference"]
                path = self.dir / f"voz_{_key(text, _file_digest(reference), tag)}.wav"
                if not path.exists():
                    clone.append({"text": text, "reference": reference, "out": str(path)})
            else:
                raise PipelineError(f"La voz del plano ya no existe: {voice}. Elige otra en el guion.")
            by_shot[shot["id"]] = str(path)
        return piper, clone, by_shot

    def run(self) -> list[dict]:
        """Returns the files to add to the library, as {"path", "name", "kind"}."""
        shots = [s for s in self.script["shots"]
                 if s.get("prompt", "").strip() or s.get("dialogue", "").strip() or s.get("photo", "").strip()]
        if not shots:
            raise PipelineError("El guion está vacío: escribe al menos un plano.")
        if not self.voices_only:
            missing = [i + 1 for i, s in enumerate(shots) if not s.get("prompt", "").strip() and not s.get("photo", "").strip()]
            if missing:
                raise PipelineError(f"Falta la descripción visual o la foto en el plano {missing[0]}.")
        piper, clone, speech = self._voice_items(shots)
        video_end = 0.15 if self.voices_only is False else 1.0
        if piper:
            self.runner.run("tts", {"items": piper}, (0.0, video_end * 0.4))
        if clone:
            spain = self._spain
            env = IA_ENV if spain else VOICE_ENV
            if not installed(env) and self.runner.command == self.runner._default_command:
                raise PipelineError("La clonación de voz no está instalada. Ejecuta instalar_ia.bat.")
            # Spain Spanish (F5 castellano) by default; Chatterbox only when chosen, as it drifts to a Latin American accent.
            self.runner.run("clone_es" if spain else "clone", {"items": clone}, (video_end * 0.4, video_end))
        results = [{"path": path, "name": f"Voz plano {self._number(shots, sid):02d}", "kind": "voice"}
                   for sid, path in speech.items()]
        if self.voices_only:
            return results
        profile = self.script.get("profile", "normal")
        info = PROFILES[profile]
        width, height = video_size(profile, self.script.get("aspect", "16:9"))
        negative = self.script.get("negative") or DEFAULT_NEGATIVE
        video_items, photo_items, wan22_items, video_path = [], [], [], {}
        for shot in shots:
            spoken = wav_seconds(speech[shot["id"]]) + 0.3 if shot["id"] in speech else 0.0
            seconds = max(float(shot.get("seconds", 4.0)), spoken)
            if shot.get("photo", "").strip():
                shot["_seconds"] = seconds
                video_path[shot["id"]], item = self._photo_shot(shot, seconds, profile, negative)
                if item:
                    (wan22_items if item.pop("wan22") else photo_items).append(item)
                continue
            if chained(profile):
                shot["_seconds"] = seconds
                segments = photo_segments(seconds, profile)
                prompt = self.full_prompt(shot)
                key = _key(prompt, negative, width, height, segments, info["steps"], info["guidance"], shot.get("seed", 0),
                           engine(profile))
                path = self.dir / f"video22_{key}.mp4"
                video_path[shot["id"]] = str(path)
                if not path.exists():
                    wan22_items.append({"prompt": prompt, "negative": negative, "width": width, "height": height,
                                        "segments": segments, "frames": sum(segments) - len(segments) + 1, "steps": info["steps"],
                                        "guidance": info["guidance"], "seed": int(shot.get("seed", 0)), "out": str(path)})
                continue
            frames = frames_for(seconds, profile)
            if spoken > (info["max_frames"] - 1) / WAN_FPS:
                self.notes.append(f"Plano {self._number(shots, shot['id'])}: el diálogo dura más que lo que genera este "
                                  "perfil; el vídeo se reproducirá adelante y atrás.")
            prompt = self.full_prompt(shot)
            key = _key(prompt, negative, width, height, frames, info["steps"], info["guidance"], shot.get("seed", 0))
            path = self.dir / f"video_{key}.mp4"
            video_path[shot["id"]] = str(path)
            shot_seconds = seconds
            shot["_seconds"] = shot_seconds
            if not path.exists():
                video_items.append({"prompt": prompt, "negative": negative, "width": width, "height": height,
                                    "frames": frames, "steps": info["steps"], "guidance": info["guidance"],
                                    "seed": int(shot.get("seed", 0)), "out": str(path)})
        # One model at a time, each with its share of the progress bar.
        chained_task = {"wan14": "video14", "wan22t": "video22t"}.get(engine(profile), "video22")
        batches = [(task, items) for task, items in (("video", video_items), ("video_photo", photo_items),
                                                     (chained_task, wan22_items)) if items]
        for n, (task, items) in enumerate(batches):
            self.runner.run(task, {"items": items}, (0.15 + 0.7 * n / len(batches), 0.15 + 0.7 * (n + 1) / len(batches)))
        lip_items, lip_path = [], {}
        for shot in shots:
            sid = shot["id"]
            if shot.get("lipsync") and sid in speech:
                seconds = shot["_seconds"]
                path = self.dir / f"labios_{_key(_file_digest(video_path[sid]), _file_digest(speech[sid]), seconds, 2)}.mp4"
                lip_path[sid] = str(path)
                if not path.exists():
                    lip_items.append({"video": video_path[sid], "audio": speech[sid], "out": str(path), "seconds": seconds})
        if lip_items:
            report = self.runner.run("lipsync", {"items": lip_items}, (0.85, 0.97))
            for item in report.get("items", []):
                if item.get("frames") and item.get("frames_with_face", 0) == 0:
                    self.notes.append("En un plano no se encontró ninguna cara: conserva la imagen original con la voz encima.")
        for shot in shots:
            sid = shot["id"]
            number = self._number(shots, sid)
            source = lip_path.get(sid, video_path[sid])
            audio = speech.get(sid)
            key = _key(_file_digest(source), _file_digest(audio) if audio else "", shot["_seconds"])
            out = self.dir / f"plano_{number:02d}_{key}.mp4"
            if not out.exists():
                mux_shot(source, audio, str(out), shot["_seconds"])
            results.append({"path": str(out), "name": f"Plano {number:02d}", "kind": "shot"})
            shot.pop("_seconds", None)
        self.runner.on_progress(1.0, "Terminado")
        return results

    @staticmethod
    def _number(shots, shot_id) -> int:
        return next(i for i, s in enumerate(shots, 1) if s["id"] == shot_id)


def lipsync_existing(video: str, audio: str, project_id: str, runner: Runner) -> dict:
    """Puts an existing voice file onto an existing clip."""
    folder = ai_output_dir() / project_id
    folder.mkdir(parents=True, exist_ok=True)
    wav = folder / f"audio_{_key(_file_digest(audio))}.wav"
    if not wav.exists():
        _to_wav(audio, str(wav))
    key = _key(_file_digest(video), _file_digest(str(wav)), 2)
    lips = folder / f"labios_{key}.mp4"
    if not lips.exists():
        runner.run("lipsync", {"items": [{"video": video, "audio": str(wav), "out": str(lips), "seconds": wav_seconds(str(wav))}]},
                   (0.0, 0.95))
    out = folder / f"sincronizado_{key}.mp4"
    if not out.exists():
        mux_shot(str(lips), str(wav), str(out), wav_seconds(str(wav)))
    runner.on_progress(1.0, "Terminado")
    return {"path": str(out), "name": f"{Path(video).stem} (labios)", "kind": "shot"}


def _to_wav(source: str, out: str, rate: int = 24000):
    with av.open(source) as c:
        stream = c.streams.audio[0]
        resampler = av.AudioResampler(format="s16", layout="mono", rate=rate)
        chunks = []
        for frame in c.decode(stream):
            chunks += [f.to_ndarray()[0] for f in resampler.resample(frame)]
        chunks += [f.to_ndarray()[0] for f in resampler.resample(None)]
    with wave.open(out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(np.concatenate(chunks).astype(np.int16).tobytes())
