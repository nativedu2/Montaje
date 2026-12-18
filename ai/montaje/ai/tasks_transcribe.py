"""Speech to text with word timings, for subtitles. Whisper large-v3 turbo, local."""
from __future__ import annotations

import wave

import numpy as np

from .catalog import TRANSCRIBE_FILES, TRANSCRIBE_REPO
from .models import best_device, ensure_downloaded

RATE = 16000


def read_wav(path: str) -> np.ndarray:
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2:
            raise ValueError("Se esperaba audio de 16 bits")
        rate, channels = w.getframerate(), w.getnchannels()
        x = np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(np.float32) / 32768.0
    if channels > 1:
        x = x.reshape(-1, channels).mean(axis=1)
    if rate != RATE and len(x):
        t = np.arange(0, len(x) * RATE / rate) * rate / RATE
        x = np.interp(t, np.arange(len(x)), x).astype(np.float32)
    return x


def clean_words(chunks: list, duration: float) -> list[dict]:
    """Pipeline word chunks -> [{"text", "start", "end"}], fixing missing or backwards times."""
    words = []
    for ch in chunks:
        text = (ch.get("text") or "").strip()
        if not text:
            continue
        start, end = (ch.get("timestamp") or (None, None))
        if start is None:
            start = words[-1]["end"] if words else 0.0
        start = min(max(0.0, float(start)), duration)
        if words:
            start = max(start, words[-1]["start"])  # keep order; Whisper sometimes steps back at a window edge
        if end is None or end < start:
            end = start + 0.4
        end = min(float(end), duration)
        words.append({"text": text, "start": round(float(start), 3), "end": round(float(end), 3)})
    return words


def run(job, progress):
    import torch
    from transformers import AutoModelForSpeechSeq2Seq, AutoProcessor, pipeline
    audio = read_wav(job["audio"])
    duration = len(audio) / RATE
    if duration < 0.1:
        return {"words": [], "text": ""}
    progress(0.02, "Preparando el modelo de transcripción…")
    path = ensure_downloaded(TRANSCRIBE_REPO, lambda got: progress(0.02, f"Descargando el modelo de transcripción: {got}"),
                             TRANSCRIBE_FILES)
    device = best_device()
    dtype = torch.float16 if device == "cuda" else torch.float32
    # Word timings come from the cross-attention weights, which the fused attention kernels don't return.
    model = AutoModelForSpeechSeq2Seq.from_pretrained(path, dtype=dtype, attn_implementation="eager").to(device)
    processor = AutoProcessor.from_pretrained(path)
    asr = pipeline("automatic-speech-recognition", model=model, tokenizer=processor.tokenizer,
                   feature_extractor=processor.feature_extractor, device=device, dtype=dtype)
    language = job.get("language") or None
    kwargs = {"task": "transcribe"}
    if language:
        kwargs["language"] = language
    words: list[dict] = []
    text_parts: list[str] = []
    window = 30 * RATE  # Whisper hears 30 s at a time; cutting at quiet points keeps words whole.
    pos = 0
    while pos < len(audio):
        end = min(len(audio), pos + window)
        if end < len(audio):
            end = _quiet_point(audio, pos + window * 2 // 3, end)
        piece = audio[pos:end]
        progress(0.1 + 0.88 * pos / len(audio), f"Transcribiendo… {pos / RATE:.0f} de {duration:.0f} s")
        out = asr({"raw": piece, "sampling_rate": RATE}, return_timestamps="word", generate_kwargs=kwargs)
        offset = pos / RATE
        for w in clean_words(out.get("chunks", []), len(piece) / RATE):
            words.append({"text": w["text"], "start": round(w["start"] + offset, 3), "end": round(w["end"] + offset, 3)})
        text_parts.append((out.get("text") or "").strip())
        pos = end
    progress(1.0, "Transcripción terminada")
    return {"words": words, "text": " ".join(t for t in text_parts if t)}


def _quiet_point(audio: np.ndarray, lo: int, hi: int) -> int:
    """Quietest 50 ms between lo and hi."""
    hop = RATE // 20
    seg = audio[lo:hi]
    n = len(seg) // hop
    if n < 2:
        return hi
    energy = (seg[:n * hop].reshape(n, hop) ** 2).mean(axis=1)
    return lo + int(np.argmin(energy)) * hop + hop // 2
