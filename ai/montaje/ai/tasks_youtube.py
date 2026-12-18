"""Downloads only the audio track of one video, to use as a voice reference."""
from __future__ import annotations

import os
import sys
from pathlib import Path


def run(job, progress):
    from yt_dlp import YoutubeDL

    # deno comes with the environment; yt-dlp needs a JavaScript engine for YouTube.
    os.environ["PATH"] = str(Path(sys.executable).parent) + os.pathsep + os.environ.get("PATH", "")
    target = Path(job["out_dir"])
    target.mkdir(parents=True, exist_ok=True)

    def hook(status):
        if status.get("status") == "downloading":
            total = status.get("total_bytes") or status.get("total_bytes_estimate")
            if total:
                progress(min(0.99, status.get("downloaded_bytes", 0) / total), "Descargando audio")

    options = {
        "format": "bestaudio/best",
        "noplaylist": True,
        "outtmpl": str(target / "%(id)s.%(ext)s"),
        "progress_hooks": [hook],
        "quiet": True,
        "no_warnings": True,
        "noprogress": True,
        "cachedir": str(target / ".cache"),
    }
    with YoutubeDL(options) as ydl:
        info = ydl.extract_info(job["url"], download=True)
        path = ydl.prepare_filename(info)
    progress(1.0, "Audio descargado")
    return {"path": path, "title": info.get("title", ""), "uploader": info.get("uploader", ""),
            "url": info.get("webpage_url", job["url"]), "duration": info.get("duration")}
