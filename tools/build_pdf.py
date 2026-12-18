"""Builds docs/Montaje_Manual.pdf from docs/MANUAL.md and docs/FORMATO_PAQUETE_VIDEOCLIP.md (weasyprint + markdown)."""
import datetime
import re
from pathlib import Path

import markdown
from weasyprint import HTML

DOCS = Path(__file__).resolve().parent.parent / "docs"


def md(path, prefix):
    text = (DOCS / path).read_text(encoding="utf-8")
    # Python-Markdown wants a blank line before a list that follows a paragraph (GitHub does not).
    lines, out = text.split("\n"), []
    for i, line in enumerate(lines):
        is_item = re.match(r"\s*([-*]|\d+\.)\s", line)
        prev = out[-1] if out else ""
        if is_item and prev.strip() and not re.match(r"\s*([-*]|\d+\.)\s", prev) and not prev.startswith("    "):
            out.append("")
        m = re.match(r"( +)(([-*]|\d+\.)\s.*)", line)
        if m:  # nested lists: GitHub takes 2 spaces, Python-Markdown wants 4 per level
            line = " " * (len(m.group(1)) * 2) + m.group(2)
        elif line.startswith("  ") and out and out[-1].strip() == "" and not line.startswith("    "):
            pass
        out.append(line)
    text = "\n".join(out)
    html = markdown.markdown(text, extensions=["tables", "fenced_code", "toc", "sane_lists"])
    # Unique ids per chapter so the internal links work in one document.
    html = re.sub(r'id="([^"]+)"', lambda m: f'id="{prefix}-{m.group(1)}"', html)
    html = re.sub(r'href="#([^"]+)"', lambda m: f'href="#{prefix}-{m.group(1)}"', html)
    return html


manual = md("MANUAL.md", "m")
formato = md("FORMATO_PAQUETE_VIDEOCLIP.md", "f")
heads = re.findall(r'<h2 id="([^"]+)">(.*?)</h2>', manual)
toc = "".join(f'<li><a href="#{i}">{re.sub("<[^>]+>", "", t)}</a></li>' for i, t in heads)
toc += '<li><a href="#formato">13. Formato de los paquetes de videoclip (.zip)</a></li>'
formato = formato.replace("<h1", '<h1 id="formato" class="chapter"', 1)
manual = re.sub(r"<h1[^>]*>.*?</h1>", "", manual, count=1)
css = """
@page { size: A4; margin: 18mm 16mm 20mm 16mm;
  @bottom-center { content: "Montaje 2.0 · " counter(page); font-size: 8pt; color: #888; } }
@page :first { @bottom-center { content: none; } }
body { font-family: "DejaVu Sans", "Segoe UI", sans-serif; font-size: 9.6pt; line-height: 1.5; color: #1d1d22; }
.cover { page-break-after: always; height: 240mm; display: flex; flex-direction: column; justify-content: center; }
.cover h1 { font-size: 40pt; color: #1f6fd1; margin: 0; }
.cover p { font-size: 13pt; color: #555; }
h1 { color: #1f6fd1; font-size: 22pt; border-bottom: 2px solid #1f6fd1; padding-bottom: 4px; }
h1.chapter { page-break-before: always; }
h2 { color: #1f6fd1; font-size: 15pt; margin-top: 22px; page-break-after: avoid; }
h3, h4 { color: #333; page-break-after: avoid; }
h2 { page-break-before: auto; }
table { border-collapse: collapse; width: 100%; margin: 8px 0; font-size: 8.6pt; page-break-inside: auto; }
th { background: #eef3fb; text-align: left; }
th, td { border: 1px solid #d5dbe5; padding: 4px 6px; vertical-align: top; }
tr { page-break-inside: avoid; }
code { background: #f1f3f6; padding: 0 3px; border-radius: 3px; font-family: "DejaVu Sans Mono", monospace; font-size: 8.4pt; }
pre { background: #f6f8fa; border: 1px solid #e1e4e8; padding: 8px; font-size: 7.8pt; white-space: pre-wrap; page-break-inside: avoid; }
pre code { background: none; }
img { max-width: 100%; border: 1px solid #ccc; border-radius: 4px; margin: 8px 0; }
.toc { page-break-after: always; } .toc li { margin: 4px 0; } .toc a { color: #1d1d22; text-decoration: none; }
a { color: #1f6fd1; }
"""
date = datetime.date.today().strftime("%d/%m/%Y")
html = f"""<html><head><meta charset="utf-8"><style>{css}</style></head><body>
<div class="cover"><h1>Montaje 2.0</h1><p>Manual de uso y formato de los paquetes de videoclip</p>
<p style="font-size:10pt">Editor de vídeo no lineal en C++ con estudio de IA local · {date}</p></div>
<div class="toc"><h1>Contenido</h1><ul style="list-style:none;padding-left:0">{toc}</ul></div>
<h1 class="chapter" style="page-break-before:avoid">Manual de uso</h1>
{manual}
{formato}
</body></html>"""
out = DOCS / "Montaje_Manual.pdf"
HTML(string=html, base_url=str(DOCS)).write_pdf(out)
print(out)
