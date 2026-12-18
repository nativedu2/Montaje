"""Entry point. With no subcommand it opens the editor; the rest work from the terminal."""
from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

from . import diagnostics


def _headless_qt():
    # Text rendering needs a Qt application, but exporting from a terminal needs no display.
    os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
    from PySide6.QtGui import QGuiApplication
    return QGuiApplication.instance() or QGuiApplication(sys.argv[:1])


def cmd_export(a) -> int:
    app = _headless_qt()
    from .core.model import Project
    from .export.exporter import ExportSettings, run_export
    from .interchange.edl import export_edl
    from .interchange.xmeml import export_xml
    project = Project.load(a.project)
    seq = next((s for s in project.sequences if s.name == a.sequence), None) if a.sequence else project.sequence
    if seq is None:
        print(f"No existe la secuencia «{a.sequence}»", file=sys.stderr)
        return 2
    suffix = Path(a.output).suffix.lower()
    if a.preset == "xml" or (not a.preset and suffix == ".xml"):
        for w in export_xml(project, seq, a.output):
            print("aviso:", w, file=sys.stderr)
        print(a.output)
        return 0
    if a.preset == "edl" or (not a.preset and suffix == ".edl"):
        for w in export_edl(project, seq, a.output):
            print("aviso:", w, file=sys.stderr)
        print(a.output)
        return 0
    s = ExportSettings(a.preset or "h264", a.output, a.start, a.end, a.width, a.height, a.crf,
                       int(a.bitrate * 1_000_000) if a.bitrate else None)

    def progress(p, msg):
        print(f"\r{p * 100:5.1f}%  {msg}   ", end="", file=sys.stderr, flush=True)

    out = run_export(project, seq, s, progress)
    print(file=sys.stderr)
    print(out)
    return 0


def cmd_presets(_a) -> int:
    from .export.exporter import available_presets
    for p in available_presets():
        print(f"{p.key:14} {p.label}")
    print(f"{'xml':14} XML de Final Cut Pro 7 para Premiere")
    print(f"{'edl':14} EDL CMX3600")
    return 0


def cmd_gui(a) -> int:
    diagnostics.install_crash_logging()
    diagnostics.breadcrumb("Cargando Qt")
    from PySide6.QtWidgets import QApplication
    diagnostics.install_qt_logging()
    from .core.model import Project
    from .ui import theme
    from .ui.main_window import MainWindow
    diagnostics.breadcrumb("Creando la aplicación")
    app = QApplication(sys.argv[:1])
    diagnostics.breadcrumb(f"Plataforma de Qt: {app.platformName()}")
    app.setApplicationName("Montaje")
    app.setOrganizationName("Montaje")
    app.setStyle("Fusion")
    app.setStyleSheet(theme.QSS)
    diagnostics.breadcrumb("Creando la ventana")
    win = MainWindow()
    win.show()
    diagnostics.breadcrumb("Ventana abierta")
    if a.project:
        path = str(Path(a.project).resolve())
        if path.lower().endswith(".mtj"):
            win.open_project(path)
        else:
            win.import_files([path])
    code = app.exec()
    diagnostics.breadcrumb(f"Cierre normal, código {code}")
    return code


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(prog="montaje", description="Editor de vídeo no lineal")
    sub = parser.add_subparsers(dest="cmd")
    gui = sub.add_parser("open", help="Abrir el editor (acción por defecto)")
    gui.add_argument("project", nargs="?")
    ex = sub.add_parser("export", help="Exportar sin abrir la interfaz")
    ex.add_argument("project")
    ex.add_argument("output")
    ex.add_argument("--preset", help="Consulta la lista con: montaje presets")
    ex.add_argument("--sequence")
    ex.add_argument("--start", type=int, help="Primer fotograma")
    ex.add_argument("--end", type=int, help="Fotograma final, sin incluirlo")
    ex.add_argument("--width", type=int)
    ex.add_argument("--height", type=int)
    ex.add_argument("--crf", type=int)
    ex.add_argument("--bitrate", type=float, help="Tasa de bits de vídeo en Mb/s")
    sub.add_parser("presets", help="Listar los formatos de exportación disponibles")
    sub.add_parser("doctor", help="Comprobar la instalación paso a paso")
    step = sub.add_parser("_step")
    step.add_argument("name")
    args_in = list(sys.argv[1:] if argv is None else argv)
    if not args_in or (args_in[0] not in ("open", "export", "presets", "doctor", "_step", "-h", "--help")):
        args_in.insert(0, "open")
    a = parser.parse_args(args_in)
    diagnostics.clean_environment()
    if a.cmd == "doctor":
        return diagnostics.run_doctor()
    if a.cmd == "_step":
        return diagnostics.run_step(a.name)
    return {"open": cmd_gui, "export": cmd_export, "presets": cmd_presets}[a.cmd](a)


if __name__ == "__main__":
    raise SystemExit(main())
