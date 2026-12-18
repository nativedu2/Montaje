"""Speech synthesis. Piper runs on the CPU, so the voices use no VRAM at all."""
from __future__ import annotations

import os
import re
import wave
from pathlib import Path

import numpy as np

from .catalog import PIPER_REPO, PIPER_VOICES
from .models import best_device, file_path, prepare_environment


def write_wav(path: str, samples: np.ndarray, sample_rate: int):
    """Writes atomically, so an interrupted run never leaves half a file for the cache to reuse."""
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    tmp = path + ".part"
    pcm = (np.clip(samples, -1, 1) * 32767).astype(np.int16)
    with wave.open(tmp, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sample_rate)
        w.writeframes(pcm.tobytes())
    os.replace(tmp, path)


def split_sentences(text: str, limit: int = 240) -> list[str]:
    """Long lines lose quality in the cloning model, so they're said one sentence at a time."""
    parts = [p.strip() for p in re.split(r"(?<=[.!?…;:])\s+", text.strip()) if p.strip()]
    out = []
    for part in parts:
        while len(part) > limit:
            cut = part.rfind(",", 0, limit)
            if cut < limit // 3:
                cut = part.rfind(" ", 0, limit)
            cut = cut if cut > 0 else limit
            out.append(part[:cut + 1].strip())
            part = part[cut + 1:].strip()
        if part:
            out.append(part)
    return out


def run_piper(job, progress):
    from piper import PiperVoice, SynthesisConfig
    items = job["items"]
    loaded = {}
    for i, item in enumerate(items):
        info = PIPER_VOICES[item["voice"]]
        progress(i / len(items), f"Voz {i + 1} de {len(items)}")
        voice = loaded.get(info["path"])
        if voice is None:
            model = file_path(PIPER_REPO, info["path"] + ".onnx")
            file_path(PIPER_REPO, info["path"] + ".onnx.json")
            voice = PiperVoice.load(model, config_path=model + ".json")
            loaded[info["path"]] = voice
        speaker = None
        if info["speaker"] is not None:
            speaker = voice.config.speaker_id_map[info["speaker"]]
        speed = max(0.5, min(2.0, float(item.get("speed", 1.0))))
        config = SynthesisConfig(speaker_id=speaker, length_scale=1.0 / speed)
        chunks, rate = [], voice.config.sample_rate
        pause = np.zeros(int(rate * 0.18), np.float32)
        for chunk in voice.synthesize(item["text"], syn_config=config):
            rate = chunk.sample_rate
            chunks += [chunk.audio_float_array.astype(np.float32), pause]
        if not chunks:
            raise ValueError(f"No se pudo sintetizar el texto: {item['text'][:60]}")
        write_wav(item["out"], np.concatenate(chunks[:-1]), rate)
    progress(1.0, "Voces listas")


def run_clone(job, progress):
    """Reads the text in a cloned voice with Chatterbox Multilingual (MIT). Its output is watermarked."""
    prepare_environment()
    import torch
    from chatterbox.mtl_tts import ChatterboxMultilingualTTS
    device = best_device()
    progress(0.02, "Cargando el modelo de clonación")
    try:
        model = ChatterboxMultilingualTTS.from_pretrained(device=device)
    except torch.cuda.OutOfMemoryError:
        torch.cuda.empty_cache()
        device = "cpu"
        model = ChatterboxMultilingualTTS.from_pretrained(device=device)
    items = job["items"]
    for i, item in enumerate(items):
        progress(0.05 + 0.95 * i / len(items), f"Voz clonada {i + 1} de {len(items)}")
        pieces = []
        rate = model.sr
        for sentence in split_sentences(item["text"]):
            wav = model.generate(sentence, language_id="es", audio_prompt_path=item["reference"],
                                 exaggeration=float(item.get("expressiveness", 0.5)),
                                 cfg_weight=float(item.get("pace", 0.5)))
            pieces += [wav.squeeze().detach().cpu().numpy().astype(np.float32), np.zeros(int(rate * 0.15), np.float32)]
        if not pieces:
            raise ValueError("El texto está vacío")
        write_wav(item["out"], np.concatenate(pieces[:-1]), rate)
    progress(1.0, "Voces clonadas listas")
