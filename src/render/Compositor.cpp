#include "Compositor.h"
#include "FxVideo.h"
#include "../core/Schema.h"

#include <QPainter>
#include <algorithm>
#include <cmath>
#include <random>

namespace mj {
using namespace mj::img;

static constexpr int MAX_NEST = 8;

// Composites premultiplied `src` over premultiplied `dst`, in place.
void blend(Img &dst, const Img &src, const QString &mode, long long) {
    const long long n = (long long)dst.n();
    if (mode == "normal" || mode.isEmpty()) {
#pragma omp parallel for schedule(static)
        for (long long i = 0; i < n; ++i) {
            const float *s = &src.d[size_t(i) * 4];
            float *d = &dst.d[size_t(i) * 4];
            float k = 1 - s[3];
            for (int c = 0; c < 4; ++c) d[c] = s[c] + d[c] * k;
        }
        return;
    }
    if (mode == "dissolve") {
        std::mt19937 rng(1234);
        std::uniform_real_distribution<float> u(0, 1);
        for (long long i = 0; i < n; ++i) {
            const float *s = &src.d[size_t(i) * 4];
            float *d = &dst.d[size_t(i) * 4];
            if (u(rng) < s[3]) {
                float a = std::max(s[3], 1e-5f);
                for (int c = 0; c < 3; ++c) d[c] = s[c] / a;
                d[3] = 1;
            }
        }
        return;
    }
#pragma omp parallel for schedule(static)
    for (long long i = 0; i < n; ++i) {
        const float *s = &src.d[size_t(i) * 4];
        float *d = &dst.d[size_t(i) * 4];
        float sa = s[3], da = d[3];
        if (sa <= 0) continue;
        float out[3];
        for (int c = 0; c < 3; ++c) {
            float cs = s[c] / std::max(sa, 1e-5f), cb = d[c] / std::max(da, 1e-5f), f;
            if (mode == "darken") f = std::min(cb, cs);
            else if (mode == "multiply") f = cb * cs;
            else if (mode == "burn") f = 1 - std::clamp((1 - cb) / std::max(cs, 1e-5f), 0.0f, 1.0f);
            else if (mode == "lighten") f = std::max(cb, cs);
            else if (mode == "screen") f = 1 - (1 - cb) * (1 - cs);
            else if (mode == "dodge") f = std::clamp(cb / std::max(1 - cs, 1e-5f), 0.0f, 1.0f);
            else if (mode == "add") f = std::clamp(cb + cs, 0.0f, 1.0f);
            else if (mode == "overlay") f = cb <= 0.5f ? 2 * cb * cs : 1 - 2 * (1 - cb) * (1 - cs);
            else if (mode == "hardlight") f = cs <= 0.5f ? 2 * cb * cs : 1 - 2 * (1 - cb) * (1 - cs);
            else if (mode == "softlight") f = (1 - 2 * cs) * cb * cb + 2 * cs * cb;
            else if (mode == "difference") f = std::abs(cb - cs);
            else if (mode == "exclusion") f = cb + cs - 2 * cb * cs;
            else f = cs;
            out[c] = s[c] * (1 - da) + d[c] * (1 - sa) + sa * da * f;
        }
        for (int c = 0; c < 3; ++c) d[c] = out[c];
        d[3] = sa + da - sa * da;
    }
}

Renderer::Renderer(ProjectP project, double scale, std::shared_ptr<MediaPool> pool)
    : project_(std::move(project)), scale_(scale), pool_(pool ? pool : std::make_shared<MediaPool>()) {}

std::pair<int, int> Renderer::size(const Sequence &s) const {
    return {std::max(2, int(std::lround(s.width * scale_))), std::max(2, int(std::lround(s.height * scale_)))};
}

QImage Renderer::render(const Sequence &s, long long frame) { return toQImage(renderPremult(s, frame)); }

Img Renderer::renderPremult(const Sequence &s, long long frame, int depth, int onlyTrack) {
    auto [w, h] = size(s);
    Img canvas(w, h);
    for (size_t i = 0; i < s.videoTracks.size(); ++i) {
        auto &t = s.videoTracks[i];
        if (onlyTrack >= 0) {
            if (int(i) != onlyTrack) continue;
        } else if (t->muted) {
            continue;
        }
        renderTrack(s, *t, frame, canvas, depth);
    }
    return canvas;
}

void Renderer::renderTrack(const Sequence &s, const Track &t, long long frame, Img &canvas, int depth) {
    auto [w, h] = size(s);
    for (auto &tr : t.transitions) {
        auto rng = t.transitionRange(*tr);
        if (!rng || !(rng->first <= frame && frame < rng->second)) continue;
        auto a = t.clipById(tr->clipA), b = t.clipById(tr->clipB);
        Img la = (a && a->enabled) ? clipLayer(s, *a, frame, depth) : Img(w, h);
        Img lb = (b && b->enabled) ? clipLayer(s, *b, frame, depth) : Img(w, h);
        double p = double(frame - rng->first + 1) / double(rng->second - rng->first + 1);
        Img layer = fx::transition(tr->type, la, lb, p, tr->direction);
        auto host = b ? b : a;
        blend(canvas, layer, host->fixed("opacity").str("blend"), frame);
        return;
    }
    auto c = t.clipAt(frame);
    if (!c || !c->enabled) return;
    Img layer = clipLayer(s, *c, frame, depth);
    blend(canvas, layer, c->fixed("opacity").str("blend"), frame);
}

Img Renderer::offline(int w, int h, const QString &name) {
    QImage q(w, h, QImage::Format_RGBA8888);
    q.fill(QColor(120, 20, 30));
    QPainter p(&q);
    p.setPen(Qt::white);
    QFont f;
    f.setPixelSize(std::max(10, h / 18));
    f.setBold(true);
    p.setFont(f);
    p.drawText(QRect(w / 20, h / 2 - h / 10, w, h / 10), Qt::AlignLeft | Qt::AlignVCenter, "MEDIO SIN CONEXIÓN");
    f.setBold(false);
    f.setPixelSize(std::max(8, h / 30));
    p.setFont(f);
    p.drawText(QRect(w / 20, h / 2 + h / 40, w, h / 10), Qt::AlignLeft | Qt::AlignTop, name.left(60));
    p.end();
    return fromQImage(q);
}

Img Renderer::source(const Sequence &s, const Clip &c, double rel, int depth) {
    auto [cw, ch] = size(s);
    if (c.generator) {
        fx::Ctx ctx{scale_, rel, s.fps()};
        return fx::generate(*c.generator, cw, ch, ctx);
    }
    auto media = project_->mediaById(c.mediaId);
    if (!media) return offline(cw, ch, c.name);
    double seconds = std::max(0.0, c.sourceFrame(rel)) / s.fps();
    if (media->kind == "sequence") {
        auto nested = project_->sequenceById(media->sequenceId);
        if (!nested || depth >= MAX_NEST) return offline(cw, ch, c.name);
        Img pm = renderPremult(*nested, (long long)(seconds * nested->fps() + 1e-3), depth + 1, c.angle ? *c.angle : -1);
        unpremultiply(pm);
        return pm;
    }
    QImage q;
    if (media->kind == "image") q = pool_->image(media->path, scale_);
    else if (auto r = pool_->video(media->path)) q = r->frameAt(seconds, scale_);
    if (q.isNull()) return offline(cw, ch, c.name);
    return fromQImage(q);
}

Img Renderer::clipLayer(const Sequence &s, const Clip &c, long long frame, int depth) {
    double rel = double(frame - c.start);
    Img im = source(s, c, rel, depth);
    auto media = project_->mediaById(c.mediaId);
    fx::Ctx ctx{scale_, rel, s.fps()};
    if (media && media->kind == "video") {
        ctx.media = media->path;
        ctx.seconds = std::max(0.0, c.sourceFrame(rel)) / s.fps();
    }
    for (auto &e : c.effects) {
        auto d = e->def();
        if (e->enabled && d && d->kind == "video" && !d->fixed) im = fx::applyEffect(im, *e, ctx);
    }
    for (auto &v : im.d) v = std::max(v, 0.0f);
    premultiply(im);
    Img pm = motion(im, c, rel, s);
    auto *op = c.fixedC("opacity");
    if (op && op->enabled) {
        float k = float(op->num("opacity", rel) / 100.0);
        if (k < 0.9999f)
            for (auto &v : pm.d) v *= k;
    }
    return pm;
}

Img Renderer::motion(const Img &pm0, const Clip &c, double rel, const Sequence &s) {
    auto [cw, ch] = size(s);
    const Img *pm = &pm0;
    int sw = pm->w, sh = pm->h;
    double px = 0, py = 0, sc = 100, scw = 100, rot = 0, ax = 0, ay = 0;
    if (auto *mo = c.fixedC("motion"); mo && mo->enabled) {
        px = mo->num("pos_x", rel);
        py = mo->num("pos_y", rel);
        sc = mo->num("scale", rel);
        scw = mo->num("scale_w", rel);
        rot = mo->num("rotation", rel);
        ax = mo->num("anchor_x", rel);
        ay = mo->num("anchor_y", rel);
    }
    double sx = sc * scw / 10000.0, sy = sc / 100.0, k = scale_;
    if (sw == cw && sh == ch && rot == 0 && std::abs(sx - 1) < 1e-6 && std::abs(sy - 1) < 1e-6 && !(px || py || ax || ay))
        return pm0;
    if (sx <= 0 || sy <= 0) return Img(cw, ch);
    Img shrunk;
    // Shrink first with area sampling when downscaling a lot, to prevent aliasing.
    if (std::min(sx, sy) < 0.5) {
        int nw = std::max(1, int(std::lround(sw * sx))), nh = std::max(1, int(std::lround(sh * sy)));
        double rx = double(nw) / sw, ry = double(nh) / sh;
        shrunk = resizeArea(*pm, nw, nh);
        pm = &shrunk;
        sx /= rx;
        sy /= ry;
        ax *= rx;
        ay *= ry;
        sw = nw;
        sh = nh;
    }
    double th = rot * M_PI / 180, co = std::cos(th), si = std::sin(th);
    double ox = cw / 2.0 + px * k, oy = ch / 2.0 + py * k, ix = sw / 2.0 + ax * k, iy = sh / 2.0 + ay * k;
    double m[6] = {co * sx, -si * sy, ox - (co * sx * ix - si * sy * iy), si * sx, co * sy, oy - (si * sx * ix + co * sy * iy)};
    double inv[6];
    invertAffine(m, inv);
    return warpAffine(*pm, inv, cw, ch, std::max(sx, sy) > 1.0001);
}

QImage Renderer::sourcePreview(const MediaItem &m, double seconds) {
    if (m.kind == "image") return pool_->image(m.path, scale_);
    if (m.kind == "sequence") {
        auto nested = project_->sequenceById(m.sequenceId);
        if (!nested) return {};
        return render(*nested, (long long)(seconds * nested->fps()));
    }
    if (m.hasVideo)
        if (auto r = pool_->video(m.path)) return r->frameAt(seconds, scale_);
    return {};
}

}  // namespace mj
