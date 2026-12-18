"""Downloads models ahead of time and reports what the machine offers."""
from __future__ import annotations

import shutil

from ..paths import MODELS
from .catalog import (MUSETALK_CONFIG, MUSETALK_REPO, MUSETALK_UNET, PIPER_REPO, PIPER_VOICES, VAE_FILES, VAE_REPO,
                      TRANSCRIBE_FILES, TRANSCRIBE_REPO, WAN22_FILES, WAN22_REPO, WAN_REPO, WHISPER_FILES,
                      WHISPER_REPO)
from .models import file_path, repo_path


def run(job, progress):
    wanted = job.get("what", ["voices", "lipsync", "transcribe", "video"])
    steps = []
    if "voices" in wanted:
        for info in PIPER_VOICES.values():
            steps.append((f"Voz {info['label']}", lambda i=info: (file_path(PIPER_REPO, i["path"] + ".onnx"),
                                                                  file_path(PIPER_REPO, i["path"] + ".onnx.json"))))
    if "lipsync" in wanted:
        steps += [("Labios: configuración", lambda: file_path(MUSETALK_REPO, MUSETALK_CONFIG)),
                  ("Labios: modelo (3,4 GB)", lambda: file_path(MUSETALK_REPO, MUSETALK_UNET)),
                  ("Labios: VAE", lambda: repo_path(VAE_REPO, VAE_FILES)),
                  ("Labios: audio", lambda: repo_path(WHISPER_REPO, WHISPER_FILES))]
    if "voices" in wanted:
        from .catalog import F5_ES_CKPT, F5_ES_REPO, F5_ES_VOCOS
        steps.append(("Voces clonadas con acento de España: F5 castellano (1,4 GB)",
                      lambda: [file_path(F5_ES_REPO, f) for f in [F5_ES_CKPT] + F5_ES_VOCOS]))
    if "transcribe" in wanted:
        steps.append(("Subtítulos: Whisper turbo (1,6 GB)", lambda: repo_path(TRANSCRIBE_REPO, TRANSCRIBE_FILES)))
    if "video" in wanted:
        from . import comfy
        if comfy.wanted():
            # ComfyUI's own single-file models, straight into models/comfyui/<folder>.
            steps.append(("Vídeo (ComfyUI): Wan 2.1 1,3B y codificador de texto (unos 10 GB)",
                          lambda: comfy.ensure_models("wan21", lambda got: progress(None, f"Descargando {got}"))))
            steps.append(("Vídeo (ComfyUI): Wan 2.2 5B (unos 11 GB)",
                          lambda: comfy.ensure_models("wan22", lambda got: progress(None, f"Descargando {got}"))))
            steps.append(("Vídeo (ComfyUI): Wan 2.2 5B Turbo en 4 pasos (5,4 GB)",
                          lambda: comfy.ensure_models("wan22t", lambda got: progress(None, f"Descargando {got}"))))
            steps.append(("Vídeo (ComfyUI): Wan 2.2 14B en 4 pasos, texto y foto (unos 40 GB)",
                          lambda: comfy.ensure_models("wan14", lambda got: progress(None, f"Descargando {got}"))))
            steps.append(("Cámara lenta (ComfyUI): RIFE",
                          lambda: comfy.ensure_interpolation_model(lambda got: progress(None, f"Descargando {got}"))))
        else:
            steps.append(("Vídeo: Wan 2.1 (unos 17 GB)", lambda: repo_path(WAN_REPO)))
            steps.append(("Vídeo: Wan 2.2 (unos 20 GB)", lambda: repo_path(WAN22_REPO, WAN22_FILES)))
    report = progress
    position = [0.0]

    def progress(value, message=""):
        if value is None:
            value = position[0]
        position[0] = value
        report(value, message)
    for i, (label, fn) in enumerate(steps):
        progress(i / len(steps), label)
        fn()
    progress(1.0, "Modelos descargados")


def doctor(job, progress):
    import torch
    info = {"torch": torch.__version__, "cuda": torch.cuda.is_available()}
    if info["cuda"]:
        props = torch.cuda.get_device_properties(0)
        info["gpu"] = props.name
        info["vram_gb"] = round(props.total_memory / 2 ** 30, 1)
    MODELS.mkdir(parents=True, exist_ok=True)
    info["free_disk_gb"] = round(shutil.disk_usage(MODELS).free / 2 ** 30, 1)
    return info
