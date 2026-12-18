# Manual de Montaje 2.0

Montaje es un editor de vídeo no lineal para Windows y Linux escrito en C++, con un estudio de inteligencia artificial que funciona en tu propio equipo. La interfaz sigue la organización de los editores profesionales: paneles, herramientas y atajos de teclado.

Además, Montaje puede crear **videoclips automáticos**. Le das una canción y unas fotos con su descripción, y él analiza el ritmo, monta los planos a compás y los anima con IA. Mientras tanto, la canción sigue siendo el único audio del vídeo.

![Ventana principal de Montaje](img/principal.png)

## 1. Instalación

### Windows

- **Con instalador.** Descomprime `Montaje-2.0.0-instalador.zip` y ejecuta `Montaje-2.0.0-instalador.exe`.
  - Se instala para tu usuario en `%LOCALAPPDATA%\Programs\Montaje 2`, sin pedir permisos de administrador.
  - Crea accesos directos en el Escritorio y en el menú Inicio.
- **Portable.** Descomprime `Montaje-2.0.0-portable-exe.zip` en cualquier carpeta y abre `Montaje.exe`.
  - Deja todas las DLL junto al programa.

Montaje 2 se instala aparte de Montaje 1.x (la versión en Python), así que puedes usar los dos a la vez. Comparten los proyectos `.mtj` y la IA.

### La IA (opcional)

La IA necesita una tarjeta NVIDIA con 8 GB de VRAM o más, 16 GB de RAM (32 GB para la calidad Máxima) y espacio en disco para los modelos, que ocupan decenas de GB.

- **Instalación.** Ejecuta `instalar_todas_las_IAs.bat`. Está en la carpeta de Montaje 2 y también en `Montaje-instalar-todas-las-IAs.zip`. Instala:
  - PyTorch con CUDA;
  - ComfyUI y los modelos de vídeo Wan 2.2;
  - MuseTalk, para mover los labios;
  - Demucs, para separar la voz de la canción como referencia;
  - MMAudio, para el sonido con IA.

  No instala voces sintéticas ni clonación de voz.
- **Si ya tienes Montaje 1.x con la IA**, Montaje 2 la encuentra sola y no vuelve a descargar nada. Si no la encuentra, indícale la carpeta en **IA → Ubicación de la IA**.
- **Si la instalación se corta**, vuelve a ejecutarla: sigue donde se quedó.
- **Si solo falta el sonido con IA o el separador de voz**, ejecuta `instalar_sonido_ia.bat`.

### Linux

Compila el código fuente (ver [Compilar](#11-compilar-desde-el-código-fuente)). La IA usa el mismo instalador en PowerShell (`pwsh`) o la instalación de Montaje 1.x.

## 2. La interfaz

La ventana se compone de paneles acoplables. Arriba están los **espacios de trabajo**, que recolocan los paneles para cada tarea:

| Espacio | Para qué |
| --- | --- |
| Montaje | Más sitio para la línea de tiempo. |
| Edición | Distribución general (la de por defecto). |
| Color | Controles de efectos y monitor de programa grandes. |
| Efectos | Panel Efectos y Controles de efectos a mano. |
| Audio | Mezclador de pistas y efectos de audio. |
| IA | Panel Estudio IA. |

Cualquier panel se puede arrastrar por su pestaña, cerrar y volver a abrir desde **Ventana**. La disposición se guarda al salir.

| Panel | Qué hace |
| --- | --- |
| **Proyecto** | Tus medios (vídeo, audio, imágenes), carpetas y secuencias. Con doble clic se abre un medio en el monitor de origen o una secuencia en la línea de tiempo. Pasando el ratón por encima de una foto se ve su prompt. Con clic derecho en la cabecera eliges las columnas. |
| **Origen** | Muestra un medio antes de usarlo. Marca entrada `I` y salida `O`, y luego inserta con `,` o sobrescribe con `.`. |
| **Programa** | El resultado de la secuencia. La resolución de reproducción (Completa, 1/2, 1/4) aligera la reproducción sin afectar a la exportación. |
| **Línea de tiempo** | Pistas de vídeo arriba (V1, V2…) y de audio abajo (A1, A2…). La regla muestra marcadores, entrada y salida, y una barra verde con lo que ya está en caché. |
| **Herramientas** | La barra vertical junto a la línea de tiempo. |
| **Controles de efectos** | Todos los parámetros del clip seleccionado, con fotogramas clave. |
| **Efectos** | Efectos y transiciones de vídeo y de audio, con buscador. |
| **Mezclador** | Faders, panorámica, silencio y solo por pista, y el bus principal. |
| **Audio** | Medidor estéreo del bus principal. |
| **Estudio IA** | Paquetes de videoclip, videoclip automático, planos y sonido con IA. |

### Cabecera de cada pista

- **V1/A1 (destino):** la pista donde caen las ediciones desde el origen.
- **Candado:** bloquea la pista.
- **Ojo** (vídeo) o **M** (audio): oculta o silencia la pista.
- **S:** escucha solo esa pista.

Con doble clic en el nombre puedes renombrar la pista. Con clic derecho, añadirla o eliminarla.

## 3. Proyectos y medios

- **Nuevo proyecto:** `Ctrl+Alt+N`.
- **Abrir proyecto:** `Ctrl+O`. Los proyectos `.mtj` de Montaje 1.x se abren tal cual, y lo que esta versión no entiende se conserva al guardar.
- **Guardar:** `Ctrl+S`; **Guardar como:** `Ctrl+Mayús+S`. Cada 3 minutos se hace además una copia automática.
- **Importar:** `Ctrl+I`, o arrastra archivos o carpetas al panel Proyecto. Montaje admite:
  - vídeo: MP4, MOV, MKV, AVI, WebM…
  - audio: WAV, MP3, FLAC, M4A, OGG…
  - imágenes: PNG, JPG, WEBP, TIFF…
- **Carpetas:** botón de carpeta en el panel Proyecto. Arrastra medios a una carpeta para moverlos.
- **Medios sin conexión:** si mueves un archivo de sitio, sale en rojo y en la imagen pone «MEDIO SIN CONEXIÓN». Para arreglarlo: clic derecho → **Volver a vincular el medio**.
- **Nueva secuencia:** `Ctrl+N`. Hay ajustes preestablecidos para 1080p, 4K, 720p, vertical 1080×1920, cuadrado y 4:5.

## 4. Editar en la línea de tiempo

### Colocar clips

- Arrastra medios a una pista para **sobrescribir**. Con `Ctrl` pulsado se **insertan** y desplazan lo que hay detrás.
- Desde el monitor de origen: `,` inserta y `.` sobrescribe, en la entrada de la secuencia o en el cabezal.
- Al soltar un medio sobre el monitor de programa, se sobrescribe en el cabezal.

### Herramientas

| Tecla | Herramienta | Uso |
| --- | --- | --- |
| `V` | Selección | Seleccionar, mover y recortar bordes. Con `Alt`+arrastrar duplicas; con `Ctrl`+arrastrar insertas. |
| `A` | Selección de pista | Selecciona todo lo que hay desde el clic hacia delante. Con `Mayús`, en todas las pistas. |
| `B` | Rizo | Recorta un borde y desplaza lo que viene detrás, sin dejar huecos. |
| `N` | Desplazamiento | Mueve el corte entre dos clips: uno se alarga y el otro se acorta. |
| `R` | Ajuste de velocidad | Al recortar, el clip se acelera o se ralentiza para encajar. |
| `C` | Cuchilla | Corta en el punto del clic. Con `Mayús`, en todas las pistas. |
| `Y` | Desplazar | Cambia qué parte del medio se ve sin mover el clip. |
| `U` | Deslizar | Mueve el clip entre sus vecinos, que se ajustan. |
| `P` | Pluma | Añade fotogramas clave de volumen sobre la línea de un clip de audio. |
| `H` | Mano | Desplaza la vista. |
| `Z` | Zoom | Clic para acercar, `Alt`+clic para alejar. |
| `T` | Texto | Clic en la línea de tiempo para crear un título. |

### Más ediciones

- **Imán (`S`):** al mover o recortar, los clips se pegan a cortes, marcadores y cabezal. Con `Alt` pulsado se desactiva al momento.
- **Selección vinculada:** el vídeo y su audio se mueven juntos. Con `Alt` actúas sobre una sola parte. Se activa y desactiva con el botón de la cadena, encima de la línea de tiempo.
- **Añadir edición (`Ctrl+K`):** corta en el cabezal los clips seleccionados o las pistas de destino. Con `Ctrl+Mayús+K`, en todas las pistas.
- **Recorte de rizo hasta el cabezal:** `Q` (inicio) y `W` (final).
- **Borrar:** `Supr`. **Borrado de rizo:** `Mayús+Supr`. Para cerrar un hueco: clic derecho en el hueco → Borrado de rizo.
- **Levantar `;` y extraer `'`:** quitan lo que haya entre la entrada y la salida de la secuencia (`I` / `O`). Extraer además cierra el hueco.
- **Copiar, cortar y pegar:** `Ctrl+C`, `Ctrl+X`, `Ctrl+V` (pega en el cabezal) y `Ctrl+Mayús+V` (pega insertando). **Pegar atributos** (`Ctrl+Alt+V`) copia los efectos y el movimiento de un clip a otros.
- **Menú contextual de un clip:**
  - Velocidad/Duración (`Ctrl+R`), velocidad inversa y rampas de velocidad;
  - Activar/desactivar (`Mayús+E`);
  - Vincular/desvincular (`Ctrl+L`);
  - Agrupar en secuencia anidada;
  - Ajustar al tamaño del fotograma;
  - Transición predeterminada (`Ctrl+D`);
  - Etiqueta de color;
  - Mostrar en el proyecto.
- **Deshacer y rehacer:** `Ctrl+Z` y `Ctrl+Mayús+Z`, hasta 200 pasos. Una operación de arrastre cuenta como un solo paso.

### Navegar y reproducir

| Tecla | Acción |
| --- | --- |
| `Espacio` | Reproducir o detener |
| `J` `K` `L` | Atrás, pausa, adelante. Cada pulsación más va más rápido (×2, ×4, ×8). |
| `←` `→` | Fotograma a fotograma (con `Mayús`, de 5 en 5) |
| `↑` `↓` | Punto de edición anterior o siguiente |
| `Inicio` `Fin` | Principio o final de la secuencia |
| `I` `O` `X` | Marcar entrada, salida, o el clip bajo el cabezal |
| `M` | Marcador (`Mayús+M` siguiente, `Ctrl+Mayús+M` anterior) |
| `=` `-` `\` | Acercar, alejar, ajustar la secuencia a la ventana |
| `Alt`+rueda | Zoom en la línea de tiempo |

Se puede escribir un código de tiempo en el panel de la línea de tiempo y pulsar Intro para ir a él. También vale `+25` o `-10` para moverte esos fotogramas.

**Renderizar de entrada a salida (`Intro`):** prepara en la caché los fotogramas entre la entrada y la salida, y la barra verde muestra lo que ya está listo. Así se reproducen en tiempo real los tramos con muchos efectos. Una edición solo invalida los tramos que toca.

## 5. Efectos, títulos y fotogramas clave

![Controles de efectos](img/controles.png)

- **Aplicar un efecto:** arrástralo del panel Efectos a un clip, o selecciona el clip y haz doble clic en el efecto. Los efectos de vídeo van a clips de vídeo y los de audio a clips de audio.
- **Valores numéricos:** los números azules se cambian arrastrando a izquierda o derecha (`Mayús` más rápido, `Ctrl` más fino) o haciendo clic para escribir. Muchos tienen también un deslizador.
- **Animar:** el **cronómetro** activa la animación del parámetro. Desde ese momento, cada cambio crea un fotograma clave en el cabezal. Las flechas saltan entre fotogramas clave y el rombo añade o quita uno.
- **Efectos fijos:** cada clip de vídeo tiene **Movimiento** (posición, escala, ancho, rotación, anclaje) y **Opacidad** con 14 modos de fusión. Cada clip de audio tiene **Volumen** y **Panorámica**.
- **Gestionar efectos:** activar/desactivar con la casilla, restablecer con la flecha, cambiar el orden con ▲ y quitar con la papelera.

### Efectos de vídeo (28)

- Lumetri, con LUT `.cube`, curvas, balance y viñeta.
- Brillo/contraste, tono/saturación, niveles, blanco y negro, tinte, invertir, posterizar y umbral.
- Desenfoque gaussiano y direccional, enfocar.
- Recortar, voltear y anclar esquinas.
- Onda, mosaico, resplandor, detectar bordes y ruido.
- Viñeta y sombra paralela.
- Incrustación de croma y de luma.
- Máscara y ocultar zona.

**Generadores:** título, mate de color, degradado y barras.

### Transiciones

- **Vídeo (39):** disoluciones, barridos, iris, empujes, deslizamientos, cubo, giro, página, zoom cruzado, píxeles, destello, glitch…
- **Audio (6):** ganancia constante, potencia constante, exponencial, curva S, logarítmica y caída a silencio.

Para aplicar una transición, arrástrala al principio o al final de un clip, o usa `Ctrl+D` (vídeo) y `Ctrl+Mayús+D` (audio). Al hacer clic en ella, en Controles de efectos puedes cambiar el tipo, la duración, la alineación y la dirección.

### Títulos

Se crean con la herramienta `T` o con `Ctrl+T`. En Controles de efectos se ajustan:

- texto, fuente, tamaño y color;
- contorno, sombra y caja;
- posición en el encuadre y márgenes;
- animaciones de entrada: aparecer, máquina de escribir y rodillo de créditos.

## 6. Audio

![Mezclador de pistas de audio](img/audio.png)

- **Volumen de un clip:** la **línea blanca** sobre la forma de onda es el volumen. Arrástrala para subir o bajar. Con `Ctrl`+clic (o la pluma `P`) añades un fotograma clave, y arrastrando el punto lo mueves.
- **Mezclador:** faders, panorámica, silencio y solo por pista, más el bus **Principal**, con medidores con retención de pico.
- **Efectos de audio (49):**
  - ecualizadores de 3 y 10 bandas, estanterías, filtros paso alto, bajo, banda y muesca;
  - compresor, limitador, puerta, nivelador y de-esser;
  - reducción de ruido espectral, quitar zumbido y DC;
  - eco, ping-pong y reverberación;
  - coro, flanger, phaser, trémolo, vibrato y autopan;
  - distorsión, bitcrusher, excitador y cambio de tono;
  - anchura estéreo y utilidades de canal;
  - y la suite **Montaje Studio**: Prisma (EQ de 6 bandas), Forja (compresor), Brisa (reverberación), Ámbar (saturación), Muro (limitador), Eco (delay estéreo), Ondas (chorus), Clara (cadena de voz), Puerta, Horizonte (imagen estéreo) y Pulso (transitorios).
- La reducción de ruido añade unos 21 ms de retardo.

## 7. Videoclips

### 7.1 Con un paquete (ZIP)

El formato completo de los paquetes está en el capítulo **Formato de los paquetes de videoclip**, al final de este manual.

1. **Archivo → Importar paquete de videoclip** (`Ctrl+Mayús+I`), o arrastra el ZIP al panel Proyecto. Montaje lo descomprime en la carpeta `Paquetes` (junto al proyecto, o en `Documentos\Montaje\Paquetes` si aún no lo has guardado). Crea las carpetas *Audio* e *Imágenes* y guarda el prompt, la escena y la duración con cada foto.
2. Elige qué hacer:
   - **Crear videoclip con IA** (recomendado). Hace todo seguido:
     1. monta enseguida el videoclip con las fotos moviéndose a ritmo;
     2. genera con IA un plano de vídeo por foto;
     3. vuelve a montarlo con esos planos;
     4. sincroniza los labios en los planos que cantan.
   - **Solo montar con las fotos.** Monta el videoclip con las fotos y una cámara virtual que sigue cada prompt.
3. Después, con clic derecho en la carpeta del paquete, puedes volver a hacer cualquier paso:
   - **Montar el videoclip de este paquete**;
   - **Crear el videoclip con IA (todos los planos)**;
   - **Sincronizar labios con la canción**.

#### Cómo se monta

- **Análisis de la canción:** tempo, golpes, compases, energía y dónde empieza y acaba de verdad la música.
- **Partes:** intro, estrofas, estribillos y cierre.
  - La intro y el cierre duran lo que suman los planos de esas escenas.
  - Las estrofas y los estribillos se reparten por frases de 8 compases según su energía.
- **Reparto de planos:**
  - En la intro y el cierre, una toma larga por plano y en orden (A → B).
  - En estrofas y estribillos, los planos se alternan (A ↔ B) cortando a golpe de compás: unos 3,6 s por toma en las estrofas y unos 2,4 s en los estribillos.
- **Acabado:**
  - entrada desde negro;
  - fundidos entre partes;
  - destello al empezar cada estribillo (opcional);
  - fundido a negro cuando muere la última nota;
  - marcadores con las partes y el BPM.

#### La IA en el videoclip

![Panel Estudio IA](img/ia.png)

En la ventana **Generar planos con IA**:

- **Calidad:**
  - Rápida y buena (Wan 2.2 5B Turbo, 1280×704) es la recomendada.
  - Máxima (Wan 2.2 14B, 832×480).
  - Normal y Alta, más lentas.
- **Estilo:** se añade a todos los prompts. Para un paquete propone una actuación en directo: rasgueos y pulsaciones al ritmo, cambios de acorde, respiración y balanceo con la música.
- **Tabla:** puedes cambiar el prompt, los segundos y la semilla de cada plano. La casilla **Canta** marca los planos cuya boca se moverá con la voz de la canción.
- **Poner los vídeos en el videoclip:** vuelve a montarlo con los planos de IA. Cada corte toma un momento distinto del plano.
- **Mover la boca al ritmo de la voz de la canción:** separa la voz con Demucs, solo como referencia, y mueve la boca con MuseTalk en cada corte donde suena la voz.

**El audio no cambia nunca.** La IA solo crea imagen: el sonido del videoclip es la canción de la pista A1, y no se generan ni se clonan voces.

**Tiempos orientativos** en una tarjeta de 8 GB con la calidad Rápida y buena: unos minutos por plano. La primera vez se descargan los modelos.

**Límites:**
- La IA no toca los acordes reales de la canción: mueve las manos al ritmo de forma creíble.
- Los labios necesitan una cara de frente y grande.

### 7.2 Con cualquier canción

**IA → Videoclip automático** (`Ctrl+Alt+M`): elige una canción y marca las escenas, que pueden ser vídeos o fotos. Opciones:

- ritmo de los cortes (cada 2 golpes, cada compás, cada 2 o cada 4 compases);
- seguir la energía;
- orden (lista o aleatorio);
- fundidos;
- pulso de zoom en cada compás;
- destellos en las partes fuertes.

## 8. Estudio IA: otras funciones

- **Animar fotos con IA:** selecciona fotos en el panel Proyecto → clic derecho → **Animar con IA (con su prompt)**.
- **Sonido con IA (MMAudio):** clic derecho en un clip de vídeo → **Generar sonido con IA para este plano**.
  - Crea ambiente y efectos que siguen la imagen y los coloca en una pista de audio libre bajo el clip.
  - No genera palabras ni se usa en los videoclips.
- **Instalar o reparar la IA**, **Instalar el sonido y la voz con IA** y **Ubicación de la IA:** en el menú **IA** y en el panel Estudio IA.

Cada tarea de IA se ejecuta en un proceso aparte. Al terminar se libera toda la memoria de vídeo, y un fallo de un modelo no cierra el editor. El registro está en `data\logs\ia.log`, en la carpeta de la IA.

## 9. Exportar

Para exportar: **Archivo → Exportar → Medios** (`Ctrl+M`) o el botón **Exportar**, arriba a la derecha.

| Formato | Uso |
| --- | --- |
| **MP4 para móvil y WhatsApp (H.264, 720p)** | Móviles, WhatsApp, Telegram e Instagram. H.264 Main, como máximo 1280 px (los vídeos verticales salen a 720×1280), AAC 128 kb/s y el índice al principio del archivo. |
| H.264 MP4 (alta calidad, borrador rápido, web 1080p) | Uso general y YouTube. |
| H.265/HEVC MP4 | La mitad de peso; puede no abrirse en equipos antiguos. |
| MPEG-4, MPEG-2 | Compatibilidad con equipos antiguos. |
| ProRes 422, HQ y 4444; DNxHR HQ y SQ | Para seguir editando o entregar a posproducción. |
| WAV, AAC, FLAC, AC-3 | Solo audio. |
| Secuencia PNG o JPEG; fotograma PNG | Imágenes (`Ctrl+Mayús+E` exporta el fotograma actual). |

En la ventana de exportación también eliges:
- el intervalo: secuencia entera, o de la entrada a la salida;
- el tamaño;
- la calidad (CRF);
- si exportar vídeo, audio o ambos.

La exportación va en segundo plano y se puede cancelar.

En Windows, el H.264 lo codifica OpenH264, que va incluido con Montaje. El H.265 usa Media Foundation, es decir, el codificador de tu tarjeta gráfica.

## 10. Atajos de teclado

| Tecla | Acción | Tecla | Acción |
| --- | --- | --- | --- |
| `Ctrl+N` | Nueva secuencia | `Ctrl+O` | Abrir |
| `Ctrl+S` | Guardar | `Ctrl+I` | Importar |
| `Ctrl+Mayús+I` | Importar paquete de videoclip | `Ctrl+M` | Exportar |
| `Ctrl+Z` | Deshacer | `Ctrl+Mayús+Z` | Rehacer |
| `Espacio` | Reproducir | `J` `K` `L` | Lanzadera |
| `I` `O` | Entrada y salida | `M` | Marcador |
| `,` `.` | Insertar y sobrescribir | `;` `'` | Levantar y extraer |
| `Ctrl+K` | Añadir edición | `Q` `W` | Recorte de rizo |
| `Supr` | Borrar | `Mayús+Supr` | Borrado de rizo |
| `Ctrl+D` | Transición de vídeo | `Ctrl+R` | Velocidad/Duración |
| `V A B N R C Y U P H Z T` | Herramientas | `S` | Imán |
| `= - \` | Zoom de la línea de tiempo | `Intro` | Renderizar de entrada a salida |
| `Ctrl+Alt+M` | Videoclip automático | `F1` | Manual |

## 11. Compilar desde el código fuente

Para compilar hace falta:
- CMake 3.16 o posterior;
- un compilador con C++17;
- Qt 6 (Core, Gui, Widgets y GuiPrivate);
- las bibliotecas de desarrollo de FFmpeg (libavformat, libavcodec, libswscale, libswresample, libavutil);
- y, en Linux, ALSA (opcional).

**Linux:**

```bash
sudo apt install cmake ninja-build qt6-base-dev qt6-base-private-dev libavformat-dev libavcodec-dev \
     libswscale-dev libswresample-dev libavutil-dev libasound2-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
./build/Montaje
```

**Windows (compilación cruzada con MinGW-w64):** Qt 6 y FFmpeg compilados para MinGW (FFmpeg con `--enable-mediafoundation --enable-libopenh264`):

```bash
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=mingw.cmake -DCMAKE_PREFIX_PATH=<qt-mingw> \
      -DQT_HOST_PATH=/usr -DFF_ROOT=<ffmpeg-mingw>
ninja -C build-win
```

**Pruebas:** `build/mjtest` comprueba:
- el modelo y el guardado de proyectos;
- las ediciones;
- el render;
- todos los efectos y transiciones;
- el audio;
- el videoclip automático;
- la exportación.

`build/mjpackage <paquete.zip> <carpeta> [export]` monta un paquete de videoclip y, si se le pide, lo exporta.

## 12. Diferencias con Montaje 1.x

Montaje 2.0 es una reescritura completa en C++. Arranca en un segundo, reproduce con el reloj de la tarjeta de sonido y una caché por tramos, y solo necesita Python para la IA.

Todavía no incluye:
- el estabilizador (sus ajustes se conservan en el proyecto);
- los paneles gráficos de Montaje Studio (esos efectos se ajustan en Controles de efectos);
- los plugins VST3;
- los subtítulos y la transcripción;
- la multicámara;
- el sonido 5.1;
- el intercambio XML/EDL/OTIO con otros editores.

Para todo eso se puede seguir usando Montaje 1.x en paralelo.
