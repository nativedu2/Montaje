"""Declarative catalogue of effects, generators and transitions.

The UI builds its controls from this file, the renderer looks up the processing
function by ``type`` and the project file stores only values, so adding an effect
means adding one entry here and one function in ``render/``.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

BLEND_MODES = [
    "Normal", "Disolver", "Oscurecer", "Multiplicar", "Subexponer color", "Aclarar",
    "Trama", "Sobreexponer color", "Añadir", "Superponer", "Luz suave", "Luz fuerte",
    "Diferencia", "Exclusión",
]
BLEND_KEYS = [
    "normal", "dissolve", "darken", "multiply", "burn", "lighten",
    "screen", "dodge", "add", "overlay", "softlight", "hardlight",
    "difference", "exclusion",
]


@dataclass
class ParamDef:
    name: str
    label: str
    kind: str = "float"  # float|int|bool|choice|color|text|file|font|curve|plugin|blob (blob: stored, never shown)
    default: Any = 0.0
    min: float = -1e6
    max: float = 1e6
    step: float = 1.0
    choices: list = field(default_factory=list)
    keyframable: bool = True
    unit: str = ""
    group: str = ""

    def __post_init__(self):
        if self.kind not in ("float", "int"):
            self.keyframable = False


@dataclass
class EffectDef:
    type: str
    name: str
    category: str
    kind: str  # video|audio|generator
    params: list
    fixed: bool = False

    def param(self, name):
        for p in self.params:
            if p.name == name:
                return p
        raise KeyError(name)


P = ParamDef

_defs = [
    # ---- fixed (intrinsic) effects --------------------------------------------------
    EffectDef("motion", "Movimiento", "Fijos", "video", [
        P("pos_x", "Posición X", default=0.0, step=1, unit="px"),
        P("pos_y", "Posición Y", default=0.0, step=1, unit="px"),
        P("scale", "Escala", default=100.0, min=0, max=2000, step=1, unit="%"),
        P("scale_w", "Ancho de escala", default=100.0, min=0, max=2000, step=1, unit="%"),
        P("rotation", "Rotación", default=0.0, step=1, unit="°"),
        P("anchor_x", "Punto de anclaje X", default=0.0, step=1, unit="px"),
        P("anchor_y", "Punto de anclaje Y", default=0.0, step=1, unit="px"),
    ], fixed=True),
    EffectDef("opacity", "Opacidad", "Fijos", "video", [
        P("opacity", "Opacidad", default=100.0, min=0, max=100, step=1, unit="%"),
        P("blend", "Modo de fusión", "choice", "normal", choices=list(zip(BLEND_KEYS, BLEND_MODES))),
    ], fixed=True),
    EffectDef("volume", "Volumen", "Fijos", "audio", [
        P("level", "Nivel", default=0.0, min=-96, max=15, step=0.5, unit="dB"),
    ], fixed=True),
    EffectDef("pan", "Panorama", "Fijos", "audio", [
        P("pan", "Panorama", default=0.0, min=-100, max=100, step=1),
    ], fixed=True),

    # ---- colour -------------------------------------------------------------------
    EffectDef("lumetri", "Color Pro", "Corrección de color", "video", [
        P("exposure", "Exposición", default=0.0, min=-5, max=5, step=0.05, group="Básica"),
        P("contrast", "Contraste", default=0.0, min=-100, max=100, group="Básica"),
        P("highlights", "Iluminaciones", default=0.0, min=-100, max=100, group="Básica"),
        P("shadows", "Sombras", default=0.0, min=-100, max=100, group="Básica"),
        P("whites", "Blancos", default=0.0, min=-100, max=100, group="Básica"),
        P("blacks", "Negros", default=0.0, min=-100, max=100, group="Básica"),
        P("temperature", "Temperatura", default=0.0, min=-100, max=100, group="Básica"),
        P("tint", "Matiz", default=0.0, min=-100, max=100, group="Básica"),
        P("saturation", "Saturación", default=100.0, min=0, max=200, group="Básica"),
        P("vibrance", "Intensidad", default=0.0, min=-100, max=100, group="Creativa"),
        P("faded", "Película desvaída", default=0.0, min=0, max=100, group="Creativa"),
        P("sharpen", "Enfocar", default=0.0, min=0, max=100, group="Creativa"),
        P("lut", "LUT (.cube)", "file", "", group="Creativa"),
        P("lut_mix", "Intensidad de LUT", default=100.0, min=0, max=100, group="Creativa"),
        P("lift_r", "Sombras R", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("lift_g", "Sombras G", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("lift_b", "Sombras B", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("gamma_r", "Medios R", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("gamma_g", "Medios G", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("gamma_b", "Medios B", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("gain_r", "Altas R", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("gain_g", "Altas G", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("gain_b", "Altas B", default=0.0, min=-1, max=1, step=0.01, group="Ruedas"),
        P("curve_m", "Curva maestra", "curve", "[[0,0],[1,1]]", group="Curvas"),
        P("curve_r", "Curva roja", "curve", "[[0,0],[1,1]]", group="Curvas"),
        P("curve_g", "Curva verde", "curve", "[[0,0],[1,1]]", group="Curvas"),
        P("curve_b", "Curva azul", "curve", "[[0,0],[1,1]]", group="Curvas"),
        P("vig_amount", "Viñeta: cantidad", default=0.0, min=-100, max=100, group="Viñeta"),
        P("vig_mid", "Viñeta: punto medio", default=50.0, min=0, max=100, group="Viñeta"),
        P("vig_feather", "Viñeta: desvanecer", default=50.0, min=0, max=100, group="Viñeta"),
    ]),
    EffectDef("brightness_contrast", "Brillo y contraste", "Ajuste", "video", [
        P("brightness", "Brillo", default=0.0, min=-100, max=100),
        P("contrast", "Contraste", default=0.0, min=-100, max=100),
    ]),
    EffectDef("hue_sat", "Tono y saturación", "Ajuste", "video", [
        P("hue", "Tono", default=0.0, min=-180, max=180, unit="°"),
        P("saturation", "Saturación", default=100.0, min=0, max=300, unit="%"),
        P("lightness", "Luminosidad", default=0.0, min=-100, max=100),
    ]),
    EffectDef("levels", "Niveles", "Ajuste", "video", [
        P("black", "Entrada negro", default=0.0, min=0, max=255),
        P("white", "Entrada blanco", default=255.0, min=0, max=255),
        P("gamma", "Gamma", default=1.0, min=0.1, max=5, step=0.01),
    ]),
    EffectDef("black_white", "Blanco y negro", "Ajuste", "video", [
        P("amount", "Cantidad", default=100.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("tint", "Tintar", "Ajuste", "video", [
        P("black", "Asignar negro a", "color", "#000000"),
        P("white", "Asignar blanco a", "color", "#ffffff"),
        P("amount", "Cantidad", default=100.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("invert", "Invertir", "Ajuste", "video", [
        P("amount", "Mezcla", default=100.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("posterize", "Posterizar", "Estilizar", "video", [
        P("levels", "Niveles", "int", 6, min=2, max=64),
    ]),
    EffectDef("threshold", "Umbral", "Estilizar", "video", [
        P("level", "Nivel", default=128.0, min=0, max=255),
    ]),

    # ---- blur / sharpen -----------------------------------------------------------
    EffectDef("gaussian_blur", "Desenfoque gaussiano", "Desenfocar y enfocar", "video", [
        P("radius", "Desenfoque", default=20.0, min=0, max=500, unit="px"),
    ]),
    EffectDef("directional_blur", "Desenfoque direccional", "Desenfocar y enfocar", "video", [
        P("angle", "Dirección", default=0.0, min=-360, max=360, unit="°"),
        P("length", "Longitud", default=20.0, min=0, max=300, unit="px"),
    ]),
    EffectDef("sharpen", "Enfocar", "Desenfocar y enfocar", "video", [
        P("amount", "Cantidad", default=50.0, min=0, max=300),
    ]),

    # ---- distort / stylise --------------------------------------------------------
    EffectDef("crop", "Recortar", "Transformar", "video", [
        P("left", "Izquierda", default=0.0, min=0, max=100, unit="%"),
        P("top", "Superior", default=0.0, min=0, max=100, unit="%"),
        P("right", "Derecha", default=0.0, min=0, max=100, unit="%"),
        P("bottom", "Inferior", default=0.0, min=0, max=100, unit="%"),
        P("feather", "Desvanecer", default=0.0, min=0, max=200, unit="px"),
    ]),
    # ---- masks: a region given in % of the picture, which "Seguir máscara" can keyframe to follow something
    EffectDef("mask", "Máscara", "Máscaras", "video", [
        P("shape", "Forma", "choice", "ellipse", choices=[("ellipse", "Elipse"), ("rect", "Rectángulo")]),
        P("cx", "Centro X", default=50.0, min=-50, max=150, step=0.5, unit="%"),
        P("cy", "Centro Y", default=50.0, min=-50, max=150, step=0.5, unit="%"),
        P("w", "Ancho", default=30.0, min=0, max=200, step=0.5, unit="%"),
        P("h", "Alto", default=40.0, min=0, max=200, step=0.5, unit="%"),
        P("rotation", "Rotación", default=0.0, min=-360, max=360, step=1, unit="°"),
        P("feather", "Calado", default=4.0, min=0, max=50, step=0.5, unit="%"),
        P("invert", "Invertir", "bool", False),
        P("opacity", "Opacidad de la máscara", default=100.0, min=0, max=100, step=1, unit="%"),
    ]),
    EffectDef("hide_area", "Ocultar zona", "Máscaras", "video", [
        P("shape", "Forma", "choice", "ellipse", choices=[("ellipse", "Elipse"), ("rect", "Rectángulo")]),
        P("cx", "Centro X", default=50.0, min=-50, max=150, step=0.5, unit="%"),
        P("cy", "Centro Y", default=50.0, min=-50, max=150, step=0.5, unit="%"),
        P("w", "Ancho", default=30.0, min=0, max=200, step=0.5, unit="%"),
        P("h", "Alto", default=40.0, min=0, max=200, step=0.5, unit="%"),
        P("rotation", "Rotación", default=0.0, min=-360, max=360, step=1, unit="°"),
        P("feather", "Calado", default=4.0, min=0, max=50, step=0.5, unit="%"),
        P("mode", "Cómo", "choice", "blur", choices=[("blur", "Desenfocar"), ("pixelate", "Pixelar"), ("black", "Tapar en negro")]),
        P("amount", "Intensidad", default=30.0, min=1, max=200, step=1),
    ]),
    EffectDef("stabilize", "Estabilizador", "Distorsionar", "video", [
        P("smooth", "Suavizado", default=30.0, min=1, max=150, step=1, unit="fot."),
        P("zoom", "Recorte (zoom)", default=110.0, min=100, max=150, step=1, unit="%"),
    ]),
    EffectDef("flip_h", "Voltear horizontal", "Transformar", "video", []),
    EffectDef("flip_v", "Voltear vertical", "Transformar", "video", []),
    EffectDef("corner_pin", "Anclar esquinas", "Distorsionar", "video", [
        P("tl_x", "Sup. izq. X", default=0.0, unit="%"), P("tl_y", "Sup. izq. Y", default=0.0, unit="%"),
        P("tr_x", "Sup. der. X", default=100.0, unit="%"), P("tr_y", "Sup. der. Y", default=0.0, unit="%"),
        P("bl_x", "Inf. izq. X", default=0.0, unit="%"), P("bl_y", "Inf. izq. Y", default=100.0, unit="%"),
        P("br_x", "Inf. der. X", default=100.0, unit="%"), P("br_y", "Inf. der. Y", default=100.0, unit="%"),
    ]),
    EffectDef("wave", "Deformar por onda", "Distorsionar", "video", [
        P("amplitude", "Altura", default=10.0, min=0, max=300, unit="px"),
        P("wavelength", "Anchura", default=120.0, min=2, max=2000, unit="px"),
        P("speed", "Velocidad", default=1.0, min=-20, max=20, step=0.1),
    ]),
    EffectDef("mosaic", "Mosaico", "Estilizar", "video", [
        P("size", "Tamaño de bloque", default=20.0, min=1, max=400, unit="px"),
    ]),
    EffectDef("glow", "Resplandor", "Estilizar", "video", [
        P("threshold", "Umbral", default=70.0, min=0, max=100, unit="%"),
        P("radius", "Radio", default=30.0, min=0, max=300, unit="px"),
        P("intensity", "Intensidad", default=100.0, min=0, max=400, unit="%"),
    ]),
    EffectDef("find_edges", "Buscar bordes", "Estilizar", "video", [
        P("mix", "Mezcla", default=100.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("noise", "Ruido", "Estilizar", "video", [
        P("amount", "Cantidad", default=10.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("vignette", "Viñeta", "Estilizar", "video", [
        P("amount", "Cantidad", default=50.0, min=-100, max=100),
        P("mid", "Punto medio", default=50.0, min=0, max=100),
        P("feather", "Desvanecer", default=50.0, min=0, max=100),
    ]),
    EffectDef("drop_shadow", "Sombra paralela", "Perspectiva", "video", [
        P("color", "Color", "color", "#000000"),
        P("opacity", "Opacidad", default=60.0, min=0, max=100, unit="%"),
        P("angle", "Dirección", default=135.0, min=-360, max=360, unit="°"),
        P("distance", "Distancia", default=15.0, min=0, max=500, unit="px"),
        P("softness", "Suavizado", default=15.0, min=0, max=200, unit="px"),
    ]),

    # ---- keying -------------------------------------------------------------------
    EffectDef("chroma_key", "Clave de color", "Incrustación", "video", [
        P("key", "Color clave", "color", "#00ff00"),
        P("tolerance", "Tolerancia", default=25.0, min=0, max=100, unit="%"),
        P("softness", "Suavizado", default=10.0, min=0, max=100, unit="%"),
        P("spill", "Eliminar derrame", default=50.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("luma_key", "Clave de luminancia", "Incrustación", "video", [
        P("threshold", "Umbral", default=20.0, min=0, max=100, unit="%"),
        P("softness", "Suavizado", default=10.0, min=0, max=100, unit="%"),
        P("invert", "Invertir", "bool", False),
    ]),

    # ---- generators ---------------------------------------------------------------
    EffectDef("text", "Texto", "Generadores", "generator", [
        P("text", "Texto", "text", "Tu título"),
        P("font", "Fuente", "font", "Sans Serif"),
        P("size", "Tamaño", default=96.0, min=4, max=800),
        P("bold", "Negrita", "bool", True),
        P("italic", "Cursiva", "bool", False),
        P("align", "Alineación", "choice", "center",
          choices=[("left", "Izquierda"), ("center", "Centro"), ("right", "Derecha")]),
        P("tracking", "Espaciado", default=0.0, min=-50, max=200),
        P("color", "Relleno", "color", "#ffffff"),
        P("stroke_color", "Trazo", "color", "#000000"),
        P("stroke", "Grosor de trazo", default=0.0, min=0, max=60),
        P("shadow", "Sombra", "bool", False),
        P("shadow_color", "Color de sombra", "color", "#000000"),
        P("shadow_offset", "Distancia de sombra", default=6.0, min=0, max=100),
        P("box", "Fondo", "bool", False),
        P("box_color", "Color de fondo", "color", "#000000"),
        P("box_opacity", "Opacidad de fondo", default=60.0, min=0, max=100, unit="%"),
        P("box_padding", "Margen de fondo", default=20.0, min=0, max=200),
        P("place", "Colocación", "choice", "center", choices=[
            ("center", "Centro"), ("bottom_left", "Abajo a la izquierda"), ("bottom", "Abajo, centrado"),
            ("bottom_right", "Abajo a la derecha"), ("top_left", "Arriba a la izquierda"), ("top", "Arriba, centrado"),
            ("roll", "Rodillo (créditos)")]),
        P("margin", "Margen de seguridad", default=6.0, min=0, max=30, step=0.5, unit="%"),
        P("reveal", "Letras visibles", default=100.0, min=0, max=100, step=1, unit="%"),
        P("roll", "Avance del rodillo", default=0.0, min=0, max=100, step=0.5, unit="%"),
    ]),
    EffectDef("color_matte", "Mate de color", "Generadores", "generator", [
        P("color", "Color", "color", "#1b6ec2"),
    ]),
    EffectDef("gradient", "Degradado", "Generadores", "generator", [
        P("start", "Color inicial", "color", "#101040"),
        P("end", "Color final", "color", "#e06040"),
        P("angle", "Ángulo", default=90.0, min=-360, max=360, unit="°"),
    ]),
    EffectDef("bars", "Barras de color", "Generadores", "generator", []),

    # ---- audio --------------------------------------------------------------------
    EffectDef("gain", "Ganancia", "Amplitud", "audio", [
        P("gain", "Ganancia", default=0.0, min=-60, max=30, step=0.5, unit="dB"),
    ]),
    EffectDef("eq3", "Ecualizador de 3 bandas", "Filtro y EQ", "audio", [
        P("low_gain", "Graves", default=0.0, min=-24, max=24, step=0.5, unit="dB"),
        P("low_freq", "Frec. graves", default=120.0, min=20, max=800, unit="Hz"),
        P("mid_gain", "Medios", default=0.0, min=-24, max=24, step=0.5, unit="dB"),
        P("mid_freq", "Frec. medios", default=1000.0, min=200, max=8000, unit="Hz"),
        P("mid_q", "Q de medios", default=1.0, min=0.1, max=10, step=0.1),
        P("high_gain", "Agudos", default=0.0, min=-24, max=24, step=0.5, unit="dB"),
        P("high_freq", "Frec. agudos", default=8000.0, min=1000, max=18000, unit="Hz"),
    ]),
    EffectDef("highpass", "Paso alto", "Filtro y EQ", "audio", [
        P("freq", "Corte", default=100.0, min=20, max=8000, unit="Hz"),
    ]),
    EffectDef("lowpass", "Paso bajo", "Filtro y EQ", "audio", [
        P("freq", "Corte", default=8000.0, min=100, max=20000, unit="Hz"),
    ]),
    EffectDef("compressor", "Compresor", "Dinámica", "audio", [
        P("threshold", "Umbral", default=-18.0, min=-60, max=0, step=0.5, unit="dB"),
        P("ratio", "Proporción", default=3.0, min=1, max=20, step=0.1),
        P("attack", "Ataque", default=10.0, min=0.1, max=200, unit="ms"),
        P("release", "Liberación", default=120.0, min=5, max=2000, unit="ms"),
        P("makeup", "Compensación", default=0.0, min=0, max=30, step=0.5, unit="dB"),
    ]),
    EffectDef("limiter", "Limitador", "Dinámica", "audio", [
        P("ceiling", "Techo", default=-1.0, min=-30, max=0, step=0.1, unit="dB"),
        P("release", "Liberación", default=80.0, min=5, max=1000, unit="ms"),
    ]),
    EffectDef("delay", "Retardo", "Retardo y eco", "audio", [
        P("time", "Tiempo", default=300.0, min=1, max=2000, unit="ms"),
        P("feedback", "Realimentación", default=35.0, min=0, max=95, unit="%"),
        P("mix", "Mezcla", default=30.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("reverb", "Reverberación", "Reverberación", "audio", [
        P("room", "Tamaño de sala", default=60.0, min=0, max=100, unit="%"),
        P("damp", "Amortiguación", default=50.0, min=0, max=100, unit="%"),
        P("mix", "Mezcla", default=25.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("swap_channels", "Intercambiar canales", "Canal", "audio", []),
    EffectDef("invert_polarity", "Invertir polaridad", "Canal", "audio", []),
    EffectDef("mono", "Mezcla a mono", "Canal", "audio", []),
]

_defs += [
    # ---- more audio filters -------------------------------------------------------
    EffectDef("bandpass", "Paso de banda", "Filtro y EQ", "audio", [
        P("freq", "Centro", default=1000.0, min=40, max=16000, unit="Hz"),
        P("q", "Q", default=1.0, min=0.2, max=20, step=0.1),
    ]),
    EffectDef("notch", "Filtro de muesca", "Filtro y EQ", "audio", [
        P("freq", "Frecuencia", default=1000.0, min=20, max=18000, unit="Hz"),
        P("q", "Q", default=8.0, min=0.5, max=60, step=0.5),
    ]),
    EffectDef("low_shelf", "Realce de graves", "Filtro y EQ", "audio", [
        P("gain", "Ganancia", default=6.0, min=-24, max=24, step=0.5, unit="dB"),
        P("freq", "Frecuencia", default=150.0, min=20, max=1000, unit="Hz"),
    ]),
    EffectDef("high_shelf", "Realce de agudos", "Filtro y EQ", "audio", [
        P("gain", "Ganancia", default=6.0, min=-24, max=24, step=0.5, unit="dB"),
        P("freq", "Frecuencia", default=6000.0, min=1000, max=18000, unit="Hz"),
    ]),
    EffectDef("eq10", "Ecualizador gráfico de 10 bandas", "Filtro y EQ", "audio", [
        P(f"b{f}", (f"{f} Hz" if f < 1000 else f"{f // 1000} kHz"), default=0.0, min=-18, max=18, step=0.5, unit="dB")
        for f in (31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000)
    ]),
    EffectDef("telephone", "Teléfono", "Filtro y EQ", "audio", [
        P("drive", "Saturación", default=30.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("gate", "Puerta de ruido", "Dinámica", "audio", [
        P("threshold", "Umbral", default=-40.0, min=-80, max=0, step=0.5, unit="dB"),
        P("floor", "Atenuación", default=-40.0, min=-96, max=0, step=1, unit="dB"),
        P("attack", "Ataque", default=5.0, min=0.1, max=200, unit="ms"),
        P("release", "Liberación", default=150.0, min=5, max=2000, unit="ms"),
    ]),
    EffectDef("leveler", "Nivelador automático", "Dinámica", "audio", [
        P("target", "Nivel objetivo", default=-12.0, min=-40, max=0, step=0.5, unit="dB"),
        P("max_gain", "Ganancia máxima", default=12.0, min=0, max=30, step=0.5, unit="dB"),
        P("speed", "Reacción", default=400.0, min=20, max=3000, unit="ms"),
    ]),
    EffectDef("deesser", "De-esser", "Dinámica", "audio", [
        P("freq", "Frecuencia", default=6000.0, min=2000, max=12000, unit="Hz"),
        P("threshold", "Umbral", default=-30.0, min=-60, max=0, step=0.5, unit="dB"),
        P("ratio", "Proporción", default=4.0, min=1, max=20, step=0.1),
    ]),
    # ---- Montaje Studio (render/studio_fx.py, panels in ui/studio_panel.py) ----
    EffectDef("studio_eq", "Prisma · Ecualizador", "Montaje Studio", "audio", [
        P("lc_freq", "Corte grave", default=20.0, min=20, max=500, unit="Hz"),
        P("lo_freq", "Graves: frecuencia", default=100.0, min=30, max=500, unit="Hz"),
        P("lo_gain", "Graves: ganancia", default=0.0, min=-15, max=15, step=0.1, unit="dB"),
        P("m1_freq", "Medios 1: frecuencia", default=400.0, min=100, max=2000, unit="Hz"),
        P("m1_gain", "Medios 1: ganancia", default=0.0, min=-15, max=15, step=0.1, unit="dB"),
        P("m1_q", "Medios 1: Q", default=1.0, min=0.3, max=8, step=0.05),
        P("m2_freq", "Medios 2: frecuencia", default=2500.0, min=800, max=10000, unit="Hz"),
        P("m2_gain", "Medios 2: ganancia", default=0.0, min=-15, max=15, step=0.1, unit="dB"),
        P("m2_q", "Medios 2: Q", default=1.0, min=0.3, max=8, step=0.05),
        P("hi_freq", "Agudos: frecuencia", default=8000.0, min=2000, max=16000, unit="Hz"),
        P("hi_gain", "Agudos: ganancia", default=0.0, min=-15, max=15, step=0.1, unit="dB"),
        P("hc_freq", "Corte agudo", default=20000.0, min=2000, max=20000, unit="Hz"),
        P("output", "Salida", default=0.0, min=-12, max=12, step=0.1, unit="dB"),
    ]),
    EffectDef("studio_comp", "Forja · Compresor", "Montaje Studio", "audio", [
        P("threshold", "Umbral", default=-18.0, min=-48, max=0, step=0.5, unit="dB"),
        P("ratio", "Proporción", default=4.0, min=1, max=20, step=0.1),
        P("attack", "Ataque", default=10.0, min=0.1, max=100, step=0.1, unit="ms"),
        P("release", "Liberación", default=150.0, min=10, max=1500, step=5, unit="ms"),
        P("knee", "Rodilla", default=6.0, min=0, max=24, step=0.5, unit="dB"),
        P("makeup", "Compensación", default=0.0, min=0, max=24, step=0.1, unit="dB"),
        P("sc_hpf", "Filtro de detección", default=20.0, min=20, max=300, unit="Hz"),
        P("mix", "Mezcla (paralela)", default=100.0, min=0, max=100, step=1, unit="%"),
    ]),
    EffectDef("studio_reverb", "Brisa · Reverberación", "Montaje Studio", "audio", [
        P("size", "Tamaño", default=55.0, min=0, max=100, step=1, unit="%"),
        P("decay", "Caída", default=1.8, min=0.2, max=12, step=0.1, unit="s"),
        P("predelay", "Predelay", default=20.0, min=0, max=200, step=1, unit="ms"),
        P("damping", "Brillo", default=6500.0, min=1000, max=18000, step=50, unit="Hz"),
        P("low_cut", "Corte grave", default=120.0, min=20, max=600, unit="Hz"),
        P("width", "Anchura", default=100.0, min=0, max=150, step=1, unit="%"),
        P("mix", "Mezcla", default=25.0, min=0, max=100, step=1, unit="%"),
    ]),
    EffectDef("studio_saturator", "Ámbar · Saturación", "Montaje Studio", "audio", [
        P("drive", "Empuje", default=6.0, min=0, max=30, step=0.1, unit="dB"),
        P("character", "Carácter (cinta → válvula)", default=30.0, min=0, max=100, step=1, unit="%"),
        P("tone", "Tono", default=0.0, min=-6, max=6, step=0.1, unit="dB"),
        P("output", "Salida", default=-3.0, min=-24, max=6, step=0.1, unit="dB"),
        P("mix", "Mezcla", default=100.0, min=0, max=100, step=1, unit="%"),
    ]),
    EffectDef("studio_limiter", "Muro · Limitador", "Montaje Studio", "audio", [
        P("gain", "Ganancia", default=0.0, min=0, max=24, step=0.1, unit="dB"),
        P("ceiling", "Techo", default=-1.0, min=-12, max=0, step=0.1, unit="dB"),
        P("release", "Liberación", default=80.0, min=1, max=1000, step=1, unit="ms"),
    ]),
    EffectDef("studio_delay", "Eco · Retardo estéreo", "Montaje Studio", "audio", [
        P("time_l", "Tiempo izquierdo", default=375.0, min=10, max=2000, step=1, unit="ms"),
        P("time_r", "Tiempo derecho", default=500.0, min=10, max=2000, step=1, unit="ms"),
        P("feedback", "Realimentación", default=35.0, min=0, max=95, step=1, unit="%"),
        P("pingpong", "Ping-pong", default=0.0, min=0, max=1, step=1),
        P("low_cut", "Corte grave", default=150.0, min=20, max=1000, unit="Hz"),
        P("high_cut", "Corte agudo", default=6000.0, min=1000, max=20000, unit="Hz"),
        P("mix", "Mezcla", default=25.0, min=0, max=100, step=1, unit="%"),
    ]),
    EffectDef("studio_chorus", "Ondas · Coro", "Montaje Studio", "audio", [
        P("voices", "Voces", default=3.0, min=1, max=4, step=1),
        P("rate", "Velocidad", default=0.6, min=0.05, max=5, step=0.05, unit="Hz"),
        P("depth", "Profundidad", default=4.0, min=0, max=12, step=0.1, unit="ms"),
        P("delay", "Retardo base", default=12.0, min=3, max=30, step=0.5, unit="ms"),
        P("width", "Anchura", default=100.0, min=0, max=100, step=1, unit="%"),
        P("mix", "Mezcla", default=40.0, min=0, max=100, step=1, unit="%"),
    ]),
    EffectDef("studio_voice", "Clara · Cadena de voz", "Montaje Studio", "audio", [
        P("hpf", "Paso alto", default=80.0, min=20, max=300, unit="Hz"),
        P("deess", "De-esser", default=30.0, min=0, max=100, step=1, unit="%"),
        P("warmth", "Calidez", default=0.0, min=-6, max=6, step=0.1, unit="dB"),
        P("presence", "Presencia", default=2.0, min=-6, max=8, step=0.1, unit="dB"),
        P("compress", "Compresión", default=40.0, min=0, max=100, step=1, unit="%"),
        P("output", "Salida", default=0.0, min=-12, max=12, step=0.1, unit="dB"),
    ]),
    EffectDef("studio_gate", "Puerta · Puerta de ruido", "Montaje Studio", "audio", [
        P("threshold", "Umbral", default=-45.0, min=-80, max=0, step=0.5, unit="dB"),
        P("range", "Atenuación", default=40.0, min=0, max=80, step=1, unit="dB"),
        P("attack", "Ataque", default=1.0, min=0.1, max=50, step=0.1, unit="ms"),
        P("hold", "Mantener", default=50.0, min=0, max=500, step=1, unit="ms"),
        P("release", "Liberación", default=150.0, min=5, max=2000, step=5, unit="ms"),
        P("sc_hpf", "Filtro de detección", default=20.0, min=20, max=500, unit="Hz"),
    ]),
    EffectDef("studio_imager", "Horizonte · Imagen estéreo", "Montaje Studio", "audio", [
        P("width_low", "Anchura graves", default=100.0, min=0, max=200, step=1, unit="%"),
        P("width_high", "Anchura agudos", default=120.0, min=0, max=200, step=1, unit="%"),
        P("crossover", "Cruce", default=250.0, min=60, max=2000, unit="Hz"),
        P("mono_bass", "Graves en mono", default=0.0, min=0, max=1, step=1),
        P("balance", "Balance", default=0.0, min=-100, max=100, step=1),
    ]),
    EffectDef("studio_transient", "Pulso · Transitorios", "Montaje Studio", "audio", [
        P("attack", "Ataque", default=30.0, min=-100, max=100, step=1, unit="%"),
        P("sustain", "Sostenido", default=0.0, min=-100, max=100, step=1, unit="%"),
        P("output", "Salida", default=0.0, min=-12, max=12, step=0.1, unit="dB"),
        P("mix", "Mezcla", default=100.0, min=0, max=100, step=1, unit="%"),
    ]),
    EffectDef("vst3", "Plugin VST3", "Plugins", "audio", [
        P("plugin", "Plugin", "plugin", ""),
        P("mix", "Mezcla", default=100.0, min=0, max=100, step=1, unit="%"),
        P("name", "Nombre interno", "blob", ""),
        P("state", "Estado", "blob", ""),
    ]),
    EffectDef("denoise", "Reducción de ruido", "Restauración", "audio", [
        P("reduction", "Reducción", default=18.0, min=0, max=40, step=0.5, unit="dB"),
        P("sensitivity", "Sensibilidad", default=2.0, min=1, max=6, step=0.1),
    ]),
    EffectDef("dehum", "Eliminar zumbido", "Restauración", "audio", [
        P("mains", "Red eléctrica", "choice", "50", choices=[("50", "50 Hz (Europa)"), ("60", "60 Hz (América)")]),
        P("harmonics", "Armónicos", "int", 4, min=1, max=8),
    ]),
    EffectDef("dc_remove", "Eliminar desplazamiento de CC", "Restauración", "audio", []),
    EffectDef("chorus", "Coro", "Modulación", "audio", [
        P("rate", "Velocidad", default=1.2, min=0.05, max=10, step=0.05, unit="Hz"),
        P("depth", "Profundidad", default=4.0, min=0, max=15, step=0.1, unit="ms"),
        P("mix", "Mezcla", default=45.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("flanger", "Flanger", "Modulación", "audio", [
        P("rate", "Velocidad", default=0.3, min=0.02, max=5, step=0.01, unit="Hz"),
        P("depth", "Profundidad", default=3.0, min=0, max=10, step=0.1, unit="ms"),
        P("feedback", "Realimentación", default=50.0, min=0, max=90, unit="%"),
        P("mix", "Mezcla", default=50.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("phaser", "Phaser", "Modulación", "audio", [
        P("rate", "Velocidad", default=0.5, min=0.02, max=8, step=0.01, unit="Hz"),
        P("stages", "Etapas", "int", 6, min=2, max=12, step=2),
        P("mix", "Mezcla", default=50.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("tremolo", "Trémolo", "Modulación", "audio", [
        P("rate", "Velocidad", default=5.0, min=0.1, max=30, step=0.1, unit="Hz"),
        P("depth", "Profundidad", default=60.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("vibrato", "Vibrato", "Modulación", "audio", [
        P("rate", "Velocidad", default=5.0, min=0.1, max=20, step=0.1, unit="Hz"),
        P("depth", "Profundidad", default=1.5, min=0, max=10, step=0.1, unit="ms"),
    ]),
    EffectDef("autopan", "Panorama automático", "Modulación", "audio", [
        P("rate", "Velocidad", default=0.5, min=0.02, max=20, step=0.01, unit="Hz"),
        P("depth", "Profundidad", default=100.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("ringmod", "Modulador en anillo", "Modulación", "audio", [
        P("freq", "Frecuencia", default=200.0, min=1, max=5000, unit="Hz"),
        P("mix", "Mezcla", default=100.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("overdrive", "Saturación", "Distorsión", "audio", [
        P("drive", "Intensidad", default=12.0, min=0, max=40, step=0.5, unit="dB"),
        P("tone", "Tono", default=8000.0, min=500, max=20000, unit="Hz"),
        P("level", "Nivel de salida", default=-6.0, min=-30, max=6, step=0.5, unit="dB"),
    ]),
    EffectDef("bitcrush", "Reducción de bits", "Distorsión", "audio", [
        P("bits", "Bits", "int", 8, min=1, max=16),
        P("downsample", "Reducir muestras", "int", 4, min=1, max=64),
    ]),
    EffectDef("exciter", "Excitador armónico", "Distorsión", "audio", [
        P("freq", "Desde", default=3000.0, min=800, max=12000, unit="Hz"),
        P("amount", "Cantidad", default=30.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("ping_pong", "Retardo ping-pong", "Retardo y eco", "audio", [
        P("time", "Tiempo", default=300.0, min=5, max=2000, unit="ms"),
        P("feedback", "Realimentación", default=45.0, min=0, max=90, unit="%"),
        P("mix", "Mezcla", default=35.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("pitch_shift", "Cambio de tono", "Tono", "audio", [
        P("semitones", "Semitonos", default=3.0, min=-12, max=12, step=0.5),
        P("mix", "Mezcla", default=100.0, min=0, max=100, unit="%"),
    ]),
    EffectDef("stereo_width", "Anchura estéreo", "Canal", "audio", [
        P("width", "Anchura", default=150.0, min=0, max=300, unit="%"),
    ]),
    EffectDef("fill_left", "Rellenar con el canal izquierdo", "Canal", "audio", []),
    EffectDef("fill_right", "Rellenar con el canal derecho", "Canal", "audio", []),
]

EFFECTS: dict[str, EffectDef] = {d.type: d for d in _defs}

_DIRS = [("left", "Desde la izquierda"), ("right", "Desde la derecha"),
         ("up", "Desde arriba"), ("down", "Desde abajo")]

VIDEO_TRANSITIONS = {
    "cross_dissolve": ("Disolución cruzada", "Disolución", False),
    "film_dissolve": ("Disolución de película", "Disolución", False),
    "additive_dissolve": ("Disolución aditiva", "Disolución", False),
    "dip_black": ("Fundido a negro", "Disolución", False),
    "dip_white": ("Fundido a blanco", "Disolución", False),
    "wipe": ("Barrido", "Barrido", True),
    "push": ("Empujar", "Deslizar", True),
    "slide": ("Deslizar", "Deslizar", True),
    "iris_round": ("Iris redondo", "Iris", False),
    "iris_box": ("Iris de cuadro", "Iris", False),
    "clock_wipe": ("Barrido de reloj", "Barrido", False),
    "non_additive_dissolve": ("Disolución no aditiva", "Disolución", False),
    "luma_dissolve": ("Disolución por luminancia", "Disolución", False),
    "dither_dissolve": ("Disolución por tramado", "Disolución", False),
    "blur_dissolve": ("Disolución con desenfoque", "Disolución", False),
    "soft_wipe": ("Barrido suave", "Barrido", True),
    "diagonal_wipe": ("Barrido diagonal", "Barrido", True),
    "barn_doors": ("Puertas de granero", "Barrido", True),
    "inset": ("Recuadro desde la esquina", "Barrido", True),
    "venetian": ("Persianas venecianas", "Barrido", True),
    "band_wipe": ("Barrido por bandas", "Barrido", True),
    "checker": ("Tablero de ajedrez", "Barrido", False),
    "zigzag": ("Zigzag", "Barrido", False),
    "random_blocks": ("Bloques aleatorios", "Barrido", False),
    "iris_diamond": ("Iris de rombo", "Iris", False),
    "iris_cross": ("Iris en cruz", "Iris", False),
    "iris_star": ("Iris de estrella", "Iris", False),
    "split": ("Separar", "Deslizar", True),
    "squeeze": ("Comprimir", "Deslizar", True),
    "whip_pan": ("Barrido de cámara", "Deslizar", True),
    "cross_zoom": ("Zoom cruzado", "Zoom", False),
    "zoom": ("Zoom desde el centro", "Zoom", False),
    "spin": ("Giro", "Zoom", False),
    "cube_spin": ("Giro de cubo", "3D", True),
    "flip": ("Voltear", "3D", True),
    "page_peel": ("Pasar página", "3D", True),
    "pixelate": ("Pixelar", "Estilizar", False),
    "flash": ("Destello", "Estilizar", False),
    "glitch": ("Interferencia digital", "Estilizar", False),
}
AUDIO_TRANSITIONS = {
    "constant_power": ("Potencia constante", "Fundido cruzado"),
    "constant_gain": ("Ganancia constante", "Fundido cruzado"),
    "exponential": ("Fundido exponencial", "Fundido cruzado"),
    "s_curve": ("Curva en S", "Fundido cruzado"),
    "logarithmic": ("Fundido logarítmico", "Fundido cruzado"),
    "dip_silence": ("Fundido a silencio", "Fundido cruzado"),
}
TRANSITION_DIRECTIONS = _DIRS


def effects_for(kind: str):
    return [d for d in _defs if d.kind == kind and not d.fixed]
