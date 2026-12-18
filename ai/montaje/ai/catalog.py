"""What the AI studio can use. Standard library only, because both the editor and the AI environments import it."""
from __future__ import annotations

# Everything else about the video model is in tasks_video. Wan 2.1 1.3B is the one with an official
# figure under 8 GB (8.19 GB at 480p, 5 s) and an open licence (Apache 2.0).
WAN_REPO = "Wan-AI/Wan2.1-T2V-1.3B-Diffusers"
WAN_FPS = 16
WAN_FLOW_SHIFT_480 = 3.0

# Wan 2.2 TI2V-5B (Apache 2.0): better picture and movement than 2.1, and it really starts from a photo. It's bigger than the
# card, so it runs a few layers at a time. Its text encoder is 2.1's, so that part isn't downloaded twice.
WAN22_REPO = "Wan-AI/Wan2.2-TI2V-5B-Diffusers"
WAN22_FILES = ["model_index.json", "scheduler/*", "transformer/*", "vae/*"]
WAN22_FPS = 24

# width and height for 16:9; vertical swaps them. Wan needs 4k+1 frames; 2.1 sizes in multiples of 16, 2.2 of 32.
# max_frames is per stretch on Wan 2.2: longer shots continue from the last frame of the stretch before.
PROFILES = {
    "rapida": {"label": "Rápida y buena (Wan 2.2 5B Turbo en 4 pasos, 1280×704, cualquier duración)", "engine": "wan22t",
               "size": (1280, 704), "max_frames": 121, "steps": 4, "guidance": 1.0},
    "maxima": {"label": "Máxima (Wan 2.2 14B en 4 pasos, 832×480, cualquier duración)", "engine": "wan14", "size": (832, 480),
               "max_frames": 81, "steps": 4, "guidance": 1.0},
    "borrador": {"label": "Borrador (Wan 2.1, rápido, 512×288, hasta 3 s)", "engine": "wan21", "size": (512, 288), "max_frames": 49,
                 "steps": 18, "guidance": 5.0},
    "normal": {"label": "Normal (Wan 2.2, 832×480, cualquier duración)", "engine": "wan22", "size": (832, 480), "max_frames": 81,
               "steps": 30, "guidance": 5.0},
    "alta": {"label": "Alta (Wan 2.2, 1280×704, muy lento)", "engine": "wan22", "size": (1280, 704), "max_frames": 81,
             "steps": 40, "guidance": 5.0},
}
ASPECTS = {"16:9": "Horizontal 16:9", "9:16": "Vertical 9:16"}
DEFAULT_NEGATIVE = (
    "bright tones, overexposed, static, blurred details, subtitles, text, watermark, worst quality, low quality, "
    "JPEG artifacts, ugly, deformed, disfigured, extra fingers, poorly drawn hands, poorly drawn face, "
    "fused fingers, still picture, messy background, many people in the background, walking backwards"
)

# Starting from a photo in Borrador, with Wan 2.1 1.3B, which can't take a picture: the photo is repeated as a
# still video and the model repaints it with movement. Higher strength moves more and looks less like the photo. The schedule is
# bent towards noise: strength 0.4 already means about two parts noise to one of photo, and 0.7 would leave almost nothing of it.
WAN_PHOTO_STRIDE = 32
# max_frames is per stretch: longer shots chain several.
PHOTO_PROFILES = {"borrador": {"area": 512 * 288, "max_frames": 49, "steps": 18, "guidance": 5.0, "strength": 0.4}}
PHOTO_MOTIONS = {"ai": "Animar con IA", "still": "Foto fija con zoom suave"}
PHOTO_DEFAULT_PROMPT = "natural subtle movement, gentle camera motion"

PIPER_REPO = "rhasspy/piper-voices"
# Natural voices: Chatterbox reads the text imitating a sample of the Piper voice, so it keeps its Spanish (Spain) speaker
# but gets far more natural intonation. Slower, and its output carries Chatterbox's inaudible watermark.
NATURAL_VOICES = {
    "davefx_natural": {"label": "David natural (hombre, España)", "base": "davefx"},
    "sharvard_f_natural": {"label": "Sharvard mujer natural (España)", "base": "sharvard_f"},
    "sharvard_m_natural": {"label": "Sharvard hombre natural (España)", "base": "sharvard_m"},
}
NATURAL_SAMPLE = ("Buenos días. Hoy vamos a contar una historia sencilla, con calma y con ganas. Al principio parecía un día como "
                  "cualquier otro, pero poco a poco todo empezó a cambiar. ¿Te lo puedes creer? Yo tampoco.")
# Cloning with a Spain Spanish accent: VoicePowered Spanish v1, an F5-TTS fine-tune for castellano peninsular (1,35 GB).
# Chatterbox (multilingual) leans towards Latin American Spanish, so it stays only as the alternative engine.
F5_ES_REPO = "VoicePoweredAI/VoicePoweredAI_Spanish_v1"
F5_ES_CKPT = "spanish_v1/model_esp.safetensors"
F5_ES_VOCOS = ["vocos/config.yaml", "vocos/pytorch_model.bin"]
# VoicePowered was fine-tuned from the original F5TTS_Base, so it needs that architecture: rotary positions on the first
# attention head only and no text padding mask. F5-TTS 1.x defaults to the v1 layout, which loads the same weights
# without complaint and then speaks gibberish.
F5_ES_CONFIG = {"dim": 1024, "depth": 22, "heads": 16, "ff_mult": 2, "text_dim": 512, "conv_layers": 4,
                "text_mask_padding": False, "pe_attn_head": 1}
# Voice clean-up: MossFormer2 SE 48 kHz (ClearerVoice-Studio, Apache-2.0, about 220 MB). The repo holds a small
# "last_best_checkpoint" text file naming the weights file, which is read rather than guessed.
ENHANCE_REPO = "alibabasglab/MossFormer2_SE_48K"
ENHANCE_RATE = 48000
CLONE_ENGINES = {"es": "Acento de España (F5 castellano)", "multi": "Multilingüe (Chatterbox, tiende a latino)"}

PIPER_VOICES = {
    "davefx": {"label": "David (hombre, España)", "path": "es/es_ES/davefx/medium/es_ES-davefx-medium", "speaker": None},
    "sharvard_f": {"label": "Sharvard mujer (España)", "path": "es/es_ES/sharvard/medium/es_ES-sharvard-medium", "speaker": "F"},
    "sharvard_m": {"label": "Sharvard hombre (España)", "path": "es/es_ES/sharvard/medium/es_ES-sharvard-medium", "speaker": "M"},
}

MUSETALK_REPO = "TMElyralab/MuseTalk"
MUSETALK_UNET = "musetalkV15/unet.pth"
MUSETALK_CONFIG = "musetalkV15/musetalk.json"
VAE_REPO = "stabilityai/sd-vae-ft-mse"
WHISPER_REPO = "openai/whisper-tiny"
VAE_FILES = ["config.json", "diffusion_pytorch_model.safetensors"]
WHISPER_FILES = ["config.json", "preprocessor_config.json", "model.safetensors"]
# ComfyUI as the video engine: it manages an 8 GB card better than diffusers (it moves layers in and out by itself and
# falls back to tiled decoding). The code goes to runtime/comfyui and the models to its usual folders under models/comfyui.
COMFY_VERSION = "0.44.2"
COMFY_URL = f"https://github.com/comfyanonymous/ComfyUI/archive/refs/tags/v{COMFY_VERSION}.zip"
_WAN21_PACK = "Comfy-Org/Wan_2.1_ComfyUI_repackaged"
_WAN22_PACK = "Comfy-Org/Wan_2.2_ComfyUI_Repackaged"
COMFY_TEXT = ("text_encoders", _WAN21_PACK, "split_files/text_encoders/umt5_xxl_fp8_e4m3fn_scaled.safetensors")
COMFY_MODELS = {
    "wan21": {"unet": ("diffusion_models", _WAN21_PACK, "split_files/diffusion_models/wan2.1_t2v_1.3B_fp16.safetensors"),
              "vae": ("vae", _WAN21_PACK, "split_files/vae/wan_2.1_vae.safetensors"), "clip": COMFY_TEXT},
    "wan22": {"unet": ("diffusion_models", _WAN22_PACK, "split_files/diffusion_models/wan2.2_ti2v_5B_fp16.safetensors"),
              "vae": ("vae", _WAN22_PACK, "split_files/vae/wan2.2_vae.safetensors"), "clip": COMFY_TEXT},
}
COMFY_SHIFT = 8.0
# Wan 2.2 A14B: two 14B experts (one for the rough layout, one for the detail), compressed to GGUF Q4_K_M (9,65 GB each) so they
# take turns on an 8 GB card, plus the LightX2V LoRAs that make them finish in 4 steps instead of 40. Text and photo versions.
# Needs the ComfyUI-GGUF node, installed with ComfyUI. Uses Wan 2.1's VAE and the same text encoder as the 5B.
_GGUF_T2V = "QuantStack/Wan2.2-T2V-A14B-GGUF"
_GGUF_I2V = "QuantStack/Wan2.2-I2V-A14B-GGUF"
COMFY_MODELS["wan14"] = {
    "t2v_high": ("diffusion_models", _GGUF_T2V, ["HighNoise/Wan2.2-T2V-A14B-HighNoise-Q4_K_M.gguf",
                                                  "HighNoise/Wan2.2-T2V-A14B-HighNoise-Q4_K_S.gguf"]),
    "t2v_low": ("diffusion_models", _GGUF_T2V, ["LowNoise/Wan2.2-T2V-A14B-LowNoise-Q4_K_M.gguf",
                                                 "LowNoise/Wan2.2-T2V-A14B-LowNoise-Q4_K_S.gguf"]),
    "i2v_high": ("diffusion_models", _GGUF_I2V, ["HighNoise/Wan2.2-I2V-A14B-HighNoise-Q4_K_M.gguf"]),
    "i2v_low": ("diffusion_models", _GGUF_I2V, ["LowNoise/Wan2.2-I2V-A14B-LowNoise-Q4_K_M.gguf"]),
    "t2v_lora_high": ("loras", _WAN22_PACK, "split_files/loras/wan2.2_t2v_lightx2v_4steps_lora_v1.1_high_noise.safetensors"),
    "t2v_lora_low": ("loras", _WAN22_PACK, "split_files/loras/wan2.2_t2v_lightx2v_4steps_lora_v1.1_low_noise.safetensors"),
    "i2v_lora_high": ("loras", _WAN22_PACK, "split_files/loras/wan2.2_i2v_lightx2v_4steps_lora_v1_high_noise.safetensors"),
    "i2v_lora_low": ("loras", _WAN22_PACK, "split_files/loras/wan2.2_i2v_lightx2v_4steps_lora_v1_low_noise.safetensors"),
    "vae": ("vae", _WAN21_PACK, "split_files/vae/wan_2.1_vae.safetensors"),
    "clip": COMFY_TEXT,
}
# Wan 2.2 5B Turbo (Apache 2.0): the 5B distilled to 4 steps, without guidance. As GGUF Q8_0 (5,4 GB, near-identical to the full
# model) it fits whole in 8 GB, so nothing moves in and out of the card while it works: 720p in 4 steps, the fastest good option.
COMFY_MODELS["wan22t"] = {
    "unet": ("diffusion_models", "hum-ma/Wan2.2-TI2V-5B-Turbo-GGUF", "Wan2_2-TI2V-5B-Turbo-Q8_0.gguf"),
    "vae": COMFY_MODELS["wan22"]["vae"],
    "clip": COMFY_TEXT,
}
TURBO_SHIFT = 5.0
WAN14_FPS = 16
WAN14_SHIFT = 5.0
WAN14_SWITCH = 2  # of the 4 steps, the first 2 with the layout expert and the last 2 with the detail one
# ComfyUI-GGUF (city96), pinned: the node that loads GGUF models. Same commit as install_ia.ps1.
COMFY_GGUF_COMMIT = "6ea2651e7df66d7585f6ffee804b20e92fb38b8a"
# Smooth slow motion: RIFE 4.26, about 25 MB. FILM is the fallback, should that file ever move.
COMFY_INTERPOLATION = [("frame_interpolation", "Comfy-Org/frame_interpolation", "frame_interpolation/rife_v4.26.safetensors"),
                       ("frame_interpolation", "Comfy-Org/frame_interpolation", "frame_interpolation/film_net_fp16.safetensors")]
INTERP_CHUNK = 24  # source frames per ComfyUI run, so long clips never fill the RAM

# Transcription for subtitles: about 1.6 GB, runs in half precision in under 2 GB of VRAM.
TRANSCRIBE_REPO = "openai/whisper-large-v3-turbo"
TRANSCRIBE_FILES = ["config.json", "generation_config.json", "preprocessor_config.json", "model.safetensors",
                    "tokenizer.json", "tokenizer_config.json", "vocab.json", "merges.txt", "normalizer.json",
                    "added_tokens.json", "special_tokens_map.json"]
YUNET_FILE = "face_detection_yunet_2023mar.onnx"
LIP_FPS = 25


def frames_for(seconds: float, profile: str) -> int:
    """Nearest valid frame count (4k+1) that covers the time, within what the profile allows."""
    limit = PROFILES[profile]["max_frames"]
    wanted = int(seconds * WAN_FPS + 0.999) + 1
    k = max(2, (wanted - 1 + 3) // 4)
    return min(limit, 4 * k + 1)


def video_size(profile: str, aspect: str) -> tuple[int, int]:
    w, h = PROFILES[profile]["size"]
    return (h, w) if aspect == "9:16" else (w, h)


def engine(profile: str) -> str:
    return PROFILES[profile]["engine"]


def chained(profile: str) -> bool:
    """Engines that take a starting picture and make long shots in stretches, each from the last frame of the one before."""
    return engine(profile) in ("wan22", "wan22t", "wan14")


def fps_for(profile: str) -> int:
    return WAN22_FPS if engine(profile) in ("wan22", "wan22t") else WAN_FPS


def photo_size(width: int, height: int, profile: str) -> tuple[int, int]:
    """Same shape as the photo, about as many pixels as the profile allows, in multiples the model accepts."""
    if chained(profile):
        w, h = PROFILES[profile]["size"]
        area = w * h
    else:
        area = PHOTO_PROFILES[profile]["area"]
    scale = (area / (width * height)) ** 0.5
    return (max(WAN_PHOTO_STRIDE, int(width * scale / WAN_PHOTO_STRIDE) * WAN_PHOTO_STRIDE),
            max(WAN_PHOTO_STRIDE, int(height * scale / WAN_PHOTO_STRIDE) * WAN_PHOTO_STRIDE))


def photo_segments(seconds: float, profile: str) -> list[int]:
    """Frames of each stretch of a shot. Memory limits one stretch, so a long shot is several, each continuing from the last."""
    longest = (PROFILES if chained(profile) else PHOTO_PROFILES)[profile]["max_frames"]
    remaining = max(4, int(seconds * fps_for(profile) + 0.999))
    out = []
    while remaining > 0:
        # 4k+1 frames, the first of which repeats the end of the stretch before.
        frames = min(longest, (remaining + 3) // 4 * 4 + 1)
        out.append(frames)
        remaining -= frames - 1
    return out
