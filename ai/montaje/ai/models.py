"""Finds model files. Downloads land in models/ inside the application's folder."""
from __future__ import annotations

import json
import os
from pathlib import Path

from ..paths import MODELS

# Tests map repository names to small local models, since real weights are many gigabytes.
OVERRIDE_VARIABLE = "MONTAJE_AI_MODELS"


def _overrides() -> dict:
    raw = os.environ.get(OVERRIDE_VARIABLE)
    return json.loads(raw) if raw else {}


def prepare_environment():
    """Models stay in this folder whatever the system is set to, as the application promises."""
    os.environ["HF_HOME"] = str(MODELS / "huggingface")
    os.environ["HF_HUB_CACHE"] = str(MODELS / "huggingface" / "hub")
    os.environ["TORCH_HOME"] = str(MODELS / "torch")
    for other in ("HUGGINGFACE_HUB_CACHE", "HF_XET_CACHE", "HF_ASSETS_CACHE", "TRANSFORMERS_CACHE", "HF_DATASETS_CACHE"):
        os.environ.pop(other, None)
    os.environ.setdefault("HF_HUB_DISABLE_SYMLINKS_WARNING", "1")


# The download library reads these once, when first loaded, so this runs as soon as this module is imported.
prepare_environment()


def repo_path(repo: str, allow_patterns=None) -> str:
    local = _overrides().get(repo)
    if local:
        return local
    prepare_environment()
    from huggingface_hub import snapshot_download
    return snapshot_download(repo, allow_patterns=allow_patterns)


def _hub_bytes() -> int:
    """Bytes stored in the download folder, counting files being downloaded but not links to files."""
    from huggingface_hub import constants
    total = 0
    for root, _dirs, files in os.walk(constants.HF_HUB_CACHE):
        for name in files:
            try:
                info = os.lstat(os.path.join(root, name))
            except OSError:
                continue
            if not os.path.islink(os.path.join(root, name)):
                total += info.st_size
    return total


def ensure_downloaded(repo: str, report, allow_patterns=None) -> str:
    """Like repo_path, but says how much has come down while a download is running. Nothing is reported if it's all here."""
    import threading
    local = _overrides().get(repo)
    if local:
        return local
    prepare_environment()
    from huggingface_hub import snapshot_download
    start = _hub_bytes()
    stop = threading.Event()

    def watch():
        while not stop.wait(5.0):
            got = _hub_bytes() - start
            if got > 50 * 2 ** 20:
                report(f"{got / 2 ** 30:.1f} GB".replace(".", ","))

    watcher = threading.Thread(target=watch, daemon=True)
    watcher.start()
    try:
        return snapshot_download(repo, allow_patterns=allow_patterns)
    finally:
        stop.set()
        watcher.join()


def file_path(repo: str, filename: str) -> str:
    local = _overrides().get(repo)
    if local:
        return str(Path(local) / filename)
    prepare_environment()
    from huggingface_hub import hf_hub_download
    return hf_hub_download(repo, filename)


def require_gpu():
    """Hours on the CPU look like a hang, so video refuses to start without the GPU. Small test models are exempt."""
    import torch
    if torch.cuda.is_available():
        props = torch.cuda.get_device_properties(0)
        return f"{props.name}, {props.total_memory / 2 ** 30:.0f} GB"
    if _overrides():
        return "CPU"
    raise RuntimeError(f"PyTorch {torch.__version__} no detecta la GPU NVIDIA y el vídeo tardaría horas. Actualiza el "
                       "controlador de NVIDIA y vuelve a ejecutar instalar_ia.bat.")


def best_device():
    import torch
    return "cuda" if torch.cuda.is_available() else "cpu"
