#include <QRegularExpression>
#include "FxVideo.h"

#include <QFile>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <random>

namespace mj::fx {
using namespace mj::img;

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float smooth(float a, float b, float x) {
    float t = clampf((x - a) / std::max(1e-6f, b - a), 0, 1);
    return t * t * (3 - 2 * t);
}

using V = std::function<double(const char *)>;
using S = std::function<QString(const char *)>;

template <class F> static void eachPixel(Img &m, F f) {
    const long long n = (long long)m.n();
#pragma omp parallel for schedule(static)
    for (long long i = 0; i < n; ++i) f(&m.d[size_t(i) * 4], int(i % m.w), int(i / m.w));
}

// ------------------------------------------------------------------ LUTs and curves
struct Cube {
    int size = 0;
    bool is3d = true;
    float dmin[3] = {0, 0, 0}, dmax[3] = {1, 1, 1};
    std::vector<float> v;  // rgb triplets, red fastest
};

static const Cube *loadCube(const QString &path) {
    static QMutex lock;
    static std::map<QString, std::unique_ptr<Cube>> cache;
    QMutexLocker l(&lock);
    auto it = cache.find(path);
    if (it != cache.end()) return it->second.get();
    auto c = std::make_unique<Cube>();
    QFile f(path);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream ts(&f);
        while (!ts.atEnd()) {
            auto line = ts.readLine().trimmed();
            if (line.isEmpty() || line.startsWith('#')) continue;
            auto parts = line.split(QRegularExpression("\\s+"));
            auto key = parts[0].toUpper();
            if (key == "LUT_3D_SIZE") c->size = parts.value(1).toInt(), c->is3d = true;
            else if (key == "LUT_1D_SIZE") c->size = parts.value(1).toInt(), c->is3d = false;
            else if (key == "DOMAIN_MIN") for (int i = 0; i < 3; ++i) c->dmin[i] = parts.value(i + 1).toFloat();
            else if (key == "DOMAIN_MAX") for (int i = 0; i < 3; ++i) c->dmax[i] = parts.value(i + 1).toFloat();
            else if (key == "TITLE") continue;
            else {
                bool ok1, ok2, ok3;
                float a = parts.value(0).toFloat(&ok1), b = parts.value(1).toFloat(&ok2), d = parts.value(2).toFloat(&ok3);
                if (ok1 && ok2 && ok3) c->v.insert(c->v.end(), {a, b, d});
            }
        }
    }
    size_t need = c->is3d ? size_t(c->size) * c->size * c->size * 3 : size_t(c->size) * 3;
    if (!c->size || c->v.size() < need) c.reset();
    auto *ptr = c.get();
    cache[path] = std::move(c);
    return ptr;
}

static void applyLut(float *rgb, const Cube &L, float mix) {
    float x[3];
    for (int i = 0; i < 3; ++i) x[i] = clampf((rgb[i] - L.dmin[i]) / std::max(L.dmax[i] - L.dmin[i], 1e-6f), 0, 1);
    int n = L.size - 1;
    float out[3];
    if (!L.is3d) {
        for (int c = 0; c < 3; ++c) {
            float p = x[c] * n;
            int i0 = int(p), i1 = std::min(i0 + 1, n);
            float f = p - i0;
            out[c] = L.v[size_t(i0) * 3 + c] * (1 - f) + L.v[size_t(i1) * 3 + c] * f;
        }
    } else {
        auto at = [&](int r, int g, int b, int c) { return L.v[((size_t(b) * L.size + g) * L.size + r) * 3 + c]; };
        float p[3];
        int i0[3], i1[3];
        float f[3];
        for (int i = 0; i < 3; ++i) {
            p[i] = x[i] * n;
            i0[i] = int(p[i]);
            i1[i] = std::min(i0[i] + 1, n);
            f[i] = p[i] - i0[i];
        }
        for (int c = 0; c < 3; ++c) {
            float c00 = at(i0[0], i0[1], i0[2], c) * (1 - f[0]) + at(i1[0], i0[1], i0[2], c) * f[0];
            float c01 = at(i0[0], i0[1], i1[2], c) * (1 - f[0]) + at(i1[0], i0[1], i1[2], c) * f[0];
            float c10 = at(i0[0], i1[1], i0[2], c) * (1 - f[0]) + at(i1[0], i1[1], i0[2], c) * f[0];
            float c11 = at(i0[0], i1[1], i1[2], c) * (1 - f[0]) + at(i1[0], i1[1], i1[2], c) * f[0];
            float c0 = c00 * (1 - f[1]) + c10 * f[1], c1 = c01 * (1 - f[1]) + c11 * f[1];
            out[c] = c0 * (1 - f[2]) + c1 * f[2];
        }
    }
    for (int c = 0; c < 3; ++c) rgb[c] = x[c] + (out[c] - x[c]) * mix;
}

// Monotone cubic (PCHIP) through the curve's points, sampled to 1024 entries. Empty for the identity curve.
static std::vector<float> curveTable(const QString &json) {
    auto arr = QJsonDocument::fromJson(json.toUtf8()).array();
    std::vector<std::pair<double, double>> pts;
    for (auto v : arr) {
        auto a = v.toArray();
        pts.push_back({a.at(0).toDouble(), a.at(1).toDouble()});
    }
    std::sort(pts.begin(), pts.end());
    if (pts.size() < 2 || (pts.size() == 2 && pts[0] == std::make_pair(0.0, 0.0) && pts[1] == std::make_pair(1.0, 1.0)))
        return {};
    std::vector<double> xs, ys;
    for (auto &p : pts)
        if (xs.empty() || p.first - xs.back() > 1e-6) xs.push_back(p.first), ys.push_back(p.second);
    size_t n = xs.size();
    if (n < 2) return {};
    std::vector<double> h(n - 1), dl(n - 1), m(n, 0);
    for (size_t i = 0; i + 1 < n; ++i) h[i] = xs[i + 1] - xs[i], dl[i] = (ys[i + 1] - ys[i]) / h[i];
    if (n == 2) m[0] = m[1] = dl[0];
    else {
        for (size_t i = 1; i + 1 < n; ++i) {
            if (dl[i - 1] * dl[i] <= 0) m[i] = 0;
            else {
                double w1 = 2 * h[i] + h[i - 1], w2 = h[i] + 2 * h[i - 1];
                m[i] = (w1 + w2) / (w1 / dl[i - 1] + w2 / dl[i]);
            }
        }
        auto endSlope = [](double h0, double h1, double d0, double d1) {
            double d = ((2 * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
            if (d * d0 <= 0) return 0.0;
            if (d0 * d1 <= 0 && std::abs(d) > std::abs(3 * d0)) return 3 * d0;
            return d;
        };
        m[0] = endSlope(h[0], h[1], dl[0], dl[1]);
        m[n - 1] = endSlope(h[n - 2], h[n - 3 < n ? n - 3 : 0], dl[n - 2], dl[n >= 3 ? n - 3 : 0]);
    }
    std::vector<float> t(1024);
    for (int i = 0; i < 1024; ++i) {
        double x = std::clamp(i / 1023.0, xs.front(), xs.back());
        size_t k = std::min(n - 2, size_t(std::upper_bound(xs.begin(), xs.end(), x) - xs.begin()) - (x >= xs.back() ? 1 : 1));
        if (k >= n - 1) k = n - 2;
        double hh = h[k], s = (x - xs[k]) / hh;
        double h00 = 2 * s * s * s - 3 * s * s + 1, h10 = s * s * s - 2 * s * s + s, h01 = -2 * s * s * s + 3 * s * s,
               h11 = s * s * s - s * s;
        double y = h00 * ys[k] + h10 * hh * m[k] + h01 * ys[k + 1] + h11 * hh * m[k + 1];
        t[size_t(i)] = float(std::clamp(y, 0.0, 1.0));
    }
    return t;
}

static const std::vector<float> &cachedCurve(const QString &json) {
    static QMutex lock;
    static std::map<QString, std::vector<float>> cache;
    QMutexLocker l(&lock);
    auto it = cache.find(json);
    if (it == cache.end()) it = cache.emplace(json, curveTable(json)).first;
    return it->second;
}

static inline float applyCurve(float v, const std::vector<float> &t) {
    float idx = clampf(v, 0, 1) * 1023.0f;
    int i0 = int(idx), i1 = std::min(i0 + 1, 1023);
    float f = idx - i0;
    return t[size_t(i0)] * (1 - f) + t[size_t(i1)] * f;
}

static void vignette(Img &m, double amount, double mid, double feather) {
    float inner = float(0.3 + mid / 100.0), width = float(0.05 + feather / 100.0), a = float(amount / 100.0);
    eachPixel(m, [&](float *p, int x, int y) {
        float nx = (x - (m.w - 1) / 2.0f) / (m.w / 2.0f), ny = (y - (m.h - 1) / 2.0f) / (m.h / 2.0f);
        float k = smooth(inner, inner + width, std::sqrt(nx * nx + ny * ny));
        for (int c = 0; c < 3; ++c) p[c] = a >= 0 ? p[c] * (1 - k * a) : p[c] + (1 - p[c]) * k * -a;
    });
}

static Img blurRgb(const Img &m, double sigma) {
    Img b = m;
    gaussianBlur(b, sigma, 3);
    return b;
}

// ------------------------------------------------------------------ effects
static Img lumetri(Img m, const V &v, const S &s, const Ctx &ctx) {
    double ex = v("exposure"), t = v("temperature") / 100, tn = v("tint") / 100;
    double hi = v("highlights"), sh = v("shadows"), wh = v("whites"), bl = v("blacks"), con = v("contrast");
    float lift[3] = {float(v("lift_r")), float(v("lift_g")), float(v("lift_b"))};
    float gam[3] = {float(v("gamma_r")), float(v("gamma_g")), float(v("gamma_b"))};
    float gain[3] = {float(v("gain_r")), float(v("gain_g")), float(v("gain_b"))};
    bool lgg = lift[0] || lift[1] || lift[2] || gam[0] || gam[1] || gam[2] || gain[0] || gain[1] || gain[2];
    const auto &cm = cachedCurve(s("curve_m"));
    const std::vector<float> *cc[3] = {&cachedCurve(s("curve_r")), &cachedCurve(s("curve_g")), &cachedCurve(s("curve_b"))};
    const Cube *lut = s("lut").isEmpty() ? nullptr : loadCube(s("lut"));
    float lutMix = float(v("lut_mix") / 100), faded = float(v("faded") / 100 * 0.22);
    float sat = float(v("saturation") / 100), vib = float(v("vibrance") / 100);
    float ek = float(std::pow(2.0, ex));
    float ck = float(1.0 + con / 100.0 * (con > 0 ? 1.0 : 0.8));
    eachPixel(m, [&](float *p, int, int) {
        float *rgb = p;
        if (ex) for (int c = 0; c < 3; ++c) rgb[c] *= ek;
        if (t || tn) {
            rgb[0] *= float(1 + 0.30 * t + 0.08 * tn);
            rgb[1] *= float(1 - 0.16 * tn);
            rgb[2] *= float(1 - 0.30 * t + 0.08 * tn);
        }
        if (hi || sh || wh || bl) {
            float l = clampf(luma(rgb), 0, 1), add = 0;
            if (hi) add += float(hi / 100 * 0.45) * smooth(0.45f, 1.0f, l);
            if (sh) add += float(sh / 100 * 0.45) * (1 - smooth(0.0f, 0.55f, l));
            if (wh) add += float(wh / 100 * 0.35) * l * l * l;
            if (bl) add += float(bl / 100 * 0.25) * (1 - l) * (1 - l) * (1 - l);
            for (int c = 0; c < 3; ++c) rgb[c] += add;
        }
        if (con) for (int c = 0; c < 3; ++c) rgb[c] = (rgb[c] - 0.5f) * ck + 0.5f;
        if (lgg)
            for (int c = 0; c < 3; ++c) {
                float x = std::max(rgb[c], 0.0f);
                x = (x + lift[c] * 0.4f * (1 - clampf(x, 0, 1))) * (1 + gain[c] * 0.6f);
                rgb[c] = std::pow(std::max(x, 1e-5f), std::pow(2.0f, -gam[c]));
            }
        if (!cm.empty()) for (int c = 0; c < 3; ++c) rgb[c] = applyCurve(rgb[c], cm);
        for (int c = 0; c < 3; ++c)
            if (!cc[c]->empty()) rgb[c] = applyCurve(rgb[c], *cc[c]);
        if (lut) applyLut(rgb, *lut, lutMix);
        if (faded) for (int c = 0; c < 3; ++c) rgb[c] = rgb[c] * (1 - faded) + faded;
        if (sat != 1.0f || vib) {
            float l = luma(rgb), k = sat;
            if (vib) {
                float chroma = std::max({rgb[0], rgb[1], rgb[2]}) - std::min({rgb[0], rgb[1], rgb[2]});
                k = sat * (1 + vib * (1 - clampf(chroma, 0, 1)));
            }
            for (int c = 0; c < 3; ++c) rgb[c] = l + (rgb[c] - l) * k;
        }
    });
    if (v("sharpen")) {
        Img b = blurRgb(m, 1.2 * std::max(ctx.scale, 0.5));
        float k = float(v("sharpen") / 100 * 1.5);
        for (size_t i = 0; i < m.n(); ++i)
            for (int c = 0; c < 3; ++c) m.d[i * 4 + c] += (m.d[i * 4 + c] - b.d[i * 4 + c]) * k;
    }
    if (v("vig_amount")) vignette(m, v("vig_amount"), v("vig_mid"), v("vig_feather"));
    return m;
}

static Img mosaic(const Img &m, double size) {
    double s = std::max(1.0, size);
    Img small = resizeArea(m, std::max(1, int(m.w / s)), std::max(1, int(m.h / s)));
    return resizeNearest(small, m.w, m.h);
}

static Img gaussian(const Img &in, double radius) {
    if (radius <= 0) return in;
    Img pm = in;
    premultiply(pm);
    gaussianBlur(pm, radius / 2.0);
    unpremultiply(pm);
    return pm;
}

// Soft 0..1 mask of an ellipse or rectangle given in % of the picture (centre, size, rotation, feather).
static std::vector<float> regionMask(int w, int h, const V &v, const S &s) {
    std::vector<float> m(size_t(w) * h, 0.0f);
    QImage q(w, h, QImage::Format_Grayscale8);
    q.fill(0);
    {
        QPainter p(&q);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        double cx = v("cx") / 100 * w, cy = v("cy") / 100 * h;
        double rw = std::max(0.5, v("w") / 100 * w / 2), rh = std::max(0.5, v("h") / 100 * h / 2);
        p.translate(cx, cy);
        p.rotate(v("rotation"));
        if (s("shape") == "rect") p.drawRect(QRectF(-rw, -rh, rw * 2, rh * 2));
        else p.drawEllipse(QPointF(0, 0), rw, rh);
    }
    for (int y = 0; y < h; ++y) {
        const uchar *row = q.constScanLine(y);
        for (int x = 0; x < w; ++x) m[size_t(y) * w + x] = row[x] / 255.0f;
    }
    double sigma = v("feather") / 100 * std::min(w, h) / 2;
    gaussianBlurPlane(m, w, h, sigma);
    return m;
}

static Img applyFx(const QString &t, Img m, const V &v, const S &s, const Ctx &ctx) {
    const double sc = ctx.scale;
    if (t == "lumetri") return lumetri(std::move(m), v, s, ctx);
    if (t == "brightness_contrast") {
        float b = float(v("brightness") / 100 * 0.5), c = float(v("contrast"));
        eachPixel(m, [&](float *p, int, int) {
            for (int k = 0; k < 3; ++k) {
                p[k] += b;
                if (c) p[k] = (p[k] - 0.5f) * (1 + c / 100) + 0.5f;
            }
        });
        return m;
    }
    if (t == "hue_sat") {
        float hue = float(v("hue")), sat = float(v("saturation") / 100), li = float(v("lightness") / 100);
        eachPixel(m, [&](float *p, int, int) {
            for (int k = 0; k < 3; ++k) p[k] = clampf(p[k], 0, 1);
            if (hue || sat != 1) {
                float hsv[3];
                rgb2hsv(p, hsv);
                hsv[0] = std::fmod(hsv[0] + hue + 360, 360);
                hsv[1] = clampf(hsv[1] * sat, 0, 1);
                hsv2rgb(hsv, p);
            }
            if (li) for (int k = 0; k < 3; ++k) p[k] = li > 0 ? p[k] * (1 - li) + li : p[k] * (1 + li);
        });
        return m;
    }
    if (t == "levels") {
        float lo = float(v("black") / 255), hi = float(std::max(v("white"), v("black") + 1) / 255);
        float g = float(1.0 / std::max(v("gamma"), 0.01));
        eachPixel(m, [&](float *p, int, int) {
            for (int k = 0; k < 3; ++k) p[k] = std::pow(clampf((p[k] - lo) / (hi - lo), 0, 1), g);
        });
        return m;
    }
    if (t == "black_white") {
        float a = float(v("amount") / 100);
        eachPixel(m, [&](float *p, int, int) {
            float l = luma(p);
            for (int k = 0; k < 3; ++k) p[k] = p[k] * (1 - a) + l * a;
        });
        return m;
    }
    if (t == "tint") {
        float a = float(v("amount") / 100);
        auto b = hexRgb(s("black")), w = hexRgb(s("white"));
        eachPixel(m, [&](float *p, int, int) {
            float l = clampf(luma(p), 0, 1);
            for (int k = 0; k < 3; ++k) p[k] = p[k] * (1 - a) + (b[k] * (1 - l) + w[k] * l) * a;
        });
        return m;
    }
    if (t == "invert") {
        float a = float(v("amount") / 100);
        eachPixel(m, [&](float *p, int, int) {
            for (int k = 0; k < 3; ++k) p[k] = p[k] * (1 - a) + (1 - p[k]) * a;
        });
        return m;
    }
    if (t == "posterize") {
        int n = std::max(2, int(v("levels")));
        eachPixel(m, [&](float *p, int, int) {
            for (int k = 0; k < 3; ++k) p[k] = std::round(clampf(p[k], 0, 1) * (n - 1)) / (n - 1);
        });
        return m;
    }
    if (t == "threshold") {
        float lv = float(v("level") / 255);
        eachPixel(m, [&](float *p, int, int) {
            float r = luma(p) >= lv ? 1.0f : 0.0f;
            p[0] = p[1] = p[2] = r;
        });
        return m;
    }
    if (t == "gaussian_blur") return gaussian(m, v("radius") * sc);
    if (t == "directional_blur") {
        int n = int(v("length") * sc);
        if (n < 2) return m;
        double a = v("angle") * M_PI / 180, dx = std::cos(a), dy = std::sin(a);
        int c = (n | 1) / 2;
        Img out(m.w, m.h);
#pragma omp parallel for schedule(static)
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x) {
                float acc[4] = {0, 0, 0, 0};
                for (int i = -c; i <= c; ++i) {
                    int xx = std::clamp(int(std::lround(x + dx * i)), 0, m.w - 1),
                        yy = std::clamp(int(std::lround(y + dy * i)), 0, m.h - 1);
                    const float *p = m.px(xx, yy);
                    for (int k = 0; k < 4; ++k) acc[k] += p[k];
                }
                for (int k = 0; k < 4; ++k) out.px(x, y)[k] = acc[k] / (2 * c + 1);
            }
        return out;
    }
    if (t == "sharpen") {
        Img b = blurRgb(m, 1.5 * std::max(sc, 0.5));
        float k = float(v("amount") / 100);
        for (size_t i = 0; i < m.n(); ++i)
            for (int c = 0; c < 3; ++c) m.d[i * 4 + c] += (m.d[i * 4 + c] - b.d[i * 4 + c]) * k;
        return m;
    }
    if (t == "crop") {
        float l = float(v("left") / 100 * m.w), r = float(m.w - v("right") / 100 * m.w);
        float tp = float(v("top") / 100 * m.h), b = float(m.h - v("bottom") / 100 * m.h);
        float f = float(std::max(0.5, v("feather") * sc));
        eachPixel(m, [&](float *p, int x, int y) {
            float mx = clampf((x + 0.5f - l) / f, 0, 1) * clampf((r - x - 0.5f) / f, 0, 1);
            float my = clampf((y + 0.5f - tp) / f, 0, 1) * clampf((b - y - 0.5f) / f, 0, 1);
            p[3] *= mx * my;
        });
        return m;
    }
    if (t == "flip_h" || t == "flip_v") {
        Img out(m.w, m.h);
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                std::copy_n(t == "flip_h" ? m.px(m.w - 1 - x, y) : m.px(x, m.h - 1 - y), 4, out.px(x, y));
        return out;
    }
    if (t == "corner_pin") {
        float w = float(m.w), h = float(m.h);
        float src[8] = {0, 0, w, 0, 0, h, w, h};
        float dst[8] = {float(v("tl_x") * w / 100), float(v("tl_y") * h / 100), float(v("tr_x") * w / 100),
                        float(v("tr_y") * h / 100), float(v("bl_x") * w / 100), float(v("bl_y") * h / 100),
                        float(v("br_x") * w / 100), float(v("br_y") * h / 100)};
        bool same = true;
        for (int i = 0; i < 8; ++i) same &= std::abs(src[i] - dst[i]) < 1e-4f;
        Mat3 H;
        if (same || !perspectiveTransform(src, dst, H)) return m;
        premultiply(m);
        Img out = warpPerspective(m, invert(H), m.w, m.h);
        unpremultiply(out);
        return out;
    }
    if (t == "wave") {
        double amp = v("amplitude") * sc;
        if (amp <= 0) return m;
        double lam = std::max(1.0, v("wavelength") * sc), ph = ctx.frame / std::max(ctx.fps, 1.0) * v("speed") * 2 * M_PI;
        Img out(m.w, m.h);
#pragma omp parallel for schedule(static)
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
                sampleBilinear(m, x + 0.5, y + 0.5 + amp * std::sin(2 * M_PI * x / lam + ph), out.px(x, y), true);
        return out;
    }
    if (t == "mosaic") return mosaic(m, v("size") * sc);
    if (t == "glow") {
        float th = float(v("threshold") / 100);
        Img bright = m;
        eachPixel(bright, [&](float *p, int, int) {
            float k = smooth(th, std::min(1.0f, th + 0.2f), luma(p));
            for (int c = 0; c < 3; ++c) p[c] *= k;
        });
        gaussianBlur(bright, v("radius") * sc / 2.0, 3);
        float in = float(v("intensity") / 100);
        for (size_t i = 0; i < m.n(); ++i)
            for (int c = 0; c < 3; ++c) m.d[i * 4 + c] += bright.d[i * 4 + c] * in;
        return m;
    }
    if (t == "find_edges") {
        std::vector<float> l(m.n());
        for (size_t i = 0; i < m.n(); ++i) l[i] = clampf(luma(&m.d[i * 4]), 0, 1);
        float mix = float(v("mix") / 100);
        auto L = [&](int x, int y) { return l[size_t(std::clamp(y, 0, m.h - 1)) * m.w + std::clamp(x, 0, m.w - 1)]; };
        eachPixel(m, [&](float *p, int x, int y) {
            float gx = -L(x - 1, y - 1) - 2 * L(x - 1, y) - L(x - 1, y + 1) + L(x + 1, y - 1) + 2 * L(x + 1, y) + L(x + 1, y + 1);
            float gy = -L(x - 1, y - 1) - 2 * L(x, y - 1) - L(x + 1, y - 1) + L(x - 1, y + 1) + 2 * L(x, y + 1) + L(x + 1, y + 1);
            float e = clampf(std::sqrt(gx * gx + gy * gy), 0, 1);
            for (int c = 0; c < 3; ++c) p[c] = p[c] * (1 - mix) + e * mix;
        });
        return m;
    }
    if (t == "noise") {
        // Seeded per frame so a re-render of the same frame is identical.
        std::mt19937 rng(static_cast<unsigned>(static_cast<long long>(ctx.frame) & 0xffffffff));
        std::normal_distribution<float> nd(0, 1);
        float a = float(v("amount") / 100 * 0.5);
        for (size_t i = 0; i < m.n(); ++i) {
            float n = nd(rng) * a;
            for (int c = 0; c < 3; ++c) m.d[i * 4 + c] += n;
        }
        return m;
    }
    if (t == "vignette") {
        vignette(m, v("amount"), v("mid"), v("feather"));
        return m;
    }
    if (t == "drop_shadow") {
        float minA = 1;
        for (size_t i = 0; i < m.n(); ++i) minA = std::min(minA, m.d[i * 4 + 3]);
        if (minA > 0.999f) return m;  // nothing outside an opaque rectangle to cast the shadow onto
        double ang = v("angle") * M_PI / 180, d = v("distance") * sc;
        double dx = std::cos(ang) * d, dy = std::sin(ang) * d;
        Img sh(m.w, m.h);
        for (size_t i = 0; i < m.n(); ++i) sh.d[i * 4] = m.d[i * 4 + 3];
        sh = translate(sh, dx, dy);
        gaussianBlur(sh, v("softness") * sc / 2.0, 1);
        auto col = hexRgb(s("color"));
        float op = float(v("opacity") / 100);
        for (size_t i = 0; i < m.n(); ++i) {
            float *p = &m.d[i * 4];
            float a = p[3], shv = sh.d[i * 4] * op, oa = a + shv * (1 - a);
            for (int c = 0; c < 3; ++c) p[c] = (p[c] * a + col[c] * shv * (1 - a)) / std::max(oa, 1e-5f);
            p[3] = oa;
        }
        return m;
    }
    if (t == "chroma_key") {
        auto key = hexRgb(s("key"));
        auto ycc = [](const float *r, float &cr, float &cb) {
            float y = 0.299f * r[0] + 0.587f * r[1] + 0.114f * r[2];
            cr = (r[0] - y) * 0.713f + 0.5f;
            cb = (r[2] - y) * 0.564f + 0.5f;
        };
        float kcr, kcb;
        ycc(key.data(), kcr, kcb);
        float tol = float(v("tolerance") / 100 * 0.5), soft = float(std::max(1e-3, v("softness") / 100 * 0.5));
        float spill = float(v("spill") / 100);
        int dom = int(std::max_element(key.begin(), key.end()) - key.begin());
        eachPixel(m, [&](float *p, int, int) {
            float rgb[3] = {clampf(p[0], 0, 1), clampf(p[1], 0, 1), clampf(p[2], 0, 1)}, cr, cb;
            ycc(rgb, cr, cb);
            float dist = std::sqrt((cr - kcr) * (cr - kcr) + (cb - kcb) * (cb - kcb));
            p[3] *= smooth(tol, tol + soft, dist);
            if (spill) {
                float lim = 0;
                for (int c = 0; c < 3; ++c)
                    if (c != dom) lim = std::max(lim, rgb[c]);
                p[dom] = rgb[dom] - std::max(0.0f, rgb[dom] - lim) * spill;
            }
        });
        return m;
    }
    if (t == "luma_key") {
        float th = float(v("threshold") / 100), so = float(std::max(1e-3, v("softness") / 100));
        bool inv = v("invert") > 0.5;
        eachPixel(m, [&](float *p, int, int) {
            float a = smooth(th, th + so, luma(p));
            p[3] *= inv ? 1 - a : a;
        });
        return m;
    }
    if (t == "mask") {
        auto mk = regionMask(m.w, m.h, v, s);
        bool inv = v("invert") > 0.5;
        float op = float(v("opacity") / 100);
        for (size_t i = 0; i < m.n(); ++i) {
            float k = inv ? 1 - mk[i] : mk[i];
            m.d[i * 4 + 3] *= clampf(1 - (1 - k) * op, 0, 1);
        }
        return m;
    }
    if (t == "hide_area") {
        auto mk = regionMask(m.w, m.h, v, s);
        bool any = false;
        for (float x : mk) any |= x > 0;
        if (!any) return m;
        Img hidden;
        QString mode = s("mode");
        if (mode == "black") {
            hidden = Img(m.w, m.h);
            for (size_t i = 0; i < m.n(); ++i) hidden.d[i * 4 + 3] = m.d[i * 4 + 3];
        } else if (mode == "pixelate") hidden = mosaic(m, v("amount") * sc);
        else hidden = gaussian(m, v("amount") * sc);
        for (size_t i = 0; i < m.n(); ++i)
            for (int c = 0; c < 4; ++c) m.d[i * 4 + c] = m.d[i * 4 + c] * (1 - mk[i]) + hidden.d[i * 4 + c] * mk[i];
        return m;
    }
    return m;  // stabilize: needs the camera analysis (next phase); shown as it is meanwhile
}

bool hasVideoEffect(const QString &t) {
    static const QStringList known{"lumetri", "brightness_contrast", "hue_sat", "levels", "black_white", "tint",
                                   "invert", "posterize", "threshold", "gaussian_blur", "directional_blur", "sharpen",
                                   "crop", "flip_h", "flip_v", "corner_pin", "wave", "mosaic", "glow", "find_edges",
                                   "noise", "vignette", "drop_shadow", "chroma_key", "luma_key", "mask", "hide_area"};
    return known.contains(t);
}

Img applyEffect(const Img &in, const Effect &e, const Ctx &ctx) {
    V v = [&](const char *n) { return e.num(QString::fromLatin1(n), ctx.frame); };
    S s = [&](const char *n) { return e.str(QString::fromLatin1(n), ctx.frame); };
    return applyFx(e.type, in, v, s, ctx);
}

// ------------------------------------------------------------------ generators
static int visibleLetters(const QString &text, double reveal) {
    int letters = text.size() - text.count('\n');
    return std::clamp(int(std::lround(letters * reveal / 100.0)), 0, letters);
}

static Img textImage(const Effect &e, int w, int h, const Ctx &ctx) {
    auto at = [&](const char *n) { return e.num(n, ctx.frame); };
    auto st = [&](const char *n) { return e.str(n, ctx.frame); };
    double s = ctx.scale;
    QString text = st("text");
    QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
    image.fill(0);
    QFont font(st("font"));
    font.setPixelSize(std::max(1, int(std::lround(at("size") * s))));
    font.setBold(e.flag("bold", ctx.frame));
    font.setItalic(e.flag("italic", ctx.frame));
    if (at("tracking")) font.setLetterSpacing(QFont::AbsoluteSpacing, at("tracking") * s);
    QFontMetricsF fm(font);
    QStringList lines = text.split('\n');
    std::vector<double> widths;
    double blockW = 0;
    for (auto &l : lines) widths.push_back(fm.horizontalAdvance(l)), blockW = std::max(blockW, widths.back());
    double lineH = fm.lineSpacing(), blockH = lineH * lines.size();
    double boxPad = at("box_padding") * s, margin = at("margin");
    double mx = w * margin / 100 + boxPad, my = h * margin / 100 + boxPad;
    QString place = st("place"), align = st("align");
    double top;
    if (place == "roll") top = h - (h + blockH) * at("roll") / 100.0;
    else if (place.startsWith("bottom")) top = h - my - blockH;
    else if (place.startsWith("top")) top = my;
    else top = (h - blockH) / 2.0;
    double left = place.endsWith("_left") ? mx : place.endsWith("_right") ? w - mx - blockW : (w - blockW) / 2.0;
    QPainterPath path;
    int remaining = visibleLetters(text, at("reveal"));
    for (int i = 0; i < lines.size(); ++i) {
        QString shown = lines[i].left(std::max(0, remaining));
        remaining -= lines[i].size();
        double x = align == "left" ? left : align == "right" ? left + blockW - widths[size_t(i)] : left + (blockW - widths[size_t(i)]) / 2;
        if (!shown.isEmpty()) path.addText(QPointF(x, top + i * lineH + fm.ascent()), font, shown);
    }
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    if (e.flag("box", ctx.frame)) {
        QColor c(st("box_color"));
        c.setAlphaF(std::clamp(at("box_opacity") / 100.0, 0.0, 1.0));
        p.fillRect(QRectF(left - boxPad, top - boxPad, blockW + boxPad * 2, blockH + boxPad * 2), c);
    }
    if (e.flag("shadow", ctx.frame)) {
        double off = at("shadow_offset") * s;
        p.fillPath(path.translated(off, off), QColor(st("shadow_color")));
    }
    if (at("stroke") > 0) {
        QPen pen(QColor(st("stroke_color")), at("stroke") * s * 2);
        pen.setJoinStyle(Qt::RoundJoin);
        p.strokePath(path, pen);
    }
    p.fillPath(path, QColor(st("color")));
    p.end();
    Img out = fromQImage(image.convertToFormat(QImage::Format_RGBA8888_Premultiplied).convertToFormat(QImage::Format_RGBA8888));
    return out;
}

Img generate(const Effect &e, int w, int h, const Ctx &ctx) {
    const QString &t = e.type;
    if (t == "text") return textImage(e, w, h, ctx);
    if (t == "color_matte") {
        Img m(w, h, 1.0f);
        auto c = hexRgb(e.str("color", ctx.frame));
        eachPixel(m, [&](float *p, int, int) { p[0] = c[0], p[1] = c[1], p[2] = c[2]; });
        return m;
    }
    if (t == "gradient") {
        double a = e.num("angle", ctx.frame) * M_PI / 180, dx = std::cos(a), dy = std::sin(a);
        double c[4] = {0, dx * (w - 1), dy * (h - 1), dx * (w - 1) + dy * (h - 1)};
        double lo = *std::min_element(c, c + 4), hi = *std::max_element(c, c + 4);
        auto s0 = hexRgb(e.str("start", ctx.frame)), s1 = hexRgb(e.str("end", ctx.frame));
        Img m(w, h, 1.0f);
        eachPixel(m, [&](float *p, int x, int y) {
            float k = float((x * dx + y * dy - lo) / std::max(hi - lo, 1e-6));
            for (int i = 0; i < 3; ++i) p[i] = s0[i] * (1 - k) + s1[i] * k;
        });
        return m;
    }
    if (t == "bars") {
        static const float cols[7][3] = {{.75f, .75f, .75f}, {.75f, .75f, 0}, {0, .75f, .75f}, {0, .75f, 0},
                                         {.75f, 0, .75f},     {.75f, 0, 0},    {0, 0, .75f}};
        Img m(w, h, 1.0f);
        eachPixel(m, [&](float *p, int x, int) {
            int i = std::min(6, x * 7 / w);
            p[0] = cols[i][0], p[1] = cols[i][1], p[2] = cols[i][2];
        });
        return m;
    }
    return Img(w, h);
}

// ------------------------------------------------------------------ transitions (premultiplied RGBA)
static Img mixImg(const Img &a, const Img &b, float p) {
    Img o(a.w, a.h);
    for (size_t i = 0; i < o.d.size(); ++i) o.d[i] = a.d[i] * (1 - p) + b.d[i] * p;
    return o;
}

static Img over(const Img &top, const Img &bottom) {
    Img o(top.w, top.h);
    for (size_t i = 0; i < o.n(); ++i) {
        float ta = top.d[i * 4 + 3];
        for (int c = 0; c < 4; ++c) o.d[i * 4 + c] = top.d[i * 4 + c] + bottom.d[i * 4 + c] * (1 - ta);
    }
    return o;
}

// Shows B where mask(x, y) is 1 (soft values blend). x, y are normalised pixel centres.
template <class F> static Img reveal(const Img &a, const Img &b, F mask) {
    Img o(a.w, a.h);
    const int w = a.w, h = a.h;
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float m = clampf(mask((x + 0.5f) / w, (y + 0.5f) / h, x, y), 0, 1);
            size_t i = (size_t(y) * w + x) * 4;
            for (int c = 0; c < 4; ++c) o.d[i + c] = a.d[i + c] * (1 - m) + b.d[i + c] * m;
        }
    return o;
}

static float axis(const QString &d, float x, float y) {
    if (d == "right") return 1 - x;
    if (d == "up") return y;
    if (d == "down") return 1 - y;
    return x;
}

static const std::vector<float> &noiseGrid(int cols, int rows) {
    static QMutex lock;
    static std::map<std::pair<int, int>, std::vector<float>> cache;
    QMutexLocker l(&lock);
    auto &g = cache[{cols, rows}];
    if (g.empty()) {
        std::mt19937 rng(1234);
        std::uniform_real_distribution<float> u(0, 1);
        g.resize(size_t(cols) * rows);
        for (auto &v : g) v = u(rng);
    }
    return g;
}

static Img quad(const Img &img, double left, double right, double tl, double bl, double tr, double br) {
    if (right - left < 0.5) return Img(img.w, img.h);
    float src[8] = {0, 0, float(img.w), 0, 0, float(img.h), float(img.w), float(img.h)};
    float dst[8] = {float(left), float(tl), float(right), float(tr), float(left), float(bl), float(right), float(br)};
    Mat3 H;
    if (!perspectiveTransform(src, dst, H)) return Img(img.w, img.h);
    return warpPerspective(img, invert(H), img.w, img.h);
}

static Img flipX(const Img &m) {
    Img o(m.w, m.h);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) std::copy_n(m.px(m.w - 1 - x, y), 4, o.px(x, y));
    return o;
}
static Img transpose(const Img &m) {
    Img o(m.h, m.w);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) std::copy_n(m.px(x, y), 4, o.px(y, x));
    return o;
}

// Writes a transition once, moving from right to left, and reuses it for the other directions.
template <class F> static Img oriented(F fn, const Img &a, const Img &b, double p, const QString &d) {
    if (d == "right") return flipX(fn(flipX(a), flipX(b), p));
    if (d == "up") return transpose(fn(transpose(a), transpose(b), p));
    if (d == "down") return transpose(flipX(fn(flipX(transpose(a)), flipX(transpose(b)), p)));
    return fn(a, b, p);
}

static Img trSplit(const Img &a, const Img &b, double p) {
    int half = a.w / 2;
    Img l = a, r = a;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) std::fill_n(x >= half ? l.px(x, y) : r.px(x, y), 4, 0.0f);
    Img tl = translate(l, -half * p, 0), tr = translate(r, (a.w - half) * p, 0);
    for (size_t i = 0; i < tl.d.size(); ++i) tl.d[i] += tr.d[i];
    return over(tl, b);
}
static Img trSqueeze(const Img &a, const Img &b, double p) {
    int wa = int(std::lround(a.w * (1 - p)));
    Img o(a.w, a.h);
    if (wa > 0) {
        Img s = resizeArea(a, wa, a.h);
        for (int y = 0; y < a.h; ++y) std::copy_n(s.px(0, y), size_t(wa) * 4, o.px(0, y));
    }
    if (a.w - wa > 0) {
        Img s = resizeArea(b, a.w - wa, a.h);
        for (int y = 0; y < a.h; ++y) std::copy_n(s.px(0, y), size_t(a.w - wa) * 4, o.px(wa, y));
    }
    return o;
}
static Img trWhip(const Img &a, const Img &b, double p) {
    double e = p * p * (3 - 2 * p);
    Img o = over(translate(a, -a.w * e, 0), translate(b, a.w * (1 - e), 0));
    int size = int(std::sin(M_PI * p) * a.w * 0.25);
    if (size >= 3) boxBlurH(o, size | 1);
    return o;
}
static Img trCube(const Img &a, const Img &b, double p) {
    double th = p * M_PI / 2, wa = a.w * std::cos(th), wb = a.w * std::sin(th), edge = wa / (wa + wb) * a.w;
    double shrink = 0.22 * std::sin(th * 2), fa = a.h * shrink * std::sin(th), fb = a.h * shrink * std::cos(th);
    Img A = quad(a, 0, edge, fa, a.h - fa, 0, a.h), B = quad(b, edge, a.w, 0, a.h, fb, a.h - fb);
    return over(A, B);
}
static Img trFlip(const Img &a, const Img &b, double p) {
    bool first = p < 0.5;
    const Img &img = first ? a : b;
    double width = a.w * std::abs(std::cos(p * M_PI)), tilt = a.h * 0.12 * std::sin(p * M_PI), left = (a.w - width) / 2;
    double nr = first ? -tilt : tilt, fr = first ? tilt : -tilt;
    return quad(img, left, left + width, nr, a.h - nr, fr, a.h - fr);
}
static Img trPeel(const Img &a, const Img &b, double p) {
    int line = int(std::lround(a.w * (1 - p))), fold = int(a.w * 0.14 * std::sin(M_PI * std::min(1.0, p)));
    Img o = b;
    for (int y = 0; y < a.h; ++y) {
        if (line > 0) std::copy_n(a.px(0, y), size_t(std::min(line, a.w)) * 4, o.px(0, y));
        if (fold > 0 && line < a.w) {
            int end = std::min(a.w, line + fold);
            for (int x = line; x < end; ++x) {
                int sx = std::clamp(2 * line - x - 1, 0, a.w - 1);
                const float *s = a.px(sx, y);
                float shade = 1.0f - 0.25f * (x - line) / std::max(1, end - line - 1);
                float *d = o.px(x, y);
                for (int c = 0; c < 3; ++c) d[c] = (s[c] * 0.65f + s[3] * 0.3f) * shade;
                d[3] = s[3];
            }
        }
    }
    return o;
}

Img transition(const QString &t, const Img &a, const Img &b, double pd, const QString &dir) {
    const float p = float(pd);
    const int w = a.w, h = a.h;
    if (t == "cross_dissolve") return mixImg(a, b, p);
    if (t == "film_dissolve") {
        Img o(w, h);
        for (size_t i = 0; i < o.d.size(); ++i)
            o.d[i] = std::pow(std::pow(std::max(a.d[i], 0.0f), 2.2f) * (1 - p) + std::pow(std::max(b.d[i], 0.0f), 2.2f) * p, 1 / 2.2f);
        return o;
    }
    if (t == "additive_dissolve") {
        Img o(w, h);
        float ka = std::min(1.0f, 2 * (1 - p)), kb = std::min(1.0f, 2 * p);
        for (size_t i = 0; i < o.d.size(); ++i) o.d[i] = clampf(a.d[i] * ka + b.d[i] * kb, 0, 1);
        return o;
    }
    if (t == "dip_black" || t == "dip_white") {
        Img fill(w, h);
        float v = t == "dip_white" ? 1.0f : 0.0f;
        for (size_t i = 0; i < fill.n(); ++i) fill.d[i * 4] = fill.d[i * 4 + 1] = fill.d[i * 4 + 2] = v, fill.d[i * 4 + 3] = 1;
        return p < 0.5f ? mixImg(a, fill, p * 2) : mixImg(fill, b, (p - 0.5f) * 2);
    }
    if (t == "wipe") return reveal(a, b, [&](float x, float y, int, int) { return axis(dir, x, y) < p ? 1.0f : 0.0f; });
    if (t == "push" || t == "slide") {
        int sx = dir == "left" ? 1 : dir == "right" ? -1 : 0, sy = dir == "up" ? 1 : dir == "down" ? -1 : 0;
        Img bb = translate(b, -sx * w * (1 - p), -sy * h * (1 - p));
        Img aa = t == "push" ? translate(a, sx * w * p, sy * h * p) : a;
        return over(bb, aa);
    }
    if (t == "iris_round") {
        float diag = std::hypot(w / 2.0f, h / 2.0f);
        return reveal(a, b, [&](float, float, int x, int y) {
            return std::hypot(x - (w - 1) / 2.0f, y - (h - 1) / 2.0f) / diag <= p ? 1.0f : 0.0f;
        });
    }
    if (t == "iris_box")
        return reveal(a, b, [&](float, float, int x, int y) {
            return std::max(std::abs(x - (w - 1) / 2.0f) / (w / 2.0f), std::abs(y - (h - 1) / 2.0f) / (h / 2.0f)) <= p ? 1.0f : 0.0f;
        });
    if (t == "clock_wipe")
        return reveal(a, b, [&](float, float, int x, int y) {
            float ang = std::fmod(float(std::atan2(x - (w - 1) / 2.0f, -(y - (h - 1) / 2.0f)) / (2 * M_PI)) + 1.0f, 1.0f);
            return ang < p ? 1.0f : 0.0f;
        });
    if (t == "non_additive_dissolve") {
        Img o(w, h);
        for (size_t i = 0; i < o.d.size(); ++i) o.d[i] = std::max(a.d[i] * (1 - p), b.d[i] * p);
        return o;
    }
    if (t == "luma_dissolve")
        return reveal(a, b, [&](float, float, int x, int y) { return (p * 1.25f - (1 - clampf(luma(a.px(x, y)), 0, 1))) / 0.25f; });
    if (t == "dither_dissolve") {
        auto &g = noiseGrid(w, h);
        return reveal(a, b, [&](float, float, int x, int y) { return g[size_t(y) * w + x] <= p ? 1.0f : 0.0f; });
    }
    if (t == "blur_dissolve") {
        double s = std::sin(M_PI * p) * w * 0.02;
        Img ba = a, bb = b;
        gaussianBlur(ba, s);
        gaussianBlur(bb, s);
        return mixImg(ba, bb, p);
    }
    if (t == "soft_wipe") return reveal(a, b, [&](float x, float y, int, int) { return (p * 1.2f - axis(dir, x, y)) / 0.2f; });
    if (t == "diagonal_wipe")
        return reveal(a, b, [&](float x, float y, int, int) {
            float u = dir == "right" ? 2 - x - y : dir == "up" ? x + 1 - y : dir == "down" ? 1 - x + y : x + y;
            return (p * 1.1f - u / 2) / 0.1f;
        });
    if (t == "barn_doors")
        return reveal(a, b, [&](float x, float y, int, int) {
            float u = (dir == "left" || dir == "right") ? std::abs(x - 0.5f) * 2 : std::abs(y - 0.5f) * 2;
            return u <= p ? 1.0f : 0.0f;
        });
    if (t == "inset")
        return reveal(a, b, [&](float x, float y, int, int) {
            float ux = (dir == "left" || dir == "up") ? x : 1 - x, uy = (dir == "left" || dir == "right") ? y : 1 - y;
            return std::max(ux, uy) <= p ? 1.0f : 0.0f;
        });
    if (t == "venetian")
        return reveal(a, b, [&](float x, float y, int, int) { return std::fmod(axis(dir, x, y) * 10, 1.0f) <= p ? 1.0f : 0.0f; });
    if (t == "band_wipe")
        return reveal(a, b, [&](float x, float y, int, int) {
            bool horiz = dir == "left" || dir == "right";
            float along = horiz ? x : y, across = horiz ? y : x;
            bool odd = int(std::floor(across * 8)) % 2 == 1;
            bool low = (dir == "right" || dir == "down") ? odd : !odd;
            return (low ? along : 1 - along) <= p ? 1.0f : 0.0f;
        });
    if (t == "checker")
        return reveal(a, b, [&](float x, float y, int, int) {
            int odd = int(std::floor(x * 8) + std::floor(y * 6)) % 2;
            return std::fmod(x * 8, 1.0f) <= clampf(p * 2 - odd, 0, 1) ? 1.0f : 0.0f;
        });
    if (t == "zigzag")
        return reveal(a, b, [&](float x, float y, int, int) {
            const int rows = 6;
            float row = std::min(std::floor(y * rows), float(rows - 1));
            float along = int(row) % 2 == 0 ? x : 1 - x;
            return (row + along) / rows <= p ? 1.0f : 0.0f;
        });
    if (t == "random_blocks") {
        auto &g = noiseGrid(24, 14);
        return reveal(a, b, [&](float x, float y, int, int) {
            return g[size_t(std::min(13, int(y * 14))) * 24 + std::min(23, int(x * 24))] <= p ? 1.0f : 0.0f;
        });
    }
    if (t == "iris_diamond")
        return reveal(a, b, [&](float x, float y, int, int) { return std::abs(x - 0.5f) + std::abs(y - 0.5f) <= p ? 1.0f : 0.0f; });
    if (t == "iris_cross")
        return reveal(a, b, [&](float x, float y, int, int) {
            return std::min(std::abs(x - 0.5f), std::abs(y - 0.5f)) * 2 <= p ? 1.0f : 0.0f;
        });
    if (t == "iris_star") {
        auto dfn = [&](float x, float y) {
            float dx = (x - 0.5f) * w / h, dy = y - 0.5f, r = std::hypot(dx, dy);
            float ang = float(std::atan2(dy, dx) + M_PI / 2);
            return r / (0.62f + 0.38f * std::cos(ang * 5));
        };
        float mx = 0;
        for (float cx : {0.0f, 1.0f})
            for (float cy : {0.0f, 1.0f}) mx = std::max(mx, dfn(cx, cy));
        for (int i = 0; i <= 20; ++i) mx = std::max({mx, dfn(i / 20.0f, 0), dfn(i / 20.0f, 1), dfn(0, i / 20.0f), dfn(1, i / 20.0f)});
        return reveal(a, b, [&](float x, float y, int, int) { return dfn(x, y) <= p * mx ? 1.0f : 0.0f; });
    }
    if (t == "split") return oriented(trSplit, a, b, pd, dir);
    if (t == "squeeze") return oriented(trSqueeze, a, b, pd, dir);
    if (t == "whip_pan") return oriented(trWhip, a, b, pd, dir);
    if (t == "cube_spin") return oriented(trCube, a, b, pd, dir);
    if (t == "flip") return oriented(trFlip, a, b, pd, dir);
    if (t == "page_peel") return oriented(trPeel, a, b, pd, dir);
    if (t == "cross_zoom") {
        float k = clampf((p - 0.35f) / 0.3f, 0, 1);
        k = k * k * (3 - 2 * k);
        double amount = 0.9 * std::sin(M_PI * p);
        const int steps = 5;
        Img fa(w, h), fb(w, h);
        for (int i = 0; i < steps; ++i) {
            Img sa = scaledAboutCentre(a, 1 + p * 1.5 + amount * i / steps, 1 + p * 1.5 + amount * i / steps, 0);
            Img sb = scaledAboutCentre(b, 1 + (1 - p) * 1.5 + amount * i / steps, 1 + (1 - p) * 1.5 + amount * i / steps, 0);
            for (size_t j = 0; j < fa.d.size(); ++j) fa.d[j] += sa.d[j] / steps, fb.d[j] += sb.d[j] / steps;
        }
        return mixImg(fa, fb, k);
    }
    if (t == "zoom") return over(scaledAboutCentre(b, p, p, 0), a);
    if (t == "spin") return over(scaledAboutCentre(a, 1 - p, 1 - p, p * 270.0), b);
    if (t == "pixelate") {
        double size = 1.0 + std::sin(M_PI * p) * w / 18.0;
        Img mixed = mixImg(a, b, clampf((p - 0.4f) / 0.2f, 0, 1));
        if (size < 1.5) return mixed;
        return mosaic(mixed, size);
    }
    if (t == "flash") {
        float level = (1 - std::abs(2 * p - 1));
        level *= level;
        Img base = p < 0.5f ? a : b;
        for (size_t i = 0; i < base.n(); ++i) {
            for (int c = 0; c < 4; ++c) base.d[i * 4 + c] = base.d[i * 4 + c] * (1 - level) + level;
        }
        return base;
    }
    if (t == "glitch") {
        std::mt19937 rng(unsigned(p * 40));
        std::uniform_real_distribution<float> u(0, 1);
        std::normal_distribution<float> nd(0, 1);
        double strength = std::sin(M_PI * p);
        float pick[8], shiftv[8];
        for (int i = 0; i < 8; ++i) pick[i] = u(rng), shiftv[i] = nd(rng);
        int bandH = std::max(1, h / 24);
        Img o(w, h);
        int split = int(strength * w * 0.012);
        for (int y = 0; y < h; ++y) {
            int band = (y / bandH * 5 + 3) % 7;
            const Img &src = pick[band] <= p ? b : a;
            int sh = int(shiftv[band] * w * 0.08 * strength);
            for (int x = 0; x < w; ++x) {
                int sx = ((x + sh) % w + w) % w;
                float *d = o.px(x, y);
                std::copy_n(src.px(sx, y), 4, d);
                if (split) {
                    d[0] = src.px(((sx - split) % w + w) % w, y)[0];
                    d[2] = src.px((sx + split) % w, y)[2];
                }
            }
        }
        return o;
    }
    return mixImg(a, b, p);
}

}  // namespace mj::fx
