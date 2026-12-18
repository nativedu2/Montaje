# Paquete de ejemplo

Plantilla de paquete de videoclip para Montaje. Las ocho imágenes muestran a un cantautor folk inventado (guitarra acústica, escenario de teatro, luz cinematográfica). El paquete no incluye música: la canción la pones tú.

Para probarlo, copia tu canción en `audio/cancion.mp3`, comprime esta carpeta en un ZIP e impórtalo en Montaje.

Para hacer tu propio paquete a partir de esta plantilla:

1. Pon tu canción en `audio/` y su nombre en `manifest.json` (`audio.file`).
2. Pon una imagen por plano en `imagenes/` (`01A.png`, `01B.png`… con la proporción del vídeo).
3. Edita los prompts en `prompts/` y, si quieres, el `manifest.json` (escenas, duraciones, `sings`).
4. Comprime la carpeta en un ZIP e impórtalo en Montaje con **Archivo → Importar paquete de videoclip**.

El formato completo está en [docs/FORMATO_PAQUETE_VIDEOCLIP.md](../../docs/FORMATO_PAQUETE_VIDEOCLIP.md).
