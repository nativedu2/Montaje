# Montaje

**Montaje** es un editor de vídeo no lineal para Windows y Linux escrito en C++ (Qt 6 + FFmpeg). Tiene un estudio de inteligencia artificial que funciona en tu propio equipo y crea **videoclips automáticos** a partir de una canción y unas fotos con su descripción.

![Montaje](docs/img/principal.png)

## Qué hace

- **Edición profesional.** Paneles acoplables (Proyecto, Origen, Programa, Línea de tiempo, Herramientas, Controles de efectos, Efectos, Mezclador) y espacios de trabajo. Herramientas de selección, rizo, desplazamiento, velocidad, cuchilla, desplazar, deslizar, pluma, mano, zoom y texto, con los atajos habituales (J/K/L, I/O, `,` `.` `;` `'`, Ctrl+K…).
- **Motor.** Reproducción guiada por el reloj de la tarjeta de sonido y caché por tramos: una edición solo descarta lo que toca. Deshacer de 200 pasos.
- **Efectos.**
  - Vídeo: 28 efectos y 4 generadores (títulos, mates, degradados, barras).
  - Transiciones: 39 de vídeo y 6 de audio.
  - Audio: 49 efectos, incluida la suite *Montaje Studio*.
  - Fotogramas clave en todos los parámetros.
- **Videoclips automáticos.**
  - Importa un **paquete ZIP**: canción, fotos y prompts.
  - Analiza la canción: tempo, compases, energía, intro, estrofas, estribillos y cierre.
  - Monta los planos a ritmo.
  - Con **IA** (Wan 2.2 en ComfyUI) convierte cada foto en un plano de vídeo.
  - **Sincroniza los labios con la voz de la canción** (Demucs + MuseTalk). La canción solo se usa como referencia; el audio del videoclip es siempre la canción original.
- **Exportación.**
  - MP4 para móvil y WhatsApp, H.264, H.265, ProRes y DNxHR.
  - Solo audio: WAV, AAC, FLAC y AC-3.
  - Secuencias de imágenes.

## Descargas

En la carpeta [`descargas/`](descargas/) (pulsa en el archivo y luego en **Download raw file**):

- **[Montaje-2.0.0-instalador.zip](descargas/Montaje-2.0.0-instalador.zip):** instalador para Windows.
- **[Montaje-2.0.0-portable-exe.zip](descargas/Montaje-2.0.0-portable-exe.zip):** versión portable.
- **[Montaje-instalar-todas-las-IAs.zip](descargas/Montaje-instalar-todas-las-IAs.zip):** instalador de las IAs.

## Documentación

- 📘 **[Manual completo en PDF](docs/Montaje_Manual.pdf)**: instalación, interfaz, edición, efectos, audio, videoclips, IA, exportación, atajos y compilación.
- [Manual (Markdown)](docs/MANUAL.md)
- 🎬 **[Formato de los paquetes de videoclip (.zip)](docs/FORMATO_PAQUETE_VIDEOCLIP.md)**: estructura del ZIP, `manifest.json` campo a campo, escenas, movimientos de cámara, planos que cantan, prompts y errores.
- [Esquema JSON del manifiesto](docs/manifest.schema.json)
- [Paquete de ejemplo](ejemplos/paquete-videoclip/)

## Compilar

```bash
# Linux (Debian/Ubuntu/Kali)
sudo apt install cmake ninja-build qt6-base-dev qt6-base-private-dev libavformat-dev libavcodec-dev \
     libswscale-dev libswresample-dev libavutil-dev libasound2-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
./build/Montaje
```

La compilación para Windows (cruzada con MinGW-w64) está en el [manual, sección 11](docs/MANUAL.md#11-compilar-desde-el-código-fuente).

## Estructura

| Carpeta | Contenido |
| --- | --- |
| `src/core` | Modelo del proyecto (`.mtj`, compatible con Montaje 1.x), catálogo de efectos y operaciones de edición |
| `src/media` | Lectura de vídeo, audio e imágenes con FFmpeg |
| `src/render` | Compositor, efectos de vídeo, motor de audio y efectos de audio |
| `src/engine` | Videoclip automático, paquetes de videoclip y salida de audio |
| `src/export` | Exportación con FFmpeg |
| `src/ui` | Interfaz Qt: ventana, paneles, línea de tiempo, monitores y diálogos |
| `ai/` | Puente con la IA en Python (ComfyUI/Wan, MuseTalk, Demucs, MMAudio) e instaladores |
| `tests/` | Pruebas sin interfaz |
| `docs/` | Documentación |

## Licencias de terceros

- **Qt 6:** LGPL v3.
- **FFmpeg:** LGPL v2.1+, compilado sin componentes GPL.
- **OpenH264:** BSD.

Los modelos de IA se descargan en tu equipo, cada uno con su licencia. Ver [LICENCIAS.txt](LICENCIAS.txt).
