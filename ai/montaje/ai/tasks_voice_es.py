"""Cloned voices with a Spain Spanish accent: F5-TTS fine-tuned on castellano peninsular (VoicePowered Spanish v1).

It copies the timbre, pace and way of speaking of a short reference recording. The reference is transcribed by F5-TTS
itself with Whisper (already in the models folder) unless its text is given."""
from __future__ import annotations

import numpy as np

from .catalog import F5_ES_CKPT, F5_ES_CONFIG, F5_ES_REPO, F5_ES_VOCOS, TRANSCRIBE_FILES, TRANSCRIBE_REPO
from .models import best_device, ensure_downloaded, file_path, prepare_environment
from .tasks_voice import split_sentences, write_wav

MAX_REF_SECONDS = 12.0


def read_audio(path: str) -> tuple[np.ndarray, int]:
    """Mono float32 samples and rate. soundfile (or the wave module) instead of torchaudio, whose loader now needs
    TorchCodec plus FFmpeg's shared DLLs, which Windows doesn't have."""
    try:
        import soundfile
        x, rate = soundfile.read(path, dtype="float32", always_2d=True)
        return x.mean(axis=1).astype(np.float32), int(rate)
    except ImportError:
        import wave
        with wave.open(path, "rb") as w:
            width, rate, channels = w.getsampwidth(), w.getframerate(), w.getnchannels()
            raw = w.readframes(w.getnframes())
        if width == 2:
            x = np.frombuffer(raw, np.int16).astype(np.float32) / 32768.0
        elif width == 4:
            x = np.frombuffer(raw, np.int32).astype(np.float32) / 2147483648.0
        elif width == 1:
            x = (np.frombuffer(raw, np.uint8).astype(np.float32) - 128) / 128.0
        else:
            raise ValueError("Formato de audio de referencia no admitido")
        return x.reshape(-1, channels).mean(axis=1), rate


def _torchaudio_load(path, *args, **kwargs):
    import torch
    x, rate = read_audio(str(path))
    return torch.from_numpy(x).unsqueeze(0), rate


def _resample(x: np.ndarray, rate: int, target: int) -> np.ndarray:
    if rate == target or not len(x):
        return x
    t = np.arange(0, len(x) * target / rate) * rate / target
    return np.interp(t, np.arange(len(x)), x).astype(np.float32)


def prepare_reference(path: str, out: str) -> np.ndarray:
    """Like F5's own preprocessing (at most 12 s, cut at a pause, quiet edges trimmed) without pydub or FFmpeg.
    Writes the result to out and returns it at 16 kHz for transcription."""
    x, rate = read_audio(path)
    if not len(x):
        raise ValueError(f"La grabación de referencia está vacía: {path}")
    hop = max(1, rate // 100)
    n = len(x) // hop
    if n:
        level = 20 * np.log10(np.sqrt((x[:n * hop].reshape(n, hop) ** 2).mean(axis=1)) + 1e-9)
        loud = np.nonzero(level > -42)[0]
        if len(loud):
            x = x[max(0, loud[0] - 5) * hop:min(n, loud[-1] + 6) * hop]
    limit = int(MAX_REF_SECONDS * rate)
    if len(x) > limit:
        lo, seg = int(6 * rate), x[int(6 * rate):limit]
        m = len(seg) // hop
        if m > 1:
            energy = (seg[:m * hop].reshape(m, hop) ** 2).mean(axis=1)
            limit = lo + int(np.argmin(energy)) * hop + hop // 2
        x = x[:limit]
    x = np.concatenate([x, np.zeros(int(rate * 0.05), np.float32)])
    write_wav(out, x, rate)
    return _resample(x, rate, 16000)


class _Transcriber:
    """Whisper large-v3 turbo from Montaje's models folder (the same one subtitles use), fed samples, not a path:
    a path makes transformers call the ffmpeg program."""

    def __init__(self, device, progress):
        self.device, self.progress, self.asr = device, progress, None

    def __call__(self, samples: np.ndarray) -> str:
        if self.asr is None:
            import torch
            from transformers import pipeline
            path = ensure_downloaded(TRANSCRIBE_REPO, lambda got: self.progress(0.03, f"Descargando Whisper: {got}"),
                                     TRANSCRIBE_FILES)
            dtype = torch.float16 if self.device == "cuda" else torch.float32
            self.asr = pipeline("automatic-speech-recognition", model=str(path), device=self.device, dtype=dtype)
        out = self.asr({"raw": samples, "sampling_rate": 16000}, generate_kwargs={"task": "transcribe", "language": "es"})
        return (out.get("text") or "").strip()

    def release(self):
        self.asr = None


def _finish_text(text: str) -> str:
    text = text.strip()
    if not text.endswith((". ", "。")):
        text = text + " " if text.endswith(".") else text + ". "
    return text


def _load(device):
    import os
    from f5_tts.infer.utils_infer import load_model, load_vocoder
    from f5_tts.model import DiT
    ckpt = str(file_path(F5_ES_REPO, F5_ES_CKPT))
    vocos_files = [file_path(F5_ES_REPO, f) for f in F5_ES_VOCOS]
    vocoder = load_vocoder("vocos", is_local=True, local_path=os.path.dirname(str(vocos_files[0])), device=device)
    model = load_model(DiT, dict(F5_ES_CONFIG), ckpt, mel_spec_type="vocos", device=device)
    return model, vocoder


def run(job, progress):
    prepare_environment()
    import torch
    import tempfile
    import types
    import torchaudio
    from f5_tts.infer import utils_infer
    from f5_tts.infer.utils_infer import infer_process
    utils_infer.torchaudio = types.SimpleNamespace(load=_torchaudio_load, transforms=torchaudio.transforms)
    device = best_device()
    progress(0.02, "Cargando la voz en castellano")
    try:
        model, vocoder = _load(device)
    except torch.cuda.OutOfMemoryError:
        torch.cuda.empty_cache()
        device = "cpu"
        model, vocoder = _load(device)
    items = job["items"]
    quiet = lambda *a, **k: None  # noqa: E731 - F5 talks a lot on stdout
    transcribe = _Transcriber(device, progress)
    refs: dict[str, tuple[str, str]] = {}
    tmp = tempfile.TemporaryDirectory(prefix="f5_")
    for item in items:  # transcribe every reference first, then free Whisper before generating
        if item["reference"] not in refs:
            out = f"{tmp.name}/ref_{len(refs)}.wav"
            samples = prepare_reference(item["reference"], out)
            text = item.get("ref_text", "").strip() or transcribe(samples)
            if not text:
                raise ValueError("No se entiende lo que dice la grabación de referencia: usa una con voz clara.")
            refs[item["reference"]] = (out, _finish_text(text))
    transcribe.release()
    if device == "cuda":
        torch.cuda.empty_cache()
    for i, item in enumerate(items):
        progress(0.05 + 0.95 * i / len(items), f"Voz clonada {i + 1} de {len(items)} (castellano)")
        ref_audio, ref_text = refs[item["reference"]]
        pieces, rate = [], 24000
        for sentence in split_sentences(item["text"]):
            wav, rate, _ = infer_process(ref_audio, ref_text, sentence, model, vocoder, mel_spec_type="vocos",
                                         show_info=quiet, progress=None, speed=float(item.get("speed", 1.0)),
                                         nfe_step=32, cfg_strength=2.0, device=device)
            pieces += [np.asarray(wav, np.float32), np.zeros(int(rate * 0.15), np.float32)]
        if not pieces:
            raise ValueError("El texto está vacío")
        write_wav(item["out"], np.concatenate(pieces[:-1]), rate)
    tmp.cleanup()
    progress(1.0, "Voces clonadas listas")
