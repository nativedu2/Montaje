// Video effects, generators and transitions (port of render/fx_video.py).
// Effects take and return straight-alpha float RGBA; transitions work on premultiplied layers.
// Pixel-based parameters are multiplied by ctx.scale so preview resolution does not change the look.
#pragma once
#include "../core/Model.h"
#include "Image.h"

namespace mj::fx {

struct Ctx {
    double scale = 1.0, frame = 0, fps = 25;
    QString media;
    double seconds = -1;
};

bool hasVideoEffect(const QString &type);
Img applyEffect(const Img &in, const Effect &e, const Ctx &ctx);
Img generate(const Effect &e, int w, int h, const Ctx &ctx);
Img transition(const QString &type, const Img &a, const Img &b, double p, const QString &direction);

}  // namespace mj::fx
