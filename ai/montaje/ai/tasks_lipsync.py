"""Lip sync with the MuseTalk 1.5 weights (MIT), run through a small inference loop of our own.

The authors' code needs mmcv and mmpose, which only install on Python 3.10 with an old PyTorch: that
rules out recent cards. MuseTalk itself is a plain diffusers UNet with a Stable Diffusion VAE and
Whisper as the audio encoder, so only face location needs replacing, and OpenCV's detector does it.
It takes about 4 GB of VRAM at half precision.
"""
from __future__ import annotations

import json
import math
import wave
from pathlib import Path

import cv2
import numpy as np

from .catalog import (LIP_FPS, MUSETALK_CONFIG, MUSETALK_REPO, MUSETALK_UNET, VAE_FILES, VAE_REPO, WHISPER_FILES,
                      WHISPER_REPO, YUNET_FILE)
from .models import best_device, file_path, repo_path
from .tasks_video import write_video

BATCH = 8
CROP = 256
MAX_FRAMES = 4500  # Three minutes at 25 fps: frames are kept in RAM.


# ------------------------------------------------------------------ media
def read_frames_at(path: str, fps: int, needed: int) -> list:
    """Decodes RGB frames, resampled in time to ``fps``, stopping once it has ``needed``."""
    import av
    out = []
    with av.open(path) as c:
        stream = c.streams.video[0]
        stream.thread_type = "AUTO"
        base = None
        for frame in c.decode(stream):
            t = float(frame.time) if frame.time is not None else len(out) / fps
            base = t if base is None else base
            array = None
            while (len(out)) / fps <= t - base + 1e-6 and len(out) < needed:
                if array is None:
                    array = frame.to_ndarray(format="rgb24")
                out.append(array)
            if len(out) >= needed:
                break
    return out


def loop_frames(frames: list, needed: int) -> list:
    """Back and forth instead of jumping back to the start, which would show as a cut."""
    if len(frames) >= needed:
        return frames[:needed]
    if len(frames) < 2:
        return frames * needed
    cycle = frames + frames[-2:0:-1]
    return [cycle[i % len(cycle)] for i in range(needed)]


def read_wav_mono(path: str) -> tuple[np.ndarray, int]:
    with wave.open(path, "rb") as w:
        rate, channels, width = w.getframerate(), w.getnchannels(), w.getsampwidth()
        raw = w.readframes(w.getnframes())
    if width != 2:
        raise ValueError("Se esperaba audio de 16 bits")
    samples = np.frombuffer(raw, np.int16).astype(np.float32) / 32768.0
    return (samples.reshape(-1, channels).mean(axis=1) if channels > 1 else samples), rate


def to_16k(samples: np.ndarray, rate: int) -> np.ndarray:
    if rate == 16000:
        return samples
    from math import gcd

    from scipy.signal import resample_poly
    g = gcd(rate, 16000)
    return resample_poly(samples, 16000 // g, rate // g).astype(np.float32)


# ------------------------------------------------------------------ face location
def make_detector():
    """YuNet ships with the application (MIT, 230 KB); OpenCV's built-in cascade is the fallback."""
    try:
        path = str(Path(__file__).parent / "assets" / YUNET_FILE)
        return cv2.FaceDetectorYN.create(path, "", (320, 320), 0.6, 0.3, 50), "yunet"
    except Exception:  # noqa: BLE001 - the fallback needs nothing but OpenCV itself
        return cv2.CascadeClassifier(cv2.data.haarcascades + "haarcascade_frontalface_default.xml"), "haar"


def detect_face(detector, kind: str, frame: np.ndarray):
    """Returns (x1, x2, chin_y, nose_y) for the largest face, or None."""
    h, w = frame.shape[:2]
    bgr = cv2.cvtColor(frame, cv2.COLOR_RGB2BGR)
    if kind == "yunet":
        detector.setInputSize((w, h))
        _, faces = detector.detect(bgr)
        if faces is None or len(faces) == 0:
            return None
        f = max(faces, key=lambda a: a[2] * a[3])
        return float(f[0]), float(f[0] + f[2]), float(f[1] + f[3]), float(f[9])
    gray = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY)
    faces = detector.detectMultiScale(gray, 1.1, 5, minSize=(40, 40))
    if len(faces) == 0:
        return None
    x, y, fw, fh = max(faces, key=lambda a: a[2] * a[3])
    return float(x), float(x + fw), float(y + fh), float(y + fh * 0.58)


def face_track(frames: list, detect, every: int = 5) -> list:
    """One crop box per frame: detected every few frames, interpolated and smoothed so it doesn't jitter."""
    n = len(frames)
    found = {}
    for i in range(0, n, every):
        box = detect(frames[i])
        if box is not None:
            found[i] = box
    if not found:
        return [None] * n
    keys = sorted(found)
    data = np.array([found[k] for k in keys], np.float64)
    positions = np.arange(n)
    columns = [np.interp(positions, keys, data[:, c]) for c in range(4)]
    width = max(1, 2 * 6 + 1)
    kernel = np.ones(width) / width
    smooth = [np.convolve(np.pad(col, 6, mode="edge"), kernel, mode="valid") for col in columns]
    h, w = frames[0].shape[:2]
    boxes = []
    for i in range(n):
        nearest = min(abs(i - keys[np.searchsorted(keys, i).clip(0, len(keys) - 1)]),
                      abs(i - keys[max(0, np.searchsorted(keys, i) - 1)]))
        if nearest > 3 * every:
            boxes.append(None)  # The face is gone for a while: leave those frames alone.
            continue
        x1, x2, chin, nose = (smooth[c][i] for c in range(4))
        # The model expects the nose at mid height, because it repaints the lower half of the crop.
        top = nose - (chin - nose)
        y1, y2 = int(max(0, top)), int(min(h, chin + (chin - top) * 0.04))
        x1, x2 = int(max(0, x1)), int(min(w, x2))
        boxes.append((x1, y1, x2, y2) if x2 - x1 >= 32 and y2 - y1 >= 32 else None)
    return boxes


def lower_face_mask(height: int, width: int) -> np.ndarray:
    """Ellipse over mouth and jaw with a wide blurred edge, so the seam with the original face doesn't show."""
    y, x = np.mgrid[0:height, 0:width].astype(np.float32)
    nx = (x - width / 2) / (width * 0.44)
    ny = (y - height * 0.70) / (height * 0.30)
    hard = (np.sqrt(nx * nx + ny * ny) <= 1.0).astype(np.float32)
    sigma = max(1.0, width * 0.05)
    return np.clip(cv2.GaussianBlur(hard, (0, 0), sigma), 0, 1)[..., None]


def match_colour(patch: np.ndarray, region: np.ndarray, mask: np.ndarray) -> np.ndarray:
    """The model shifts skin tones slightly; matching mean and spread to the original face hides the patch."""
    weight = mask[..., 0] > 0.5
    if weight.sum() < 16:
        return patch
    out = patch.copy()
    for c in range(3):
        p, r = patch[..., c][weight], region[..., c][weight]
        ps, rs = p.std(), r.std()
        scale = np.clip(rs / ps, 0.8, 1.25) if ps > 1e-3 else 1.0
        out[..., c] = (patch[..., c] - p.mean()) * scale + r.mean()
    return np.clip(out, 0, 255)


def sharpen(patch: np.ndarray, upscale: float) -> np.ndarray:
    """The model draws at 256 pixels; on a large face the enlarged mouth looks soft, so it gets a mild unsharp mask."""
    if upscale <= 1.3:
        return patch
    amount = min(0.6, 0.25 * (upscale - 1.0))
    blurred = cv2.GaussianBlur(patch, (0, 0), 1.2)
    return np.clip(patch + amount * (patch - blurred), 0, 255)


# ------------------------------------------------------------------ models
class PositionalEncoding:
    """Fixed sine table added to the audio features, as in MuseTalk."""

    def __init__(self, d_model: int = 384, max_len: int = 5000):
        import torch
        position = torch.arange(0, max_len, dtype=torch.float32).unsqueeze(1)
        div = torch.exp(torch.arange(0, d_model, 2).float() * (-math.log(10000.0) / d_model))
        pe = torch.zeros(1, max_len, d_model)
        pe[0, :, 0::2] = torch.sin(position * div)
        pe[0, :, 1::2] = torch.cos(position * div)
        self.pe = pe

    def __call__(self, x):
        return x + self.pe[:, :x.shape[1], :].to(x.device, x.dtype)


def load_models(device):
    import torch
    from diffusers import AutoencoderKL, UNet2DConditionModel
    from transformers import AutoFeatureExtractor, WhisperModel
    dtype = torch.float16 if device == "cuda" else torch.float32
    with open(file_path(MUSETALK_REPO, MUSETALK_CONFIG), encoding="utf-8") as f:
        config = json.load(f)
    unet = UNet2DConditionModel.from_config(config)
    state = torch.load(file_path(MUSETALK_REPO, MUSETALK_UNET), map_location="cpu", weights_only=True)
    unet.load_state_dict(state)
    del state
    unet = unet.to(device, dtype=dtype).eval()
    vae = AutoencoderKL.from_pretrained(repo_path(VAE_REPO, VAE_FILES)).to(device, dtype=dtype).eval()
    whisper_root = repo_path(WHISPER_REPO, WHISPER_FILES)
    extractor = AutoFeatureExtractor.from_pretrained(whisper_root)
    whisper = WhisperModel.from_pretrained(whisper_root).to(device, dtype=dtype).eval()
    return unet, vae, whisper, extractor, dtype


def audio_prompts(samples_16k, frames, whisper, extractor, device, dtype, fps=LIP_FPS, left=2, right=2):
    """One block of Whisper features per video frame: 10 time steps of 5 layers, flattened to 50."""
    import torch
    rate = 16000
    chunks = []
    with torch.no_grad():
        for start in range(0, max(1, len(samples_16k)), 30 * rate):
            inputs = extractor(samples_16k[start:start + 30 * rate], return_tensors="pt", sampling_rate=rate).input_features
            layers = whisper.encoder(inputs.to(device, dtype=dtype), output_hidden_states=True).hidden_states
            chunks.append(torch.stack(layers, dim=2))
    features = torch.cat(chunks, dim=1)
    seconds = len(samples_16k) / rate
    audio_fps = 50
    multiplier = audio_fps / fps
    features = features[:, :math.floor(seconds * audio_fps)]
    pad = math.ceil(multiplier)
    features = torch.cat([torch.zeros_like(features[:, :pad * left]), features,
                          torch.zeros_like(features[:, :pad * 3 * right])], dim=1)
    per_frame = 2 * (left + right + 1)
    blocks = []
    for i in range(frames):
        index = math.floor(i * multiplier)
        clip = features[:, index:index + per_frame]
        if clip.shape[1] < per_frame:  # Past the end of the speech: silence.
            clip = torch.cat([clip, torch.zeros_like(features[:, :per_frame - clip.shape[1]])], dim=1)
        blocks.append(clip)
    out = torch.cat(blocks, dim=0)
    b, t, layers, width = out.shape
    return out.reshape(b, t * layers, width)


def _to_tensor(batch: np.ndarray, device, dtype):
    import torch
    x = torch.from_numpy(batch).to(device, dtype=dtype) / 255.0
    return x.permute(0, 3, 1, 2) * 2 - 1


def speech_weights(samples_16k: np.ndarray, frames: int, fps: int = LIP_FPS, fade: int = 4) -> list[float]:
    """How much each frame's mouth is repainted: 1 while there's voice, 0 once it's over, fading over a few frames.

    Without this the mouth carries on talking through the silence at the end, and through the rest of a shot longer
    than its dialogue. Quiet stretches in the middle of the speech are left to the model, which closes the mouth.
    """
    rate = 16000
    hop = rate // fps
    usable = len(samples_16k) // hop
    if usable == 0:
        return [0.0] * frames
    rms = np.sqrt(np.mean(samples_16k[:usable * hop].reshape(usable, hop).astype(np.float64) ** 2, axis=1))
    loud = np.nonzero(rms > max(0.01, rms.max() * 0.05))[0]
    if len(loud) == 0:
        return [0.0] * frames
    end = int(loud[-1]) + 2  # The last syllable's mouth shape needs a couple of frames to close.
    return [1.0 if i < end else max(0.0, 1.0 - (i - end + 1) / (fade + 1)) for i in range(frames)]


def sync_frames(frames, boxes, prompts, unet, vae, dtype, device, progress=lambda v: None, weights=None):
    """Repaints the lower half of each face from the audio and blends it back into the frame."""
    import torch
    pe = PositionalEncoding(int(prompts.shape[-1]))
    scale = vae.config.scaling_factor
    timestep = torch.tensor([0], device=device)
    out = list(frames)
    weights = weights or [1.0] * len(frames)
    todo = [i for i, b in enumerate(boxes) if b is not None and weights[i] > 0]
    with torch.no_grad():
        for start in range(0, len(todo), BATCH):
            indices = todo[start:start + BATCH]
            crops = np.stack([cv2.resize(frames[i][boxes[i][1]:boxes[i][3], boxes[i][0]:boxes[i][2]], (CROP, CROP),
                                         interpolation=cv2.INTER_LANCZOS4) for i in indices])
            reference = _to_tensor(crops, device, dtype)
            masked = reference.clone()
            masked[:, :, CROP // 2:, :] = -1
            latents = torch.cat([vae.encode(masked).latent_dist.sample() * scale,
                                 vae.encode(reference).latent_dist.sample() * scale], dim=1)
            audio = pe(prompts[indices].to(device, dtype=dtype))
            predicted = unet(latents, timestep, encoder_hidden_states=audio).sample
            images = vae.decode(predicted / scale).sample
            images = ((images / 2 + 0.5).clamp(0, 1).permute(0, 2, 3, 1).float().cpu().numpy() * 255).round().astype(np.uint8)
            for i, image in zip(indices, images):
                x1, y1, x2, y2 = boxes[i]
                w, h = x2 - x1, y2 - y1
                patch = cv2.resize(image, (w, h), interpolation=cv2.INTER_LANCZOS4).astype(np.float32)
                mask = lower_face_mask(h, w) * weights[i]
                result = frames[i].copy()
                region = result[y1:y2, x1:x2].astype(np.float32)
                patch = sharpen(match_colour(patch, region, mask), max(w, h) / CROP)
                result[y1:y2, x1:x2] = (region * (1 - mask) + patch * mask).round().astype(np.uint8)
                out[i] = result
            progress((start + len(indices)) / max(1, len(todo)))
    return out


def run(job, progress):
    import torch
    device = best_device()
    items = job["items"]
    progress(0.01, "Cargando el modelo de labios")
    unet, vae, whisper, extractor, dtype = load_models(device)
    detector, kind = make_detector()
    results = []
    for n, item in enumerate(items):
        base, span = 0.05 + 0.95 * n / len(items), 0.95 / len(items)
        samples, rate = read_wav_mono(item["audio"])
        samples = to_16k(samples, rate)
        # The whole shot, not just the voice: after it the face is left as the video had it.
        speech = len(samples) / 16000
        needed = max(1, math.floor(max(speech, float(item.get("seconds") or 0)) * LIP_FPS))
        if needed > MAX_FRAMES:
            raise ValueError("El diálogo dura más de tres minutos. Divídelo en varios planos.")
        progress(base, f"Labios {n + 1} de {len(items)}: buscando la cara")
        frames = loop_frames(read_frames_at(item["video"], LIP_FPS, needed), needed)
        if not frames:
            raise ValueError(f"No se pudo leer el vídeo: {item['video']}")
        boxes = face_track(frames, lambda f: detect_face(detector, kind, f))
        faces = sum(b is not None for b in boxes)
        prompts = audio_prompts(samples, len(frames), whisper, extractor, device, dtype)
        weights = speech_weights(samples, len(frames))

        def report(v, base=base, span=span, n=n):
            progress(base + span * v * 0.95, f"Labios {n + 1} de {len(items)}")

        synced = sync_frames(frames, boxes, prompts, unet, vae, dtype, device, report, weights)
        write_video(item["out"], synced, LIP_FPS)
        results.append({"out": item["out"], "frames": len(frames), "frames_with_face": faces})
        if device == "cuda":
            torch.cuda.empty_cache()
    progress(1.0, "Labios listos")
    return {"items": results}
