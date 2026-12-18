# Formato de los paquetes de videoclip (.zip)

Un **paquete de videoclip** es un archivo ZIP que reúne lo necesario para que Montaje monte un videoclip por sí solo:

- la canción;
- una imagen por plano;
- la descripción de cada plano (el *prompt*) y la escena a la que pertenece.

Se importa con **Archivo → Importar paquete de videoclip** (`Ctrl+Mayús+I`) o arrastrando el ZIP al panel Proyecto.
Después, **Crear videoclip con IA** monta el vídeo al ritmo de la canción y convierte las fotos en planos animados.

El formato de este documento es la **versión 1** (`"schema_version": 1`).

---

## 1. Estructura del ZIP

```
MiCancion.zip
├── manifest.json          ← opcional, pero recomendado
├── LEEME.txt              ← opcional: notas para quien monta (Montaje las muestra al importar)
├── audio/
│   └── cancion.wav        ← la canción (una sola)
├── imagenes/
│   ├── 01A.png            ← una imagen por plano
│   ├── 01B.png
│   └── …
└── prompts/
    ├── 01A.txt            ← el prompt de cada plano, en texto UTF-8
    ├── 01B.txt
    └── …
```

**Carpetas.** Los nombres de las carpetas son libres. Con `manifest.json`, las rutas se leen del manifiesto. Sin él, Montaje busca en todas las subcarpetas.

**Carpeta raíz.** Si el ZIP contiene una única carpeta con todo dentro (por ejemplo, `MiCancion/manifest.json`), Montaje la detecta sola.

**Seguridad.** No se extrae ningún archivo con rutas absolutas ni con `..`.

### Formatos admitidos

| Elemento | Formatos |
| --- | --- |
| Canción | WAV, MP3, FLAC, M4A, AAC, OGG, OPUS (y cualquier audio que lea FFmpeg) |
| Imágenes | PNG, JPG/JPEG, WEBP, TIFF, BMP |
| Prompts | `.txt` en UTF-8 |
| Manifiesto | `manifest.json` en UTF-8 |

**Recomendaciones.**
- Canción: WAV a 44,1 o 48 kHz, sin recortar. Los silencios del principio y del final se detectan solos.
- Imágenes: todas del mismo tamaño y con la proporción del vídeo. Por ejemplo, 1672×941 o 1920×1080 para 16:9, y 1080×1920 para vertical.

---

## 2. `manifest.json`

### Ejemplo completo

```json
{
  "schema_version": 1,
  "project": "Mi canción",
  "aspect_ratio": "16:9",
  "style": "Actuación en directo, luz cálida, cámara de videoclip",
  "audio": {
    "file": "audio/cancion.wav",
    "duration_seconds": 118.9
  },
  "clip_durations_are_suggestions": true,
  "shots": [
    {
      "id": "01A",
      "scene": "intro",
      "image": "imagenes/01A.png",
      "prompt_file": "prompts/01A.txt",
      "duration_seconds": 6
    },
    {
      "id": "03A",
      "scene": "estribillo",
      "image": "imagenes/03A.png",
      "prompt": "Plano medio frontal con micrófono. El músico canta y levanta la mirada.",
      "duration_seconds": 6,
      "sings": true
    }
  ]
}
```

### Campos de la raíz

| Campo | Tipo | Obligatorio | Significado |
| --- | --- | --- | --- |
| `schema_version` | entero | recomendado | Versión del formato. Ahora `1`. |
| `project` | texto | no | Nombre del videoclip. Se usa para la carpeta del proyecto y para la secuencia. Si falta, se usa el nombre del ZIP. |
| `aspect_ratio` | texto | no | Proporción del vídeo: `"16:9"` (1920×1080, el valor por defecto), `"9:16"` (1080×1920, vertical), `"1:1"` (1080×1080) o `"4:5"` (1080×1350). |
| `style` | texto | no | Estilo común que se añade a todos los prompts al generar con IA. Si falta, Montaje propone uno de actuación musical: rasgueos, cambios de acorde, balanceo con el ritmo. |
| `audio.file` | texto | **sí** (con manifiesto) | Ruta de la canción, relativa a la raíz del paquete. |
| `audio.duration_seconds` | número | no | Solo informativo; Montaje mide la duración real. |
| `clip_durations_are_suggestions` | booleano | no | Solo informativo: las duraciones son orientativas. |
| `shots` | lista | **sí** | Los planos, **en orden**. El orden decide qué plano va antes dentro de cada escena. |

### Campos de cada plano (`shots[]`)

| Campo | Tipo | Obligatorio | Significado |
| --- | --- | --- | --- |
| `id` | texto | recomendado | Identificador único (`"01A"`). Si falta, se usa el nombre de la imagen. |
| `scene` | texto | recomendado | Escena a la que pertenece. Ver la [sección 3](#3-escenas-y-estructura-de-la-canción). |
| `image` | texto | **sí** | Ruta de la imagen, relativa a la raíz. Los planos cuya imagen no existe se descartan. |
| `prompt` | texto | uno de los dos | Descripción del plano: lo que se ve y cómo se mueve la cámara. |
| `prompt_file` | texto | uno de los dos | Ruta de un `.txt` con el prompt. Se usa si `prompt` falta o está vacío. |
| `duration_seconds` | número | no (5 por defecto) | Duración sugerida. Fija cuánto vídeo genera la IA (entre 2 y 12 s; más si el plano se usa más tiempo). En la intro y el cierre también fija lo que dura esa parte. |
| `sings` | booleano | no | `true` si el personaje canta en ese plano: la IA moverá la boca con la voz de la canción. Si falta, Montaje lo deduce del prompt (ver la [sección 5](#5-labios-planos-que-cantan)). También se acepta `lipsync`. |

Montaje ignora cualquier otro campo, así que puedes añadir los tuyos sin romper nada.

### Sin `manifest.json`

Si el ZIP no trae manifiesto:

- cada imagen es un plano, en orden alfabético por nombre;
- el prompt de una imagen es el `.txt` con el mismo nombre (`01A.png` → `01A.txt`), esté en la carpeta que esté;
- la canción es el primer archivo de audio que se encuentre;
- la escena se deduce del nombre del plano: `intro_1.png` será intro y `coro_2.png` será estribillo. Si el nombre no dice nada, las escenas se reparten por orden a lo largo de la canción.

---

## 3. Escenas y estructura de la canción

Montaje analiza la canción:

- su tempo y sus golpes;
- los compases;
- la energía;
- dónde empieza y acaba la música de verdad.

Con eso la divide en partes:

| Parte | Cómo se calcula |
| --- | --- |
| **Intro** | Desde el principio hasta la suma de `duration_seconds` de los planos de intro, ajustada al compás más cercano. Como máximo, el 25 % de la canción. |
| **Estrofas y estribillos** | El cuerpo se divide en frases de 8 compases (16 si la canción es muy rápida). Las frases con más energía son **estribillos** y las demás **estrofas**. La primera frase siempre es estrofa, y nunca hay tres frases seguidas del mismo tipo. |
| **Cierre** | Desde el final de la música, contando hacia atrás la suma de `duration_seconds` de los planos de cierre, ajustado al compás. |

El campo `scene` asigna cada plano a una parte. Se reconocen estas palabras, con mayúsculas o minúsculas:

| Parte | Palabras de `scene` |
| --- | --- |
| Intro | `intro`, `inicio`, `apertura`, `comienzo` |
| Estrofa | `estrofa`, `verso`, `verse` |
| Estribillo | `estribillo`, `coro`, `chorus`, `drop` |
| Puente (se trata como estrofa) | `puente`, `bridge` |
| Cierre | `cierre`, `final`, `outro`, `fin`, `despedida` |

### Cómo se reparten los planos

- **Intro y cierre** (A → B): cada plano es una toma larga y la parte se reparte a partes iguales, con los cortes en el compás más cercano.
- **Estrofas y estribillos** (A ↔ B): los planos se alternan, cortando a ritmo.
  - En las estrofas, una toma dura unos 3,6 s.
  - En los estribillos, unos 2,4 s.
  - En los momentos más fuertes las tomas son más cortas y en los más suaves más largas.
  - Siempre cortan en un golpe, y si hay un compás cerca, en el compás.
- Cada corte toma **un momento distinto** del plano de IA, para que no se repita siempre el principio.

### Transiciones

- Entrada desde negro.
- Fundido cruzado entre partes y en los cortes suaves.
- Destello al empezar cada estribillo (opcional).
- Fundido a negro cuando muere la última nota.

Los cambios de parte se marcan en la regla de la línea de tiempo: Intro, Estrofa, Estribillo y Cierre, con el BPM.

---

## 4. Movimiento de cámara sobre las fotos

Mientras no hay vídeo de IA, cada foto se anima con un movimiento de cámara deducido de su prompt:

| Si el prompt contiene… | Movimiento |
| --- | --- |
| «acerca», «acercamiento», «zoom», «empuja» | Acercamiento lento |
| «aleja», «alejamiento», «abre el plano», «retrocede» | Alejamiento lento |
| «derecha» | Barrido hacia la derecha |
| «izquierda» | Barrido hacia la izquierda |
| «arco» | Arco corto: barrido con un leve giro |
| «desde abajo», «contrapicado» | Subida suave |
| «lateral» | Deriva lateral suave |
| (nada de lo anterior) | Acercamiento muy leve |

Cuando llegan los vídeos de IA, sustituyen a las fotos y este movimiento se quita: la cámara la mueve la IA siguiendo el prompt.

---

## 5. Labios: planos que cantan

En los planos marcados como **Canta**, la boca se mueve con la voz de la canción.

1. **Separar la voz.** La voz se separa del resto de la canción con Demucs, una sola vez por canción.
2. **Mover la boca.** En cada corte, MuseTalk mueve la boca con el trozo de voz que suena debajo.
3. **Compases sin voz.** En los compases instrumentales la boca no se toca.

La voz separada **solo sirve de referencia**. El audio del videoclip es siempre la canción original de la pista A1, y no se genera ni se clona ninguna voz.

Un plano canta:
- si tiene `"sings": true` en el manifiesto;
- o, si no lo dice, cuando su prompt contiene alguna de estas palabras: «micrófono», «canta», «cantando», «voz», «labial», «labios», «boca», «letra» o «vocal».

En la ventana de la IA se puede marcar o desmarcar cada plano.

Para que funcione bien, la cara debe verse **de frente y grande**: primer plano o plano medio. Si en un corte no se encuentra una cara, ese corte se queda como estaba.

---

## 6. Cómo escribir buenos prompts

- **Una idea por plano.** Encuadre, movimiento de cámara y una o dos acciones pequeñas: «Plano medio. Acercamiento lento. Rasguea y levanta la mirada».
- **Qué debe conservarse.** Repite al final lo que no debe cambiar entre planos: cara, ropa, instrumento y escenario. La IA no recuerda los planos anteriores.
- **Movimientos naturales y pequeños.** Los movimientos grandes deforman manos e instrumentos.
- **Nada de texto en pantalla.** La IA no lo escribe bien.
- **Duración.** Entre 4 y 8 s. Las duraciones más largas se generan por tramos encadenados y los empalmes pueden notarse.

---

## 7. Errores al importar

| Mensaje | Causa |
| --- | --- |
| «El paquete no trae la canción (audio)» | `audio.file` no existe, o no hay ningún audio en el ZIP. |
| «El paquete no trae ninguna imagen» | Ninguna `image` existe, o no hay imágenes en el ZIP. |
| «manifest.json no es un JSON válido» | Falta una coma o unas comillas, o hay comentarios (JSON no los admite). Valídalo en un editor. |
| «No se pudo leer el ZIP» / «El ZIP está dañado» | El archivo no es un ZIP o está incompleto. |

Se puede validar el manifiesto con el esquema [`manifest.schema.json`](manifest.schema.json).

El paquete de ejemplo está en [`ejemplos/paquete-videoclip/`](../ejemplos/paquete-videoclip/).
