"""Entry point of the AI processes: python -m montaje.ai.worker TASK JOB.json

Each task runs in its own process. When it exits the operating system takes back all of its VRAM,
which on an 8 GB card is what lets a video model and a lip sync model take turns. A crash in a
model can't take the editor down with it. Progress goes to stdout as one JSON object per line.
"""
from __future__ import annotations

import faulthandler
import importlib
import json
import sys
import traceback

TASKS = {
    "tts": ("montaje.ai.tasks_voice", "run_piper"),
    "clone": ("montaje.ai.tasks_voice", "run_clone"),
    "video": ("montaje.ai.tasks_video", "run"),
    "video_photo": ("montaje.ai.tasks_video", "run_photo"),
    "video22": ("montaje.ai.tasks_video", "run_wan22"),
    "video14": ("montaje.ai.tasks_comfy", "run_wan14"),  # ComfyUI only
    "video22t": ("montaje.ai.tasks_comfy", "run_wan22_turbo"),  # ComfyUI only

    "lipsync": ("montaje.ai.tasks_lipsync", "run"),
    "youtube": ("montaje.ai.tasks_youtube", "run"),
    "download": ("montaje.ai.tasks_download", "run"),
    "doctor": ("montaje.ai.tasks_download", "doctor"),
    "transcribe": ("montaje.ai.tasks_transcribe", "run"),
    "clone_es": ("montaje.ai.tasks_voice_es", "run"),
    "interpolate": ("montaje.ai.tasks_comfy", "run_interpolate"),
    "enhance": ("montaje.ai.tasks_enhance", "run"),
    "sound": ("montaje.ai.tasks_sound", "run"),  # MMAudio: sound for a video
    "sing": ("montaje.ai.tasks_sing", "run"),  # videoclips: lips follow the song's vocals (Demucs + MuseTalk)
}


# With ComfyUI installed these run there instead (same jobs, same results); MONTAJE_BACKEND=diffusers keeps the old path.
VIDEO_TASKS = {"video", "video_photo", "video22"}


def emit(kind: str, **fields):
    print(json.dumps({"type": kind, **fields}, ensure_ascii=False), flush=True)


def progress(value: float, message: str = ""):
    emit("progress", value=round(float(value), 4), message=message)


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    faulthandler.enable()
    # Before any import: the download library reads these once, when it's first loaded.
    from .models import prepare_environment
    prepare_environment()
    task, path = argv[0], argv[1]
    try:
        with open(path, encoding="utf-8") as f:
            job = json.load(f)
        module, name = TASKS[task]
        if task in VIDEO_TASKS:
            from . import comfy
            if comfy.wanted():
                module = "montaje.ai.tasks_comfy"
        result = getattr(importlib.import_module(module), name)(job, progress)
        emit("done", result=result if result is not None else {})
        return 0
    except BaseException as e:  # noqa: BLE001 - report everything; the editor must learn why it stopped
        traceback.print_exc()
        message = str(e) or e.__class__.__name__
        low = message.lower()
        if "already mapped" in low or "cumemhostalloc" in low or "allocate physical memory" in low:
            message = ("Windows no ha dejado reservar memoria RAM para la GPU. Cierra programas que usen mucha memoria y "
                       "vuelve a intentarlo; Montaje ya prueba de forma automática el modo que usa menos memoria.")
        elif "out of memory" in low:
            message = ("La tarjeta se ha quedado sin memoria de vídeo. Cierra otros programas que usen la GPU "
                       "(ComfyUI, LM Studio, Ollama, juegos) o usa el perfil Borrador.")
        emit("error", message=message)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
