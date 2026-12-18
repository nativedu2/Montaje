"""Sound for a video with MMAudio (Cheng et al., CVPR 2025): ambience and effects that follow what happens on screen.

job: {"items": [{"video": path, "prompt": text, "negative": text, "seconds": float, "seed": int, "out": wav path}]}
MMAudio is trained on 8-second clips, so longer videos are done in 8-second pieces joined with short crossfades.
It makes sounds, not intelligible words: dialogue comes from the voice tasks and lip sync.
"""
from __future__ import annotations

import os
from pathlib import Path

from ..paths import MODELS

CHUNK = 8.0
FADE = 0.25


def _load(device, dtype):
    from mmaudio.eval_utils import all_model_cfg
    from mmaudio.model.networks import get_my_mmaudio
    from mmaudio.model.utils.features_utils import FeaturesUtils
    import torch

    cfg = all_model_cfg["large_44k_v2"]
    cfg.download_if_needed()
    net = get_my_mmaudio(cfg.model_name).to(device, dtype).eval()
    net.load_weights(torch.load(cfg.model_path, map_location=device, weights_only=True))
    feats = FeaturesUtils(tod_vae_ckpt=cfg.vae_path, synchformer_ckpt=cfg.synchformer_ckpt, enable_conditions=True,
                          mode=cfg.mode, bigvgan_vocoder_ckpt=cfg.bigvgan_16k_path,
                          need_vae_encoder=False).to(device, dtype).eval()
    return cfg, net, feats


def _cut(video: str, start: float, seconds: float, out: str):
    """A piece of the video as its own file (MMAudio reads from the start of a file)."""
    import av
    with av.open(video) as src, av.open(out, "w") as dst:
        vs = src.streams.video[0]
        rate = vs.average_rate or 24
        os_ = dst.add_stream("libx264" if "libx264" in av.codecs_available else "mpeg4", rate=rate)
        os_.width, os_.height, os_.pix_fmt = vs.codec_context.width, vs.codec_context.height, "yuv420p"
        offset = float(src.start_time / av.time_base) if src.start_time else 0.0
        if start > 0.5:
            src.seek(int((start + offset - 0.5) / float(vs.time_base)), stream=vs, backward=True)
        n = 0
        for frame in src.decode(vs):
            t = (float(frame.time) if frame.time is not None else 0.0) - offset
            if t < start - 1e-3:
                continue
            if t >= start + seconds:
                break
            img = frame.to_ndarray(format="rgb24")
            f = av.VideoFrame.from_ndarray(img, format="rgb24")
            f.pts = n
            n += 1
            for p in os_.encode(f):
                dst.mux(p)
        for p in os_.encode():
            dst.mux(p)


def run(job, progress):
    import numpy as np
    import soundfile as sf
    import torch
    from mmaudio.eval_utils import generate, load_video
    from mmaudio.model.flow_matching import FlowMatching

    if not torch.cuda.is_available():
        raise RuntimeError("El sonido con IA necesita la tarjeta gráfica NVIDIA.")
    home = MODELS / "mmaudio"
    home.mkdir(parents=True, exist_ok=True)
    os.chdir(home)  # MMAudio downloads its weights to ./weights and ./ext_weights
    progress(0.02, "Cargando MMAudio (la primera vez descarga unos 4 GB)")
    device, dtype = "cuda", torch.bfloat16
    cfg, net, feats = _load(device, dtype)
    seq = cfg.seq_cfg
    results = []
    items = job["items"]
    for n, item in enumerate(items):
        total = float(item.get("seconds") or 0)
        if total <= 0:
            import av
            with av.open(item["video"]) as c:
                total = float(c.duration / av.time_base) if c.duration else CHUNK
        pieces, t = [], 0.0
        while t < total - 0.05:
            pieces.append((t, min(CHUNK, total - t)))
            t += CHUNK - FADE
        out_audio = None
        for k, (start, length) in enumerate(pieces):
            progress(0.05 + 0.9 * (n + k / len(pieces)) / len(items), f"Sonido del plano {n + 1} de {len(items)}, tramo {k + 1} de {len(pieces)}")
            piece = str(Path(item["out"]).with_suffix(f".tramo{k}.mp4"))
            _cut(item["video"], start, length, piece)
            info = load_video(piece, length)
            seq.duration = info.duration_sec
            net.update_seq_lengths(seq.latent_seq_len, seq.clip_seq_len, seq.sync_seq_len)
            fm = FlowMatching(min_sigma=0, inference_mode="euler", num_steps=25)
            rng = torch.Generator(device=device)
            rng.manual_seed(int(item.get("seed", 42)) + k)
            with torch.inference_mode():
                audio = generate(info.clip_frames.unsqueeze(0), info.sync_frames.unsqueeze(0), [item.get("prompt", "")],
                                 negative_text=[item.get("negative", "")], feature_utils=feats, net=net, fm=fm, rng=rng,
                                 cfg_strength=4.5)
            a = audio.float().cpu().numpy()[0]  # (channels, samples)
            a = a.T if a.ndim == 2 else a[:, None]
            os.remove(piece)
            if out_audio is None:
                out_audio = a
            else:
                f = int(FADE * seq.sampling_rate)
                ramp = np.linspace(0, 1, f)[:, None]
                out_audio[-f:] = out_audio[-f:] * (1 - ramp) + a[:f] * ramp
                out_audio = np.concatenate([out_audio, a[f:]])
        out_audio = out_audio[: int(total * seq.sampling_rate)]
        peak = float(np.abs(out_audio).max()) if out_audio.size else 0.0
        if peak > 0.98:
            out_audio = out_audio * (0.98 / peak)
        sf.write(item["out"], out_audio, seq.sampling_rate, subtype="PCM_16")
        results.append({"out": item["out"], "seconds": total})
    progress(1.0, "Terminado")
    return {"items": results}
