"""Crash logging and a step-by-step self test that survives a native crash in any step.

Each self-test step runs in its own process, so the report names the step that killed Python
even when the failure happens inside a DLL and no Python traceback exists.
"""
from __future__ import annotations

import faulthandler
import os
import platform
import subprocess
import sys
import time
import traceback

from .paths import logs_dir, temp_dir

_handles = []
# Variables left behind by Conda, other Qt programs and so on: they make Qt load foreign plugins.
FOREIGN_QT_VARIABLES = ("QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QML2_IMPORT_PATH", "QML_IMPORT_PATH", "QT_API")


def clean_environment():
    for name in FOREIGN_QT_VARIABLES:
        os.environ.pop(name, None)


def breadcrumb(message: str):
    try:
        with open(logs_dir() / "montaje.log", "a", encoding="utf-8") as f:
            f.write(f"{time.strftime('%Y-%m-%d %H:%M:%S')}  {message}\n")
    except OSError:
        pass


def install_crash_logging():
    """Native crashes go to crash.log; Python errors and Qt messages go to montaje.log."""
    crash = open(logs_dir() / "crash.log", "a", encoding="utf-8")
    crash.write(f"\n--- {time.strftime('%Y-%m-%d %H:%M:%S')} ---\n")
    crash.flush()
    _handles.append(crash)
    faulthandler.enable(file=crash, all_threads=True)
    previous = sys.excepthook

    def hook(kind, value, tb):
        breadcrumb("Error de Python:\n" + "".join(traceback.format_exception(kind, value, tb)))
        previous(kind, value, tb)

    sys.excepthook = hook
    breadcrumb(f"Inicio: Python {sys.version.split()[0]}, {platform.platform()}, {sys.executable}")


def install_qt_logging():
    from PySide6.QtCore import qInstallMessageHandler

    def handler(mode, _context, message):
        if "propagateSizeHints" not in message:
            breadcrumb(f"Qt: {message}")

    qInstallMessageHandler(handler)


# ------------------------------------------------------------------ self-test steps
def _step_imports_numeric():
    import numpy  # noqa: F401
    import scipy.signal  # noqa: F401


def _step_opencv():
    import cv2  # noqa: F401


def _step_pyav():
    import av  # noqa: F401


def _step_qt_import():
    from PySide6 import QtCore, QtGui, QtWidgets  # noqa: F401


def _step_qt_with_media():
    """The real program's import order: Qt and the media libraries share one process."""
    from PySide6 import QtWidgets  # noqa: F401
    import numpy, scipy.signal, cv2, av  # noqa: F401,E401


def _app():
    from PySide6.QtWidgets import QApplication
    return QApplication.instance() or QApplication(sys.argv[:1])


def _step_qt_application():
    app = _app()
    print(f"plataforma={app.platformName()}")


def _spin(app, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        app.processEvents()
        time.sleep(0.005)


def _step_main_window():
    app = _app()
    from .ui import theme
    from .ui.main_window import MainWindow
    app.setStyle("Fusion")
    app.setStyleSheet(theme.QSS)
    win = MainWindow()
    win.show()
    _spin(app, 1.5)
    win.doc.dirty = False
    win.close()


def _step_export_and_preview():
    app = _app()
    from .core import edit
    from .core.model import Project, Sequence
    from .export.exporter import ExportSettings, run_export
    from .render.compositor import Renderer
    from .render.media import probe
    project = Project()
    seq = project.add_sequence(Sequence(width=640, height=360))
    edit.add_generator(seq, "bars", 0, 12, 0)
    edit.add_generator(seq, "text", 0, 12, 1, text="Prueba")
    out = run_export(project, seq, ExportSettings("h264_fast", str(temp_dir() / "autotest.mp4")))
    media = probe(out)
    project.media.append(media)
    edit.place_media(project, seq, media, 20, v_index=0, a_index=0, src_in=0, src_out=10)
    renderer = Renderer(project, 0.5)
    image = renderer.render(seq, 22)
    print(f"archivo={os.path.getsize(out)} bytes, fotograma={image.shape}")
    renderer.pool.close()  # Windows refuses to delete a file that is still open.
    os.remove(out)


def _step_sound():
    import numpy as np
    import sounddevice as sd
    device = sd.query_devices(kind="output")
    print(f"salida={device['name']}")
    with sd.OutputStream(samplerate=48000, channels=2, dtype="float32", blocksize=2048,
                         callback=lambda out, *_: out.fill(0)):
        time.sleep(0.2)
    _ = np


STEPS = [
    ("numeric", "NumPy y SciPy", _step_imports_numeric),
    ("opencv", "OpenCV", _step_opencv),
    ("pyav", "Códecs (PyAV)", _step_pyav),
    ("qt_import", "Qt: carga de bibliotecas", _step_qt_import),
    ("qt_media", "Qt junto con las bibliotecas de medios", _step_qt_with_media),
    ("qt_app", "Qt: crear la aplicación", _step_qt_application),
    ("window", "Abrir la ventana principal", _step_main_window),
    ("export", "Exportar y volver a leer un vídeo", _step_export_and_preview),
    ("sound", "Abrir la salida de sonido", _step_sound),
]


def run_step(key: str) -> int:
    clean_environment()
    faulthandler.enable(all_threads=True)
    next(fn for k, _, fn in STEPS if k == key)()
    return 0


def run_doctor() -> int:
    """Runs every step, prints the result and saves it to data/logs/diagnostico.txt."""
    path = logs_dir() / "diagnostico.txt"
    failed = 0
    with open(path, "w", encoding="utf-8") as report:
        def say(text=""):
            print(text, flush=True)
            report.write(text + "\n")
            report.flush()

        say(f"Fecha: {time.strftime('%Y-%m-%d %H:%M:%S')}")
        say(f"Python: {sys.version}")
        say(f"Ejecutable: {sys.executable}")
        say(f"Sistema: {platform.platform()}")
        say(f"Carpeta: {os.getcwd()}")
        for name, value in sorted(os.environ.items()):
            if name.upper().startswith(("QT", "PYTHON", "CONDA")) or name.upper() == "PATH":
                say(f"{name}={value}")
        say()
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        env["PYTHONPATH"] = str(__import__("montaje.paths", fromlist=["ROOT"]).ROOT)
        for key, label, _fn in STEPS:
            started = time.monotonic()
            try:
                r = subprocess.run([sys.executable, "-s", "-m", "montaje", "_step", key], capture_output=True,
                                   text=True, encoding="utf-8", errors="replace", timeout=120, env=env)
                code, output = r.returncode, (r.stdout + r.stderr).strip()
            except subprocess.TimeoutExpired as e:
                code, output = "sin respuesta tras 120 s", str(e.stdout or "")
            status = "bien" if code == 0 else f"FALLO (código {code})"
            failed += code != 0
            say(f"[{status}] {label} ({time.monotonic() - started:.1f} s)")
            if output:
                lines = output.splitlines()
                if code == 0:
                    lines = [l for l in lines if "=" in l][:3]
                for line in lines[-60:]:
                    say("    " + line)
        say()
        say("Todo correcto." if not failed else f"Han fallado {failed} comprobaciones.")
        say(f"Informe guardado en {path}")
    return 1 if failed else 0
