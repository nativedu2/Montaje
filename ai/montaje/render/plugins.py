"""VST3 audio plugins through Spotify's pedalboard (the JUCE host it bundles).

pedalboard is GPL-3, so Montaje doesn't ship it: the first time a plugin is chosen, Montaje offers to download it with
pip into runtime/plugins-lib (writable even in the Store package) and loads it from there.

A plugin's settings are kept as its own saved state (the bytes a DAW stores in a project), base64 text in the effect's
``state`` parameter, so a project reopens with every knob where it was, and the same state drives preview and export.
"""
from __future__ import annotations

import base64
import os
import subprocess
import sys
from pathlib import Path

from ..paths import DATA, RUNTIME

PEDALBOARD = "pedalboard==0.9.26"
pedalboard = None


def library_dir() -> Path:
    return RUNTIME / "plugins-lib"


def _load():
    global pedalboard
    if pedalboard is None:
        extra = str(library_dir())
        if Path(extra).is_dir() and extra not in sys.path:
            sys.path.insert(0, extra)  # only pedalboard is in there (--no-deps)
        try:
            import importlib
            importlib.invalidate_caches()
            pedalboard = importlib.import_module("pedalboard")
        except Exception:  # not installed, or its native part failed to load
            pedalboard = None
    return pedalboard


def available() -> bool:
    return _load() is not None


def install_command() -> list[str]:
    return [sys.executable, "-s", "-m", "pip", "install", "--disable-pip-version-check", "--no-warn-script-location",
            "--no-deps", "--upgrade", "--target", str(library_dir()), PEDALBOARD]


def install(wait=None) -> None:
    """Downloads pedalboard (numpy, its only dependency, is already in the editor). ``wait`` is called while pip runs,
    so a window can stay responsive. Raises RuntimeError with pip's last lines."""
    library_dir().mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, PIP_CACHE_DIR=str(DATA / "pip-cache"), PYTHONNOUSERSITE="1")
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    proc = subprocess.Popen(install_command(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env,
                            creationflags=flags)
    lines = []
    while True:
        line = proc.stdout.readline()
        if not line and proc.poll() is not None:
            break
        if line:
            lines.append(line.rstrip())
        if wait is not None:
            wait()
    if proc.returncode != 0 or not available():
        raise RuntimeError("No se pudo instalar el soporte de plugins:\n" + "\n".join(lines[-8:]))


def search_folders() -> list[Path]:
    """The standard VST3 folders for this system (Steinberg's list), the ones that exist."""
    if sys.platform == "win32":
        folders = [Path(os.environ.get("COMMONPROGRAMFILES", r"C:\Program Files\Common Files")) / "VST3",
                   Path(os.environ.get("LOCALAPPDATA", str(Path.home() / "AppData/Local"))) / "Programs/Common/VST3"]
    elif sys.platform == "darwin":
        folders = [Path("/Library/Audio/Plug-Ins/VST3"), Path.home() / "Library/Audio/Plug-Ins/VST3"]
    else:
        folders = [Path.home() / ".vst3", Path("/usr/lib/vst3"), Path("/usr/local/lib/vst3")]
    return [f for f in folders if f.is_dir()]


def scan(folders: list[Path] | None = None) -> list[Path]:
    """Every .vst3 bundle or file under the folders (a bundle is a folder named X.vst3; nothing inside it is listed
    again). Sorted by name."""
    found: list[Path] = []
    for root in folders if folders is not None else search_folders():
        for dirpath, dirnames, filenames in os.walk(root):
            for d in list(dirnames):
                if d.lower().endswith(".vst3"):
                    found.append(Path(dirpath) / d)
                    dirnames.remove(d)
            found.extend(Path(dirpath) / f for f in filenames if f.lower().endswith(".vst3"))
    return sorted(set(found), key=lambda p: p.stem.lower())


def names_in(path: str) -> list[str]:
    """The plugins inside one file; a "shell" file can hold several."""
    if _load() is None:
        return []
    try:
        return list(pedalboard.VST3Plugin.get_plugin_names_for_file(str(path)))
    except Exception:
        return []


def load(path: str, name: str = "", state: str = ""):
    """Loads an effect plugin and restores its saved state. Raises RuntimeError with a message for the user."""
    if _load() is None:
        raise RuntimeError("El soporte de plugins VST3 no está instalado: elige el plugin desde el efecto para instalarlo.")
    if not path or not Path(path).exists():
        raise RuntimeError(f"No encuentro el plugin: {path}")
    try:
        plugin = pedalboard.VST3Plugin(str(path), plugin_name=name or None)
    except Exception as e:
        raise RuntimeError(f"No se pudo abrir el plugin {Path(path).stem}: {e}") from e
    if getattr(plugin, "is_instrument", False) and not getattr(plugin, "is_effect", True):
        raise RuntimeError(f"{plugin.name} es un instrumento, no un efecto: aquí solo se pueden usar efectos.")
    if state:
        set_state(plugin, state)
    return plugin


def get_state(plugin) -> str:
    return base64.b64encode(bytes(plugin.raw_state)).decode("ascii")


def set_state(plugin, state: str):
    try:
        plugin.raw_state = base64.b64decode(state)
    except Exception:
        pass  # a state from another version of the plugin: keep its defaults rather than fail


def latency(plugin) -> int:
    """Samples the plugin holds back (lookahead limiters, linear-phase EQs…); 0 if it doesn't say."""
    try:
        return max(0, int(getattr(plugin, "reported_latency_samples", 0) or 0))
    except Exception:
        return 0


def process(plugin, x, sr: int):
    """Streams one block (samples × 2, float32) through the plugin. Returns samples × 2, possibly fewer than given:
    pedalboard withholds a plugin's latency at the start of a stream (see AudioEngine for the compensation)."""
    import numpy as np
    y = plugin.process(np.ascontiguousarray(x.T, dtype=np.float32), float(sr), buffer_size=max(1, len(x)), reset=False)
    y = np.asarray(y, dtype=np.float32)
    if y.ndim == 1:
        y = y[None, :]
    if y.shape[0] == 1:
        y = np.repeat(y, 2, axis=0)
    return np.ascontiguousarray(y[:2].T[:len(x)])
