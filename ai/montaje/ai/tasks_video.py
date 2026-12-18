"""Text to video with Wan 2.1 1.3B, ordered to stay under 8 GB.

The text encoder alone (about 11 GB) is bigger than the card, so it goes through the GPU a few layers at a
time, and it's freed before the video model loads. Without a GPU it runs on the CPU.
"""
from __future__ import annotations

import gc
import os
from pathlib import Path

from .catalog import WAN22_FILES, WAN22_FPS, WAN22_REPO, WAN_FLOW_SHIFT_480, WAN_FPS, WAN_REPO
from .models import best_device, ensure_downloaded, repo_path, require_gpu


def write_video(path: str, frames, fps, comment: str = "Generado con IA (Montaje)"):
    """Takes uint8 RGB arrays and writes them almost losslessly; later steps will re-encode. fps: int or Fraction."""
    from fractions import Fraction

    import av
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    tmp = path + ".part.mp4"
    frames = iter(frames)
    first = next(frames)
    h, w = first.shape[:2]
    with av.open(tmp, "w", format="mp4") as c:
        c.metadata["comment"] = comment
        s = c.add_stream("libx264", rate=fps if isinstance(fps, Fraction) else Fraction(fps).limit_denominator(1001))
        s.width, s.height = w - w % 2, h - h % 2
        s.pix_fmt = "yuv420p"
        s.options = {"crf": "12", "preset": "veryfast"}
        s.codec_context.colorspace = 1
        s.codec_context.color_primaries = 1
        s.codec_context.color_trc = 1
        s.codec_context.color_range = 1

        def put(array):
            frame = av.VideoFrame.from_ndarray(array[:s.height, :s.width], format="rgb24")
            frame = frame.reformat(format="yuv420p", dst_colorspace=1, dst_color_range=1)
            frame.colorspace = 1
            frame.color_range = 1
            for pkt in s.encode(frame):
                c.mux(pkt)

        put(first)
        for array in frames:
            put(array)
        for pkt in s.encode():
            c.mux(pkt)
    os.replace(tmp, path)


def encode_prompts(items, progress):
    """Returns one (positive, negative) pair per item."""
    import torch
    from diffusers import WanPipeline
    progress(0.005, "Comprobando el modelo de vídeo")
    root = ensure_downloaded(WAN_REPO, lambda got: progress(
        0.005, f"Descargando el modelo de vídeo: {got} (hasta unos 28 GB en total). La GPU se usa después."))
    cuda = torch.cuda.is_available()
    progress(0.01, "Preparando el texto en la GPU" if cuda else "Preparando el texto en la CPU")
    pipe = WanPipeline.from_pretrained(root, transformer=None, vae=None, torch_dtype=torch.bfloat16)
    device = torch.device("cuda" if cuda else "cpu")
    if cuda:
        from diffusers.hooks import apply_group_offloading
        # A few layers on the card at a time: much faster than the CPU, and it never fills the 8 GB.
        apply_group_offloading(pipe.text_encoder, onload_device=device, offload_device=torch.device("cpu"),
                               offload_type="block_level", num_blocks_per_group=4)
    else:
        pipe.to("cpu")
    done = {}
    out = []
    dtype = torch.float16 if cuda else torch.float32
    with torch.no_grad():
        for item in items:
            key = (item["prompt"], item["negative"])
            if key not in done:
                pos, neg = pipe.encode_prompt(prompt=item["prompt"], negative_prompt=item["negative"],
                                              do_classifier_free_guidance=True, device=device)
                done[key] = (pos.to("cpu", dtype), neg.to("cpu", dtype))
            out.append(done[key])
    del pipe
    gc.collect()
    if cuda:
        torch.cuda.empty_cache()
    return out


def load_video_pipeline(pipeline_class=None):
    import torch
    from diffusers import AutoencoderKLWan, UniPCMultistepScheduler, WanPipeline, WanTransformer3DModel
    pipeline_class = pipeline_class or WanPipeline
    root = repo_path(WAN_REPO)
    device = best_device()
    dtype = torch.bfloat16 if device == "cuda" else torch.float32
    # The VAE stays at 32 bits: the model's authors note artefacts at lower precision.
    vae = AutoencoderKLWan.from_pretrained(root, subfolder="vae", torch_dtype=torch.float32)
    transformer = WanTransformer3DModel.from_pretrained(root, subfolder="transformer", torch_dtype=dtype)
    pipe = pipeline_class.from_pretrained(root, vae=vae, transformer=transformer, text_encoder=None, tokenizer=None,
                                          torch_dtype=dtype)
    pipe.scheduler = UniPCMultistepScheduler.from_config(pipe.scheduler.config, flow_shift=WAN_FLOW_SHIFT_480)
    vae.enable_tiling()
    vae.enable_slicing()
    if device == "cuda":
        total = torch.cuda.get_device_properties(0).total_memory / 2 ** 30
        if total < 7.0:
            # Tighter cards keep only the layer in use on the GPU: slower, but it fits.
            transformer.enable_group_offload(onload_device=torch.device("cuda"), offload_device=torch.device("cpu"),
                                             offload_type="block_level", num_blocks_per_group=2)
            pipe.to("cuda")
        else:
            pipe.enable_model_cpu_offload()
    return pipe, device


def run(job, progress):
    import torch
    gpu = require_gpu()
    items = job["items"]
    embeds = encode_prompts(items, progress)
    progress(0.06, f"Cargando el modelo de vídeo en {gpu}")
    pipe, device = load_video_pipeline()
    span = 0.92 / len(items)
    for i, (item, (positive, negative)) in enumerate(zip(items, embeds)):
        base = 0.07 + span * i
        steps = int(item["steps"])
        progress(base, f"Plano {i + 1} de {len(items)}")

        def on_step(_pipe, step, _timestep, kwargs, base=base, steps=steps, i=i):
            progress(base + span * (step + 1) / steps * 0.93, f"Plano {i + 1} de {len(items)}: paso {step + 1} de {steps}")
            return kwargs

        generator = torch.Generator("cpu").manual_seed(int(item["seed"]))
        with torch.inference_mode():
            result = pipe(prompt_embeds=positive.to(device), negative_prompt_embeds=negative.to(device), width=int(item["width"]),
                          height=int(item["height"]), num_frames=int(item["frames"]), num_inference_steps=steps,
                          guidance_scale=float(item["guidance"]), generator=generator, output_type="np",
                          callback_on_step_end=on_step)
        video = result.frames[0]
        write_video(item["out"], ((frame.clip(0, 1) * 255).round().astype("uint8") for frame in video), WAN_FPS)
        del result, video
        gc.collect()
        if device == "cuda":
            torch.cuda.empty_cache()
    progress(1.0, "Vídeo listo")


def load_photo_pipeline():
    from diffusers import WanVideoToVideoPipeline
    return load_video_pipeline(WanVideoToVideoPipeline)


def join_parts(parts: list[str], out: str, fps: int):
    """Each stretch begins on the last frame of the one before, so that repeated frame is dropped."""
    import av
    if len(parts) == 1:
        os.replace(parts[0], out)
        return

    def frames():
        for n, part in enumerate(parts):
            with av.open(part) as c:
                for k, frame in enumerate(c.decode(c.streams.video[0])):
                    if n == 0 or k > 0:
                        yield frame.to_ndarray(format="rgb24")

    write_video(out, frames(), fps)


def run_photo(job, progress):
    """A stretch that's finished stays on disk, so cancelling a long shot only loses the stretch in progress."""
    import torch
    from PIL import Image
    gpu = require_gpu()
    items = job["items"]
    embeds = encode_prompts(items, progress)
    progress(0.06, f"Cargando el modelo de vídeo en {gpu}")
    pipe, device = load_photo_pipeline()
    total = sum(len(item["segments"]) * int(int(item["steps"]) * float(item["strength"])) for item in items)
    done = 0
    for i, (item, (positive, negative)) in enumerate(zip(items, embeds)):
        steps = int(int(item["steps"]) * float(item["strength"]))
        count = len(item["segments"])
        image, parts = item["image"], []
        for s, frames in enumerate(item["segments"]):
            part, last = f"{item['out']}.tramo{s:02d}.mp4", f"{item['out']}.tramo{s:02d}.png"
            label = f"Plano {i + 1} de {len(items)}" + (f", tramo {s + 1} de {count}" if count > 1 else "")
            base = done
            progress(0.07 + 0.92 * base / total, label)
            if not os.path.exists(part):
                def on_step(_pipe, step, _timestep, kwargs, base=base, steps=steps, label=label):
                    progress(0.07 + 0.92 * (base + step + 1) / total, f"{label}: paso {step + 1} de {steps}")
                    return kwargs

                generator = torch.Generator("cpu").manual_seed(int(item["seed"]) + s)
                with Image.open(image) as photo, torch.inference_mode():
                    result = pipe(video=[photo.convert("RGB")] * int(frames), prompt_embeds=positive.to(device),
                                  negative_prompt_embeds=negative.to(device), width=int(item["width"]), height=int(item["height"]),
                                  num_inference_steps=int(item["steps"]), strength=float(item["strength"]),
                                  guidance_scale=float(item["guidance"]), generator=generator, output_type="np",
                                  callback_on_step_end=on_step)
                video = (result.frames[0].clip(0, 1) * 255).round().astype("uint8")
                # The picture first: a finished video file must always have its last frame next to it.
                Image.fromarray(video[-1]).save(last + ".part", format="PNG")
                os.replace(last + ".part", last)
                write_video(part, iter(video), WAN_FPS)
                del result, video
                gc.collect()
                if device == "cuda":
                    torch.cuda.empty_cache()
            done += steps
            parts.append(part)
            image = last
        progress(0.07 + 0.92 * done / total, f"Plano {i + 1} de {len(items)}: uniendo")
        join_parts(parts, item["out"], WAN_FPS)
        for s in range(count):
            for leftover in (f"{item['out']}.tramo{s:02d}.mp4", f"{item['out']}.tramo{s:02d}.png"):
                if os.path.exists(leftover):
                    os.unlink(leftover)
    progress(1.0, "Vídeo listo")


# Loading the next layers while the current ones work needs the whole model in locked ("pinned") RAM, about 10 GB
# for Wan 2.2. Windows often refuses that much (CUDA_ERROR_ALREADY_MAPPED from cuMemHostAlloc), so it is only tried with
# plenty of free memory, and a refusal at any point falls back to plain offloading: a little slower, same result.
STREAM_MIN_FREE_GB = 32


def pinned_memory_error(err: BaseException) -> bool:
    text = str(err).lower()
    return any(k in text for k in ("already mapped", "cumemhostalloc", "allocate physical memory", "pin_memory",
                                   "pinned memory", "cudahostalloc"))


def can_stream() -> bool:
    if os.environ.get("MONTAJE_NO_STREAM") == "1":
        return False
    try:
        import psutil
        return psutil.virtual_memory().available / 2 ** 30 >= STREAM_MIN_FREE_GB
    except Exception:
        return False


def load_wan22(stream: bool | None = None):
    """Wan 2.2 5B for both text and photo. Far bigger than 8 GB, so only a few layers at a time are on the GPU."""
    import torch
    from diffusers import AutoencoderKLWan, WanImageToVideoPipeline, WanPipeline, WanTransformer3DModel
    root = ensure_downloaded(WAN22_REPO, lambda got: None, WAN22_FILES)
    device = best_device()
    dtype = torch.bfloat16 if device == "cuda" else torch.float32
    vae = AutoencoderKLWan.from_pretrained(root, subfolder="vae", torch_dtype=torch.float32)
    transformer = WanTransformer3DModel.from_pretrained(root, subfolder="transformer", torch_dtype=dtype)
    photo = WanImageToVideoPipeline.from_pretrained(root, vae=vae, transformer=transformer, text_encoder=None, tokenizer=None,
                                                    image_encoder=None, image_processor=None, torch_dtype=dtype)
    text = WanPipeline(tokenizer=None, text_encoder=None, transformer=transformer, vae=vae, scheduler=photo.scheduler,
                       expand_timesteps=photo.config.expand_timesteps)
    # Decoding is what overflows the card on this model when the video isn't split into tiles.
    vae.enable_tiling()
    vae.enable_slicing()
    if device == "cuda":
        # Four of its 30 layers at a time (about 1.3 GB); with streams the next four load while these work. The whole
        # model never needs more than about 3 GB of the card, leaving room for the frames and the VAE within 8 GB.
        if stream is None:
            stream = can_stream()
        transformer.enable_group_offload(onload_device=torch.device("cuda"), offload_device=torch.device("cpu"),
                                         offload_type="block_level", num_blocks_per_group=4, use_stream=stream)
        vae.to("cuda")
    return text, photo, device


def run_wan22(job, progress):
    """Each item: segments, and an optional starting image. The first stretch comes from the text or the photo; each next one
    continues from the last frame of the one before. Finished stretches stay on disk, so cancelling loses only the current one."""
    import torch
    from PIL import Image
    gpu = require_gpu()
    items = job["items"]
    embeds = encode_prompts(items, progress)
    progress(0.05, "Comprobando el modelo Wan 2.2")
    ensure_downloaded(WAN22_REPO, lambda got: progress(
        0.05, f"Descargando Wan 2.2: {got} (unos 20 GB la primera vez). La GPU se usa después."), WAN22_FILES)
    progress(0.06, f"Cargando Wan 2.2 en {gpu}")
    stream = can_stream()
    try:
        text_pipe, photo_pipe, device = load_wan22(stream)
    except Exception as e:
        if not (stream and pinned_memory_error(e)):
            raise
        stream = False
        gc.collect()
        torch.cuda.empty_cache()
        text_pipe, photo_pipe, device = load_wan22(False)
    total = sum(len(item["segments"]) * int(item["steps"]) for item in items)
    done = 0
    for i, (item, (positive, negative)) in enumerate(zip(items, embeds)):
        steps = int(item["steps"])
        count = len(item["segments"])
        image, parts = item.get("image"), []
        for s, frames in enumerate(item["segments"]):
            part, last = f"{item['out']}.tramo{s:02d}.mp4", f"{item['out']}.tramo{s:02d}.png"
            label = f"Plano {i + 1} de {len(items)}" + (f", tramo {s + 1} de {count}" if count > 1 else "")
            base = done
            progress(0.07 + 0.92 * base / total, label)
            if not os.path.exists(part):
                def on_step(_pipe, step, _timestep, kwargs, base=base, steps=steps, label=label):
                    progress(0.07 + 0.92 * (base + step + 1) / total, f"{label}: paso {step + 1} de {steps}")
                    return kwargs

                common = dict(prompt_embeds=positive.to(device), negative_prompt_embeds=negative.to(device),
                              width=int(item["width"]), height=int(item["height"]), num_frames=int(frames),
                              num_inference_steps=steps, guidance_scale=float(item["guidance"]),
                              generator=torch.Generator("cpu").manual_seed(int(item["seed"]) + s), output_type="np",
                              callback_on_step_end=on_step)
                def generate():
                    with torch.inference_mode():
                        if image is None:
                            return text_pipe(**common)
                        with Image.open(image) as picture:
                            return photo_pipe(image=picture.convert("RGB"), **common)
                try:
                    result = generate()
                except Exception as e:
                    if not (stream and pinned_memory_error(e)):
                        raise
                    # The locked RAM ran out mid-way: start this stretch again without streams.
                    progress(0.07 + 0.92 * base / total, f"{label}: memoria bloqueada insuficiente, sigo sin ella")
                    stream = False
                    del text_pipe, photo_pipe
                    gc.collect()
                    torch.cuda.empty_cache()
                    text_pipe, photo_pipe, device = load_wan22(False)
                    common["generator"] = torch.Generator("cpu").manual_seed(int(item["seed"]) + s)
                    result = generate()
                video = (result.frames[0].clip(0, 1) * 255).round().astype("uint8")
                # The picture first: a finished video file must always have its last frame next to it.
                Image.fromarray(video[-1]).save(last + ".part", format="PNG")
                os.replace(last + ".part", last)
                write_video(part, iter(video), WAN22_FPS)
                del result, video
                gc.collect()
                if device == "cuda":
                    torch.cuda.empty_cache()
            done += steps
            parts.append(part)
            image = last
        progress(0.07 + 0.92 * done / total, f"Plano {i + 1} de {len(items)}: uniendo")
        join_parts(parts, item["out"], WAN22_FPS)
        for s in range(count):
            for leftover in (f"{item['out']}.tramo{s:02d}.mp4", f"{item['out']}.tramo{s:02d}.png"):
                if os.path.exists(leftover):
                    os.unlink(leftover)
    progress(1.0, "Vídeo listo")
