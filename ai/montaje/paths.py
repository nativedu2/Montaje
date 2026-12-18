"""Where things are. Unpacked, everything the application writes stays inside its own folder.

Installed from the Microsoft Store (MSIX) its folder is read-only, so settings, models and the AI environments go to
%LOCALAPPDATA%/Montaje instead. Windows keeps that inside the package and removes it when the app is uninstalled.
"""
from __future__ import annotations

import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def _packaged() -> bool:
    """True when running from an MSIX package. MONTAJE_PACKAGED=1 pretends so, for tests."""
    if os.environ.get("MONTAJE_PACKAGED") == "1":
        return True
    if sys.platform != "win32":
        return False
    import ctypes
    length = ctypes.c_uint32(0)
    # 15700 = APPMODEL_ERROR_NO_PACKAGE; anything else (usually "buffer too small") means there is one.
    return ctypes.windll.kernel32.GetCurrentPackageFullName(ctypes.byref(length), None) != 15700


PACKAGED = _packaged()
HOME = Path(os.environ.get("MONTAJE_HOME") or (Path(os.environ.get("LOCALAPPDATA", Path.home())) / "Montaje" if PACKAGED else ROOT))
DATA = HOME / "data"
MODELS = HOME / "models"
# The AI environments are written after installing, so they live with the data. The editor's own Python is in ROOT.
RUNTIME = HOME / "runtime"


def _dir(*parts: str) -> Path:
    d = DATA.joinpath(*parts)
    d.mkdir(parents=True, exist_ok=True)
    return d


def cache_dir() -> Path:
    return _dir("cache")


def autosave_dir() -> Path:
    return _dir("autosave")


def logs_dir() -> Path:
    return _dir("logs")


def temp_dir() -> Path:
    return _dir("tmp")


def ai_output_dir() -> Path:
    return _dir("ia")


def voices_dir() -> Path:
    return _dir("voces")


def settings_file() -> Path:
    DATA.mkdir(parents=True, exist_ok=True)
    return DATA / "settings.ini"


def env_python(name: str) -> Path:
    """Python of an AI environment under runtime/; it may not be installed yet."""
    base = RUNTIME / name
    return base / "Scripts" / "python.exe" if os.name == "nt" else base / "bin" / "python"
