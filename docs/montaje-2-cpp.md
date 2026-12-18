# Montaje 2.0 (C++)

Es una reescritura completa en C++17 con Qt 6 y FFmpeg. Va como un programa nativo de Windows (`Montaje.exe`) y se instala con `Montaje-2.0.0-instalador.exe` en `%LOCALAPPDATA%\Programs\Montaje 2`, aparte de la 1.x. Abre los mismos proyectos `.mtj`. Las claves que no conoce se conservan, así que un proyecto puede pasar de una versión a la otra.

- **Interfaz de estilo Premiere.** Paneles acoplables (Proyecto, Origen, Programa, Línea de tiempo, Herramientas, Controles de efectos, Efectos, Mezclador, medidores y Estudio IA) y espacios de trabajo (Montaje, Edición, Color, Efectos, Audio, IA). Usa los mismos atajos, pero el tema y los iconos son propios.
- **Motor.**
  - Reproducción guiada por el reloj de la tarjeta de sonido (WinMM).
  - Caché por tramos: una edición solo descarta los fotogramas de los tramos que toca. La barra verde sobre la regla marca lo que ya está en caché.
  - Exportación con FFmpeg en un hilo aparte. H.264 y H.265 salen por Media Foundation, que usa el codificador de la gráfica.
- **Efectos.**
  - Vídeo: 28 efectos y 4 generadores.
  - Transiciones: 39 de vídeo y 6 de audio.
  - Audio: 49 efectos, incluida la suite Montaje Studio.
  - Fotogramas clave en todos los parámetros.
- **Videoclips.**
  - Importa paquetes ZIP con `manifest.json`, una foto y un prompt por plano, y la canción.
  - El análisis de la canción saca el tempo, los golpes, los compases, la energía y el principio y el final reales de la música.
  - Divide la canción en intro, estrofas, estribillos y cierre, y asigna cada escena a su parte.
  - Corta a ritmo, mueve la cámara sobre las fotos según cada prompt, añade fundidos y destellos, y funde a negro al final.
  - También hay un videoclip automático con cualquier canción y escenas.
- **IA.** Reutiliza la IA de Montaje 1.x (`runtime\ia`, los modelos y ComfyUI) sin volver a descargarla. La comunicación pasa por `ai\montaje\ai\cli.py` y `worker.py`.
  - Las fotos se convierten en planos con Wan 2.2, y cada vídeo sustituye a su foto en el videoclip.
  - El sonido para los planos se hace con MMAudio (tarea `sound`, `instalar_sonido_ia.ps1`).
- **Manual:** `docs\Manual.html` (F1).
- **Aún no tiene:** estabilizador, paneles gráficos de Montaje Studio, VST3, subtítulos y transcripción, multicámara, 5.1, voces y labios dentro del editor, e intercambio XML/EDL/OTIO.
- **Estado de la verificación:**
  - El motor se ha probado en Linux con pruebas automáticas con paquetes de prueba, y la interfaz se ha revisado con capturas.
  - El `.exe` de Windows se compila de forma cruzada, pero todavía no se ha ejecutado en Windows.
  - MMAudio y la generación de planos desde la 2.0 no se han ejecutado con la GPU real.

