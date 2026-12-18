"""Run by the installer: says what the GPU offers and downloads the models with visible progress."""
from __future__ import annotations

import sys

from .tasks_download import doctor, run


def main() -> int:
    if "--download" in sys.argv:
        what = next((a.split("=", 1)[1].split(",") for a in sys.argv if a.startswith("--what=")), None)
        run({"what": what} if what else {}, lambda value, message="": print(f"{value * 100:5.1f}%  {message}", flush=True))
        return 0
    info = doctor({}, lambda *_: None)
    print(f"PyTorch {info['torch']}")
    if not info["cuda"]:
        print("WARNING: no NVIDIA GPU available to PyTorch. Video would take hours on the CPU.")
    else:
        print(f"GPU: {info['gpu']}, {info['vram_gb']} GB of VRAM")
        if info["vram_gb"] < 7.5:
            print("WARNING: under 8 GB. Use the Borrador profile.")
    print(f"Free disk: {info['free_disk_gb']} GB")
    if info["free_disk_gb"] < 30:
        print("WARNING: the models need about 25 GB.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
