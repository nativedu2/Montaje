"""Voice clean-up: removes background noise (traffic, hum, wind, room tone, some echo) from speech.

MossFormer2 SE 48 kHz from ClearerVoice-Studio predicts a mask over a 48 kHz spectrogram from filter-bank features,
the same processing as its own decoder: one pass up to 20 s, beyond that 4 s windows every 3 s, keeping the middle
of each so the joins don't show."""
from __future__ import annotations

from pathlib import Path

import numpy as np

from .catalog import ENHANCE_RATE, ENHANCE_REPO
from .models import best_device, ensure_downloaded, prepare_environment
from .tasks_voice import write_wav

WIN, HOP, MELS = 1920, 384, 60
ONE_PASS = 20 * ENHANCE_RATE
WINDOW, STRIDE = 4 * ENHANCE_RATE, 3 * ENHANCE_RATE
SCALE = 32768.0  # the model was trained on 16-bit sample values


def read_audio(path: str, start: float, end: float | None) -> np.ndarray:
    """Mono float32 at 48 kHz between start and end seconds of any file PyAV opens (video or audio)."""
    import av
    out = []
    with av.open(path) as container:
        stream = next((s for s in container.streams if s.type == "audio"), None)
        if stream is None:
            raise RuntimeError("El archivo no tiene sonido.")
        if start > 0:
            container.seek(int(max(0.0, start - 0.5) / stream.time_base), stream=stream)
        resampler = av.AudioResampler(format="flt", layout="mono", rate=ENHANCE_RATE)
        first = None
        for frame in container.decode(stream):
            if frame.pts is None:
                continue
            t = float(frame.pts * stream.time_base)
            if end is not None and t > end:
                break
            for r in resampler.resample(frame):
                if first is None:
                    first = t
                out.append(r.to_ndarray().reshape(-1))
        for r in resampler.resample(None):
            out.append(r.to_ndarray().reshape(-1))
    if not out:
        return np.zeros(0, np.float32)
    x = np.concatenate(out).astype(np.float32)
    skip = max(0, int(round((start - (first or 0.0)) * ENHANCE_RATE)))
    x = x[skip:]
    if end is not None:
        x = x[:max(0, int(round((end - start) * ENHANCE_RATE)))]
    return x


def load_model(device: str, report):
    """Returns the network with its weights, downloading the repo the first time."""
    import torch
    try:
        from .vendor.mossformer2_se.mossformer2_se_wrapper import MossFormer2_SE_48K
    except ImportError as e:
        raise RuntimeError("Falta una librería para Limpiar voz: pulsa Actualizar IA en el panel Estudio IA. "
                           f"({e})") from e
    folder = Path(ensure_downloaded(ENHANCE_REPO, lambda got: report(0.02, f"Descargando el modelo para limpiar voz: {got}")))
    pointer = folder / "last_best_checkpoint"
    name = pointer.read_text(encoding="utf-8").strip().splitlines()[0].strip() if pointer.exists() else ""
    weights = folder / name if name else None
    if weights is None or not weights.is_file():
        found = sorted(folder.glob("*.pt*")) + sorted(folder.glob("*.pth*"))
        if not found:
            raise RuntimeError(f"No encuentro los pesos del modelo en {folder}. Borra esa carpeta y vuelve a intentarlo.")
        weights = found[0]
    try:
        checkpoint = torch.load(str(weights), map_location="cpu", weights_only=True)
    except Exception:  # older checkpoints carry plain Python objects next to the tensors
        checkpoint = torch.load(str(weights), map_location="cpu", weights_only=False)
    saved = checkpoint.get("model", checkpoint) if isinstance(checkpoint, dict) else checkpoint
    model = MossFormer2_SE_48K(None).model
    state = model.state_dict()
    loaded = 0
    for key, value in state.items():
        for candidate in (key, key.replace("module.", ""), "module." + key):
            if candidate in saved and tuple(saved[candidate].shape) == tuple(value.shape):
                state[key] = saved[candidate]
                loaded += 1
                break
    if loaded < len(state) * 0.9:
        raise RuntimeError("Los pesos del modelo para limpiar voz no encajan con la red: borra la carpeta del modelo "
                           f"({folder}) y vuelve a intentarlo.")
    model.load_state_dict(state)
    return model.to(device).eval()


def _features(audio, torch):
    """Filter banks plus their first and second differences: [frames, 180]."""
    import torchaudio.compliance.kaldi as kaldi
    from torchaudio.functional import compute_deltas
    fb = kaldi.fbank(audio.unsqueeze(0), dither=1.0, frame_length=WIN / ENHANCE_RATE * 1000,
                     frame_shift=HOP / ENHANCE_RATE * 1000, num_mel_bins=MELS, sample_frequency=ENHANCE_RATE,
                     window_type="hamming")
    d1 = compute_deltas(fb.T)
    d2 = compute_deltas(d1)
    return torch.cat([fb, d1.T, d2.T], dim=1)


def _enhance_piece(model, audio, device, torch):
    n = len(audio)
    extra = (-(n - WIN)) % HOP  # whole frames to the end, or the last samples would come back silent
    if extra:
        audio = torch.cat([audio, torch.zeros(extra)])
    window = torch.hamming_window(WIN, periodic=False)
    feats = _features(audio, torch).unsqueeze(0).to(device)
    with torch.no_grad():
        mask = model(feats)[-1][0].float().cpu().T  # [bins, frames]
    spec = torch.stft(audio, WIN, HOP, WIN, center=False, window=window, return_complex=True)
    frames = min(spec.shape[1], mask.shape[1])
    spec = spec[:, :frames] * mask[:, :frames]
    return torch.istft(spec, WIN, HOP, WIN, center=False, window=window, length=len(audio))[:n]


def enhance(model, x: np.ndarray, device: str, progress=lambda v: None) -> np.ndarray:
    """Cleans 48 kHz mono samples in [-1, 1]. Same length out."""
    import torch
    n = len(x)
    if n < WIN:
        return x.copy()
    audio = torch.from_numpy(x.astype(np.float32) * SCALE)
    if n <= ONE_PASS:
        progress(0.5)
        return (_enhance_piece(model, audio, device, torch).numpy() / SCALE).astype(np.float32)
    pad = WINDOW - n if n < WINDOW else (-(n - WINDOW)) % STRIDE
    audio = torch.cat([audio, torch.zeros(pad)])
    total = len(audio)
    out = torch.zeros(total)
    give = (WINDOW - STRIDE) // 2
    starts = list(range(0, total - WINDOW + 1, STRIDE))
    for k, at in enumerate(starts):
        progress(k / len(starts))
        piece = _enhance_piece(model, audio[at:at + WINDOW], device, torch)
        lo = 0 if k == 0 else give
        hi = WINDOW if k == len(starts) - 1 else WINDOW - give
        out[at + lo:at + hi] = piece[lo:hi]
    return (out[:n].numpy() / SCALE).astype(np.float32)


def run(job, progress):
    """job: source, start, end (seconds; end may be null), strength 0..1, out. Writes a 48 kHz mono WAV."""
    prepare_environment()
    import torch
    progress(0.01, "Leyendo el sonido")
    x = read_audio(job["source"], float(job.get("start", 0.0)), job.get("end"))
    if len(x) < ENHANCE_RATE // 10:
        raise RuntimeError("El tramo no tiene sonido suficiente para limpiarlo.")
    device = best_device()
    progress(0.03, "Cargando el modelo para limpiar voz")
    try:
        model = load_model(device, progress)
    except torch.cuda.OutOfMemoryError:
        torch.cuda.empty_cache()
        device = "cpu"
        model = load_model(device, progress)
    seconds = len(x) / ENHANCE_RATE
    y = enhance(model, x, device, lambda v: progress(0.1 + 0.85 * v, f"Limpiando la voz… {v * seconds:.0f} de {seconds:.0f} s"))
    strength = min(1.0, max(0.0, float(job.get("strength", 1.0))))
    y = strength * y + (1.0 - strength) * x
    peak = float(np.abs(y).max()) if len(y) else 0.0
    if peak > 0.99:
        y = y * (0.99 / peak)
    progress(0.97, "Guardando")
    write_wav(job["out"], y, ENHANCE_RATE)
    progress(1.0, "Voz limpia")
    return {"out": job["out"], "seconds": seconds}
