"""ComfyUI as the engine for video: started in the background, driven through its local web API, stopped afterwards.

Everything stays in Montaje's folder: the code in runtime/comfyui, the models in models/comfyui/<folder> (diffusion_models,
text_encoders, vae: the folders ComfyUI itself uses) and its inputs, outputs and settings in data/comfyui. It runs in the
AI environment, so it shares PyTorch with the rest. The server only listens on 127.0.0.1.
"""
from __future__ import annotations

import base64
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import uuid
from pathlib import Path

from ..paths import DATA, MODELS, RUNTIME, logs_dir
from .catalog import COMFY_INTERPOLATION, COMFY_MODELS, COMFY_SHIFT, TURBO_SHIFT, WAN14_SHIFT, WAN14_SWITCH

START_TIMEOUT = 300  # first start on Windows compiles and indexes; give it time


def code_dir() -> Path:
    return Path(os.environ.get("MONTAJE_COMFY_DIR") or RUNTIME / "comfyui")


def models_dir() -> Path:
    return MODELS / "comfyui"


def base_dir() -> Path:
    return DATA / "comfyui"


def installed() -> bool:
    return (code_dir() / "main.py").exists()


def wanted() -> bool:
    """ComfyUI is used when it is installed, unless MONTAJE_BACKEND=diffusers asks for the old path."""
    return installed() and os.environ.get("MONTAJE_BACKEND", "").lower() != "diffusers"


# ------------------------------------------------------------------ models
def _candidates(path) -> list[str]:
    return list(path) if isinstance(path, (list, tuple)) else [path]


def model_file(engine: str, role: str) -> Path:
    """The file for a role: the first candidate already downloaded, or else the preferred one."""
    folder, _repo, path = COMFY_MODELS[engine][role]
    options = [models_dir() / folder / Path(p).name for p in _candidates(path)]
    return next((f for f in options if f.exists()), options[0])


def _folder_bytes(folder: Path) -> int:
    total = 0
    for root, _dirs, files in os.walk(folder):
        for f in files:
            try:
                total += os.path.getsize(os.path.join(root, f))
            except OSError:
                pass
    return total


def ensure_interpolation_model(report=lambda text: None) -> str:
    """File name of the frame interpolation model, downloading the first one available."""
    for folder, _repo, path in COMFY_INTERPOLATION:
        target = models_dir() / folder / Path(path).name
        if target.exists():
            return target.name
    last = None
    for folder, repo, path in COMFY_INTERPOLATION:
        try:
            return _download(folder, repo, path, report).name
        except Exception as e:  # a moved or missing file: try the next model
            last = e
    raise ComfyError(f"No se pudo descargar el modelo de cámara lenta: {last}")


def ensure_models(engine: str, report=lambda text: None) -> dict:
    """Downloads what is missing straight into ComfyUI's folders. Returns {role: file name}."""
    names = {}
    for role, (folder, repo, path) in COMFY_MODELS[engine].items():
        have = model_file(engine, role)
        if have.exists():
            names[role] = have.name
            continue
        last = None
        for candidate in _candidates(path):  # a quantised file may be published under a slightly different name
            try:
                names[role] = _download(folder, repo, candidate, report).name
                break
            except Exception as e:
                last = e
        else:
            raise ComfyError(f"No se pudo descargar {Path(_candidates(path)[0]).name}: {last}")
    return names


def _download(folder: str, repo: str, path: str, report) -> Path:
    """Downloads one file straight into models/comfyui/<folder>, resuming a partial download."""
    from .models import prepare_environment
    prepare_environment()
    from huggingface_hub import hf_hub_download
    target = models_dir() / folder / Path(path).name
    staging = models_dir() / ".descargas"
    staging.mkdir(parents=True, exist_ok=True)
    stop = threading.Event()
    start = _folder_bytes(staging)

    def watch():
        while not stop.wait(5.0):
            got = _folder_bytes(staging) - start
            if got > 50 * 2 ** 20:
                report(f"{target.name}: {got / 2 ** 30:.1f} GB".replace(".", ","))

    watcher = threading.Thread(target=watch, daemon=True)
    watcher.start()
    try:
        got = hf_hub_download(repo, path, local_dir=str(staging))
    finally:
        stop.set()
        watcher.join()
    target.parent.mkdir(parents=True, exist_ok=True)
    os.replace(got, target)
    return target


# ------------------------------------------------------------------ workflows (ComfyUI API format)
# Turning the result into pictures in pieces: a whole 720p shot at once needs far more than 8 GB, and on Windows the driver
# then quietly borrows system RAM instead of failing, which makes that last step crawl for many minutes. In tiles of
# 512 px and 32 frames it stays inside the card.
DECODE_TILE, DECODE_OVERLAP, DECODE_FRAMES, DECODE_FRAME_OVERLAP = 512, 64, 32, 4


def decode_node(samples) -> dict:
    return {"class_type": "VAEDecodeTiled", "inputs": {
        "samples": samples, "vae": ["vae", 0], "tile_size": DECODE_TILE, "overlap": DECODE_OVERLAP,
        "temporal_size": DECODE_FRAMES, "temporal_overlap": DECODE_FRAME_OVERLAP}}


def _loaders(names: dict) -> dict:
    return {"unet": {"class_type": "UNETLoader", "inputs": {"unet_name": names["unet"], "weight_dtype": "default"}},
            "clip": {"class_type": "CLIPLoader", "inputs": {"clip_name": names["clip"], "type": "wan", "device": "default"}},
            "vae": {"class_type": "VAELoader", "inputs": {"vae_name": names["vae"]}},
            "pos": {"class_type": "CLIPTextEncode", "inputs": {"text": "", "clip": ["clip", 0]}},
            "neg": {"class_type": "CLIPTextEncode", "inputs": {"text": "", "clip": ["clip", 0]}},
            "model": {"class_type": "ModelSamplingSD3", "inputs": {"model": ["unet", 0], "shift": COMFY_SHIFT}}}


def _finish(wf: dict, prompt, negative, seed, steps, cfg, denoise, prefix) -> dict:
    wf["pos"]["inputs"]["text"] = prompt
    wf["neg"]["inputs"]["text"] = negative
    wf["sample"] = {"class_type": "KSampler", "inputs": {
        "model": ["model", 0], "seed": int(seed), "steps": int(steps), "cfg": float(cfg), "sampler_name": "uni_pc",
        "scheduler": "simple", "positive": ["pos", 0], "negative": ["neg", 0], "latent_image": ["latent", 0],
        "denoise": float(denoise)}}
    wf["decode"] = decode_node(["sample", 0])
    wf["save"] = {"class_type": "SaveImage", "inputs": {"images": ["decode", 0], "filename_prefix": prefix}}
    return wf


def wan22_workflow(names, prompt, negative, width, height, frames, steps, cfg, seed, image=None, prefix="montaje",
                   turbo: bool = False) -> dict:
    """Wan 2.2 5B: text to video, or starting from a picture (a photo, or the last frame of the previous stretch).
    turbo: the 4-step distilled model in GGUF, with its own shift and the plain Euler sampler."""
    wf = _loaders(names)
    if turbo:
        wf["unet"] = {"class_type": "UnetLoaderGGUF", "inputs": {"unet_name": names["unet"]}}
        wf["model"]["inputs"]["shift"] = TURBO_SHIFT
    latent = {"vae": ["vae", 0], "width": int(width), "height": int(height), "length": int(frames), "batch_size": 1}
    if image:
        wf["image"] = {"class_type": "LoadImage", "inputs": {"image": image}}
        latent["start_image"] = ["image", 0]
    wf["latent"] = {"class_type": "Wan22ImageToVideoLatent", "inputs": latent}
    wf = _finish(wf, prompt, negative, seed, steps, cfg, 1.0, prefix)
    if turbo:
        wf["sample"]["inputs"]["sampler_name"] = "euler"
    return wf


def interpolation_workflow(model: str, video: str, multiplier: int, prefix="montaje") -> dict:
    """Frames of a short video in ComfyUI's input folder, with ``multiplier - 1`` new frames between each pair."""
    return {"model": {"class_type": "FrameInterpolationModelLoader", "inputs": {"model_name": model}},
            "video": {"class_type": "LoadVideo", "inputs": {"file": video}},
            "frames": {"class_type": "GetVideoComponents", "inputs": {"video": ["video", 0]}},
            "interp": {"class_type": "FrameInterpolate", "inputs": {"interp_model": ["model", 0], "images": ["frames", 0],
                                                                    "multiplier": int(multiplier)}},
            "save": {"class_type": "SaveImage", "inputs": {"images": ["interp", 0], "filename_prefix": prefix}}}


def wan14_workflow(names, prompt, negative, width, height, frames, seed, image=None, prefix="montaje") -> dict:
    """Wan 2.2 A14B in 4 steps: the layout expert does steps 0-2 and hands its half-finished picture to the detail expert
    for steps 2-4, each with its LightX2V LoRA and without classifier-free guidance (cfg 1), as LightX2V is trained."""
    kind = "i2v" if image else "t2v"
    wf = {"clip": {"class_type": "CLIPLoader", "inputs": {"clip_name": names["clip"], "type": "wan", "device": "default"}},
          "vae": {"class_type": "VAELoader", "inputs": {"vae_name": names["vae"]}},
          "pos": {"class_type": "CLIPTextEncode", "inputs": {"text": prompt, "clip": ["clip", 0]}},
          "neg": {"class_type": "CLIPTextEncode", "inputs": {"text": negative, "clip": ["clip", 0]}}}
    for stage in ("high", "low"):
        wf[f"unet_{stage}"] = {"class_type": "UnetLoaderGGUF", "inputs": {"unet_name": names[f"{kind}_{stage}"]}}
        wf[f"lora_{stage}"] = {"class_type": "LoraLoaderModelOnly", "inputs": {
            "model": [f"unet_{stage}", 0], "lora_name": names[f"{kind}_lora_{stage}"], "strength_model": 1.0}}
        wf[f"model_{stage}"] = {"class_type": "ModelSamplingSD3", "inputs": {"model": [f"lora_{stage}", 0], "shift": WAN14_SHIFT}}
    if image:
        wf["image"] = {"class_type": "LoadImage", "inputs": {"image": image}}
        wf["cond"] = {"class_type": "WanImageToVideo", "inputs": {
            "positive": ["pos", 0], "negative": ["neg", 0], "vae": ["vae", 0], "width": int(width), "height": int(height),
            "length": int(frames), "batch_size": 1, "start_image": ["image", 0]}}
        positive, negative_ref, latent = ["cond", 0], ["cond", 1], ["cond", 2]
    else:
        wf["latent"] = {"class_type": "EmptyHunyuanLatentVideo",
                        "inputs": {"width": int(width), "height": int(height), "length": int(frames), "batch_size": 1}}
        positive, negative_ref, latent = ["pos", 0], ["neg", 0], ["latent", 0]
    common = {"steps": 4, "cfg": 1.0, "sampler_name": "euler", "scheduler": "simple",
              "positive": positive, "negative": negative_ref}
    wf["sample_high"] = {"class_type": "KSamplerAdvanced", "inputs": {
        **common, "model": ["model_high", 0], "add_noise": "enable", "noise_seed": int(seed), "latent_image": latent,
        "start_at_step": 0, "end_at_step": WAN14_SWITCH, "return_with_leftover_noise": "enable"}}
    wf["sample"] = {"class_type": "KSamplerAdvanced", "inputs": {
        **common, "model": ["model_low", 0], "add_noise": "disable", "noise_seed": int(seed),
        "latent_image": ["sample_high", 0], "start_at_step": WAN14_SWITCH, "end_at_step": 10000,
        "return_with_leftover_noise": "disable"}}
    wf["decode"] = decode_node(["sample", 0])
    wf["save"] = {"class_type": "SaveImage", "inputs": {"images": ["decode", 0], "filename_prefix": prefix}}
    return wf


def gguf_node_installed() -> bool:
    return (base_dir() / "custom_nodes" / "ComfyUI-GGUF" / "nodes.py").exists()


def wan21_workflow(names, prompt, negative, width, height, frames, steps, cfg, seed, prefix="montaje") -> dict:
    wf = _loaders(names)
    wf["latent"] = {"class_type": "EmptyHunyuanLatentVideo",
                    "inputs": {"width": int(width), "height": int(height), "length": int(frames), "batch_size": 1}}
    return _finish(wf, prompt, negative, seed, steps, cfg, 1.0, prefix)


def wan21_photo_workflow(names, prompt, negative, width, height, frames, steps, cfg, seed, image, strength,
                         prefix="montaje") -> dict:
    """The photo held still for the whole stretch, then partly re-noised so that it moves but stays recognisable."""
    wf = _loaders(names)
    wf["image"] = {"class_type": "LoadImage", "inputs": {"image": image}}
    wf["fit"] = {"class_type": "ImageScale", "inputs": {"image": ["image", 0], "upscale_method": "lanczos",
                                                        "width": int(width), "height": int(height), "crop": "center"}}
    wf["repeat"] = {"class_type": "RepeatImageBatch", "inputs": {"image": ["fit", 0], "amount": int(frames)}}
    wf["latent"] = {"class_type": "VAEEncode", "inputs": {"pixels": ["repeat", 0], "vae": ["vae", 0]}}
    return _finish(wf, prompt, negative, seed, max(1, int(int(steps) * float(strength))), cfg, float(strength), prefix)


# ------------------------------------------------------------------ server
def _free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _tie_to_this_process(proc: subprocess.Popen):
    """If the AI process is stopped or crashes, Windows closes the server too, so it can't keep the VRAM."""
    if os.name != "nt":
        return
    import ctypes
    from ctypes import wintypes
    k32 = ctypes.windll.kernel32
    job = k32.CreateJobObjectW(None, None)

    class LIMITS(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64),
                    ("LimitFlags", wintypes.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD),
                    ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD), ("SchedulingClass", wintypes.DWORD)]

    class IO(ctypes.Structure):
        _fields_ = [(n, ctypes.c_uint64) for n in ("r", "w", "o", "rb", "wb", "ob")]

    class EXTENDED(ctypes.Structure):
        _fields_ = [("Basic", LIMITS), ("Io", IO), ("ProcessMemoryLimit", ctypes.c_size_t),
                    ("JobMemoryLimit", ctypes.c_size_t), ("PeakProcessMemoryUsed", ctypes.c_size_t),
                    ("PeakJobMemoryUsed", ctypes.c_size_t)]

    info = EXTENDED()
    info.Basic.LimitFlags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    k32.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info))
    k32.AssignProcessToJobObject(job, wintypes.HANDLE(proc._handle))
    proc._montaje_job = job  # the handle must stay open while the server runs


def _linux_parent_death():
    try:
        import ctypes
        import signal
        ctypes.CDLL("libc.so.6").prctl(1, signal.SIGKILL)  # PR_SET_PDEATHSIG
    except Exception:
        pass


class ComfyError(RuntimeError):
    pass


class Server:
    """``with Server() as s:`` starts ComfyUI and stops it at the end."""

    def __init__(self, report=lambda text: None, pinned_memory: bool = True, extra_args=()):
        self.report = report
        self.pinned_memory = pinned_memory
        self.extra_args = list(extra_args)
        self.proc = None
        self.port = None
        self.client_id = uuid.uuid4().hex
        self.log_path = logs_dir() / "comfyui.log"

    @property
    def url(self) -> str:
        return f"http://127.0.0.1:{self.port}"

    def command(self) -> list:
        base = base_dir()
        for sub in ("custom_nodes", "input", "output", "temp", "user"):
            (base / sub).mkdir(parents=True, exist_ok=True)
        models_dir().mkdir(parents=True, exist_ok=True)
        cmd = [sys.executable, "-s", str(code_dir() / "main.py"), "--listen", "127.0.0.1", "--port", str(self.port),
               "--disable-auto-launch", "--base-directory", str(base), "--models-directory", str(models_dir()),
               "--database-url", "sqlite:///:memory:", "--preview-method", "none"]
        try:
            import torch
            if not torch.cuda.is_available():
                cmd.append("--cpu")
        except ImportError:
            pass
        if not self.pinned_memory:
            cmd.append("--disable-pinned-memory")
        return cmd + self.extra_args

    def __enter__(self):
        self.port = _free_port()
        self.log = open(self.log_path, "a", encoding="utf-8", errors="replace")
        self.log.write(f"\n--- {time.strftime('%Y-%m-%d %H:%M:%S')} ComfyUI\n")
        self.log.flush()
        env = dict(os.environ, PYTHONUTF8="1", PYTHONIOENCODING="utf-8")
        flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        self.proc = subprocess.Popen(self.command(), stdout=self.log, stderr=subprocess.STDOUT, cwd=str(code_dir()),
                                     env=env, creationflags=flags,
                                     preexec_fn=_linux_parent_death if os.name != "nt" else None)
        _tie_to_this_process(self.proc)
        end = time.monotonic() + START_TIMEOUT
        self.report("Arrancando ComfyUI…")
        while time.monotonic() < end:
            if self.proc.poll() is not None:
                raise ComfyError("ComfyUI se cerró al arrancar. Revisa data/logs/comfyui.log.\n" + self.log_tail())
            try:
                self.get("/system_stats", timeout=2)
                return self
            except (OSError, urllib.error.URLError):
                time.sleep(0.5)
        self.stop()
        raise ComfyError("ComfyUI no ha arrancado a tiempo. Revisa data/logs/comfyui.log.")

    def __exit__(self, *exc):
        self.stop()

    def stop(self):
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        self.proc = None
        if getattr(self, "log", None):
            self.log.close()
            self.log = None

    def log_tail(self, lines: int = 12) -> str:
        try:
            text = self.log_path.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError:
            return ""
        return "\n".join(text[-lines:])

    # -------------------------------------------------------------- HTTP
    def get(self, path: str, timeout: float = 30):
        with urllib.request.urlopen(self.url + path, timeout=timeout) as r:
            return json.loads(r.read().decode("utf-8"))

    def post(self, path: str, data: dict, timeout: float = 30):
        req = urllib.request.Request(self.url + path, data=json.dumps(data).encode("utf-8"),
                                     headers={"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return json.loads(r.read().decode("utf-8") or "{}")
        except urllib.error.HTTPError as e:
            body = e.read().decode("utf-8", errors="replace")
            raise ComfyError(_explain(body)) from None

    def upload(self, path: str) -> str:
        """Copies a picture into ComfyUI's input folder (same machine, so no HTTP needed). Returns its name there."""
        src = Path(path)
        name = f"montaje_{uuid.uuid4().hex[:10]}{src.suffix.lower() or '.png'}"
        shutil.copyfile(src, base_dir() / "input" / name)
        return name

    # -------------------------------------------------------------- running a workflow
    def run(self, workflow: dict, on_progress=lambda done, total: None, on_node=lambda node: None) -> list[Path]:
        """Queues the workflow, reports sampler steps and which node is working, and returns the saved images."""
        ws = _WebSocket("127.0.0.1", self.port, f"/ws?clientId={self.client_id}")
        try:
            answer = self.post("/prompt", {"prompt": workflow, "client_id": self.client_id})
            if answer.get("node_errors"):
                raise ComfyError(_explain(json.dumps(answer)))
            prompt_id = answer["prompt_id"]
            while True:
                msg = ws.receive(timeout=5.0)
                if msg is None:
                    if self.proc is not None and self.proc.poll() is not None:
                        raise ComfyError("ComfyUI se cerró mientras trabajaba.\n" + self.log_tail())
                    if self._finished(prompt_id):
                        break
                    continue
                kind, data = msg.get("type"), msg.get("data") or {}
                if data.get("prompt_id") not in (None, prompt_id):
                    continue
                if kind == "progress":
                    on_progress(int(data.get("value", 0)), int(data.get("max", 1)) or 1)
                elif kind == "execution_error":
                    raise ComfyError(friendly(data.get("exception_message") or "Error en ComfyUI"))
                elif kind == "execution_interrupted":
                    raise ComfyError("ComfyUI interrumpió el trabajo")
                elif kind == "executing" and data.get("node") is None:
                    break
                elif kind == "executing":
                    on_node(data.get("node"))
                elif kind == "execution_success":
                    break
        finally:
            ws.close()
        return self._images(prompt_id)

    def _finished(self, prompt_id) -> bool:
        try:
            return prompt_id in self.get(f"/history/{prompt_id}", timeout=10)
        except Exception:
            return False

    def _images(self, prompt_id) -> list[Path]:
        entry = {}
        for _ in range(40):
            entry = self.get(f"/history/{prompt_id}").get(prompt_id) or {}
            if entry.get("outputs") or entry.get("status", {}).get("completed"):
                break
            time.sleep(0.25)
        status = entry.get("status") or {}
        if status.get("status_str") == "error":
            for kind, data in status.get("messages", []):
                if kind == "execution_error":
                    raise ComfyError(friendly(data.get("exception_message") or "Error en ComfyUI"))
        out = []
        outputs = entry.get("outputs", {})
        # Only what the SaveImage node wrote: loaders also list previews of their inputs here.
        nodes = [outputs["save"]] if "save" in outputs else list(outputs.values())
        for node in nodes:
            for img in node.get("images", []):
                if img.get("type", "output") == "output":
                    out.append(base_dir() / "output" / img.get("subfolder", "") / img["filename"])
        if not out:
            raise ComfyError("ComfyUI terminó sin devolver fotogramas.\n" + self.log_tail())
        return sorted(out)


def friendly(message: str) -> str:
    low = message.lower()
    if "deserializing header" in low or "header too small" in low or "incomplete metadata" in low:
        return ("Un modelo de la carpeta models\\comfyui está incompleto o dañado. Bórralo y vuelve a generar: "
                "se descargará otra vez.\n" + message)
    return message


def _explain(body: str) -> str:
    """ComfyUI's validation errors, shortened to what a person can act on."""
    try:
        data = json.loads(body)
    except ValueError:
        return body[:400]
    parts = []
    err = data.get("error")
    if isinstance(err, dict):
        parts.append(err.get("message", ""))
    for node, info in (data.get("node_errors") or {}).items():
        for e in info.get("errors", []):
            parts.append(f"{info.get('class_type', node)}: {e.get('message', '')} {e.get('details', '')}".strip())
    return "ComfyUI rechazó el trabajo: " + "; ".join(p for p in parts if p)


class _WebSocket:
    """Just enough of a WebSocket client to read ComfyUI's progress messages, with the standard library only."""

    def __init__(self, host, port, path):
        self.sock = socket.create_connection((host, port), timeout=10)
        key = base64.b64encode(os.urandom(16)).decode()
        self.sock.sendall((f"GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                           f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ComfyError("ComfyUI cerró la conexión de progreso")
            head += chunk
        if b" 101 " not in head.split(b"\r\n", 1)[0]:
            raise ComfyError("ComfyUI no aceptó la conexión de progreso")
        self.buf = head.split(b"\r\n\r\n", 1)[1]

    def _frame(self):
        """(opcode, payload) if a whole frame is buffered, else None. Nothing is consumed until it is complete."""
        buf = self.buf
        if len(buf) < 2:
            return None
        b1, b2 = buf[0], buf[1]
        n, pos = b2 & 0x7F, 2
        if n == 126:
            if len(buf) < 4:
                return None
            n, pos = struct.unpack(">H", buf[2:4])[0], 4
        elif n == 127:
            if len(buf) < 10:
                return None
            n, pos = struct.unpack(">Q", buf[2:10])[0], 10
        mask = None
        if b2 & 0x80:
            if len(buf) < pos + 4:
                return None
            mask, pos = buf[pos:pos + 4], pos + 4
        if len(buf) < pos + n:
            return None
        payload = buf[pos:pos + n]
        self.buf = buf[pos + n:]
        if mask:
            payload = bytes(x ^ mask[i % 4] for i, x in enumerate(payload))
        return b1 & 0x0F, payload

    def _send(self, opcode, payload=b""):
        mask = os.urandom(4)
        head = bytes([0x80 | opcode])
        n = len(payload)
        head += bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n)
        self.sock.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

    def receive(self, timeout=5.0):
        """Next JSON message, or None if nothing arrived in time. Binary preview frames are skipped."""
        end = time.monotonic() + timeout
        while True:
            frame = self._frame()
            if frame is None:
                left = end - time.monotonic()
                if left <= 0:
                    return None
                self.sock.settimeout(left)
                try:
                    chunk = self.sock.recv(65536)
                except socket.timeout:
                    return None
                if not chunk:
                    raise ComfyError("ComfyUI cerró la conexión de progreso")
                self.buf += chunk
                continue
            opcode, payload = frame
            if opcode == 1:
                return json.loads(payload.decode("utf-8"))
            if opcode == 8:
                raise ComfyError("ComfyUI cerró la conexión de progreso")
            if opcode == 9:
                self._send(10, payload)

    def close(self):
        try:
            self._send(8)
        except OSError:
            pass
        self.sock.close()
