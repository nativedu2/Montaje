#include "Image.h"

#include <QColor>
#include <algorithm>
#include <cmath>

namespace mj::img {

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

Img fromQImage(const QImage &q0) {
    QImage q = q0.format() == QImage::Format_RGBA8888 ? q0 : q0.convertToFormat(QImage::Format_RGBA8888);
    Img m(q.width(), q.height());
    const float k = 1.0f / 255.0f;
#pragma omp parallel for schedule(static)
    for (int y = 0; y < m.h; ++y) {
        const uchar *row = q.constScanLine(y);
        float *o = m.px(0, y);
        for (int x = 0; x < m.w * 4; ++x) o[x] = row[x] * k;
    }
    return m;
}

QImage toQImage(const Img &m) {
    QImage q(m.w, m.h, QImage::Format_RGB888);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < m.h; ++y) {
        uchar *row = q.scanLine(y);
        const float *p = m.px(0, y);
        for (int x = 0; x < m.w; ++x)
            for (int c = 0; c < 3; ++c) row[x * 3 + c] = uchar(clampf(p[x * 4 + c], 0, 1) * 255.0f + 0.5f);
    }
    return q;
}

QImage toQImageRGBA(const Img &m) {
    QImage q(m.w, m.h, QImage::Format_RGBA8888);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < m.h; ++y) {
        uchar *row = q.scanLine(y);
        const float *p = m.px(0, y);
        for (int x = 0; x < m.w * 4; ++x) row[x] = uchar(clampf(p[x], 0, 1) * 255.0f + 0.5f);
    }
    return q;
}

void premultiply(Img &m) {
    const size_t n = m.n();
#pragma omp parallel for schedule(static)
    for (long long i = 0; i < (long long)n; ++i) {
        float *p = &m.d[size_t(i) * 4];
        p[0] *= p[3];
        p[1] *= p[3];
        p[2] *= p[3];
    }
}

void unpremultiply(Img &m) {
    const size_t n = m.n();
#pragma omp parallel for schedule(static)
    for (long long i = 0; i < (long long)n; ++i) {
        float *p = &m.d[size_t(i) * 4];
        float a = std::max(p[3], 1e-5f);
        p[0] /= a;
        p[1] /= a;
        p[2] /= a;
    }
}

static std::vector<float> kernel(double sigma) {
    int r = std::max(1, int(std::ceil(sigma * 3)));
    std::vector<float> k(size_t(2 * r + 1));
    double s = 0;
    for (int i = -r; i <= r; ++i) s += (k[size_t(i + r)] = float(std::exp(-0.5 * i * i / (sigma * sigma))));
    for (auto &v : k) v = float(v / s);
    return k;
}

void gaussianBlur(Img &m, double sigma, int channels) {
    if (sigma < 0.3 || m.empty()) return;
    // Very wide blurs run on a smaller copy: the result looks the same and is far quicker.
    int f = std::max(1, int(sigma / 6));
    if (f > 1) {
        Img small = resizeArea(m, std::max(1, m.w / f), std::max(1, m.h / f));
        gaussianBlur(small, sigma / f, channels);
        Img back = resizeLinear(small, m.w, m.h);
        if (channels == 4) m = std::move(back);
        else
            for (size_t i = 0; i < m.n(); ++i)
                for (int c = 0; c < channels; ++c) m.d[i * 4 + c] = back.d[i * 4 + c];
        return;
    }
    auto k = kernel(sigma);
    int r = int(k.size() / 2);
    Img tmp(m.w, m.h);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            float acc[4] = {0, 0, 0, 0};
            for (int i = -r; i <= r; ++i) {
                const float *p = m.px(clampi(x + i, 0, m.w - 1), y);
                float kv = k[size_t(i + r)];
                for (int c = 0; c < 4; ++c) acc[c] += p[c] * kv;
            }
            float *o = tmp.px(x, y);
            for (int c = 0; c < 4; ++c) o[c] = acc[c];
        }
#pragma omp parallel for schedule(static)
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            float acc[4] = {0, 0, 0, 0};
            for (int i = -r; i <= r; ++i) {
                const float *p = tmp.px(x, clampi(y + i, 0, m.h - 1));
                float kv = k[size_t(i + r)];
                for (int c = 0; c < 4; ++c) acc[c] += p[c] * kv;
            }
            float *o = m.px(x, y);
            for (int c = 0; c < channels; ++c) o[c] = acc[c];
        }
}

void gaussianBlurPlane(std::vector<float> &p, int w, int h, double sigma) {
    if (sigma < 0.3) return;
    Img m(w, h);
    for (size_t i = 0; i < p.size(); ++i) m.d[i * 4] = p[i];
    gaussianBlur(m, sigma, 1);
    for (size_t i = 0; i < p.size(); ++i) p[i] = m.d[i * 4];
}

void boxBlurH(Img &m, int size) {
    if (size < 2) return;
    int r = size / 2;
    Img out(m.w, m.h);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            float acc[4] = {0, 0, 0, 0};
            for (int i = -r; i <= r; ++i) {
                const float *p = m.px(clampi(x + i, 0, m.w - 1), y);
                for (int c = 0; c < 4; ++c) acc[c] += p[c];
            }
            float *o = out.px(x, y);
            for (int c = 0; c < 4; ++c) o[c] = acc[c] / float(2 * r + 1);
        }
    m = std::move(out);
}

Img resizeArea(const Img &m, int w, int h) {
    if (w == m.w && h == m.h) return m;
    if (w > m.w || h > m.h) return resizeLinear(m, w, h);
    Img out(w, h);
    double sx = double(m.w) / w, sy = double(m.h) / h;
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y) {
        double y0 = y * sy, y1 = (y + 1) * sy;
        for (int x = 0; x < w; ++x) {
            double x0 = x * sx, x1 = (x + 1) * sx;
            double acc[4] = {0, 0, 0, 0}, wsum = 0;
            for (int yy = int(y0); yy < std::min(m.h, int(std::ceil(y1))); ++yy) {
                double wy = std::min(y1, yy + 1.0) - std::max(y0, double(yy));
                for (int xx = int(x0); xx < std::min(m.w, int(std::ceil(x1))); ++xx) {
                    double wx = std::min(x1, xx + 1.0) - std::max(x0, double(xx));
                    double wgt = wx * wy;
                    const float *p = m.px(xx, yy);
                    for (int c = 0; c < 4; ++c) acc[c] += p[c] * wgt;
                    wsum += wgt;
                }
            }
            float *o = out.px(x, y);
            for (int c = 0; c < 4; ++c) o[c] = float(acc[c] / std::max(wsum, 1e-9));
        }
    }
    return out;
}

void sampleBilinear(const Img &m, double x, double y, float out[4], bool replicate) {
    x -= 0.5;
    y -= 0.5;
    int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    float fx = float(x - x0), fy = float(y - y0);
    for (int c = 0; c < 4; ++c) out[c] = 0;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            int xx = x0 + i, yy = y0 + j;
            if (replicate) {
                xx = clampi(xx, 0, m.w - 1);
                yy = clampi(yy, 0, m.h - 1);
            } else if (xx < 0 || yy < 0 || xx >= m.w || yy >= m.h) {
                continue;
            }
            float wgt = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
            const float *p = m.px(xx, yy);
            for (int c = 0; c < 4; ++c) out[c] += p[c] * wgt;
        }
}

Img resizeLinear(const Img &m, int w, int h) {
    if (w == m.w && h == m.h) return m;
    Img out(w, h);
    double sx = double(m.w) / w, sy = double(m.h) / h;
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) sampleBilinear(m, (x + 0.5) * sx, (y + 0.5) * sy, out.px(x, y), true);
    return out;
}

Img resizeNearest(const Img &m, int w, int h) {
    Img out(w, h);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y) {
        int sy = std::min(m.h - 1, int((y + 0.5) * m.h / h));
        for (int x = 0; x < w; ++x) {
            int sx = std::min(m.w - 1, int((x + 0.5) * m.w / w));
            std::copy_n(m.px(sx, sy), 4, out.px(x, y));
        }
    }
    return out;
}

static inline float cubicW(float t) {
    const float a = -0.75f;
    t = std::abs(t);
    if (t <= 1) return ((a + 2) * t - (a + 3)) * t * t + 1;
    if (t < 2) return ((a * t - 5 * a) * t + 8 * a) * t - 4 * a;
    return 0;
}

static void sampleCubic(const Img &m, double x, double y, float out[4]) {
    x -= 0.5;
    y -= 0.5;
    int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    float fx = float(x - x0), fy = float(y - y0);
    for (int c = 0; c < 4; ++c) out[c] = 0;
    for (int j = -1; j <= 2; ++j) {
        int yy = y0 + j;
        if (yy < 0 || yy >= m.h) continue;
        float wy = cubicW(fy - j);
        for (int i = -1; i <= 2; ++i) {
            int xx = x0 + i;
            if (xx < 0 || xx >= m.w) continue;
            float wgt = cubicW(fx - i) * wy;
            const float *p = m.px(xx, yy);
            for (int c = 0; c < 4; ++c) out[c] += p[c] * wgt;
        }
    }
    for (int c = 0; c < 4; ++c) out[c] = std::max(0.0f, out[c]);
}

void invertAffine(const double m[6], double inv[6]) {
    double det = m[0] * m[4] - m[1] * m[3];
    if (std::abs(det) < 1e-12) det = 1e-12;
    inv[0] = m[4] / det;
    inv[1] = -m[1] / det;
    inv[3] = -m[3] / det;
    inv[4] = m[0] / det;
    inv[2] = -(inv[0] * m[2] + inv[1] * m[5]);
    inv[5] = -(inv[3] * m[2] + inv[4] * m[5]);
}

Img warpAffine(const Img &src, const double inv[6], int w, int h, bool cubic) {
    Img out(w, h);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double cx = x + 0.5, cy = y + 0.5;
            double sx = inv[0] * cx + inv[1] * cy + inv[2];
            double sy = inv[3] * cx + inv[4] * cy + inv[5];
            if (sx < -1 || sy < -1 || sx > src.w + 1 || sy > src.h + 1) continue;
            if (cubic) sampleCubic(src, sx, sy, out.px(x, y));
            else sampleBilinear(src, sx, sy, out.px(x, y), false);
        }
    return out;
}

Mat3 invert(const Mat3 &a) {
    double det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]);
    if (std::abs(det) < 1e-15) det = 1e-15;
    Mat3 r{(a[4] * a[8] - a[5] * a[7]) / det, (a[2] * a[7] - a[1] * a[8]) / det, (a[1] * a[5] - a[2] * a[4]) / det,
           (a[5] * a[6] - a[3] * a[8]) / det, (a[0] * a[8] - a[2] * a[6]) / det, (a[2] * a[3] - a[0] * a[5]) / det,
           (a[3] * a[7] - a[4] * a[6]) / det, (a[1] * a[6] - a[0] * a[7]) / det, (a[0] * a[4] - a[1] * a[3]) / det};
    return r;
}

// Solves the 8 unknowns of the homography mapping the 4 src points to the 4 dst points (Gaussian elimination).
bool perspectiveTransform(const float s[8], const float d[8], Mat3 &out) {
    double A[8][9] = {};
    for (int i = 0; i < 4; ++i) {
        double x = s[i * 2], y = s[i * 2 + 1], u = d[i * 2], v = d[i * 2 + 1];
        double r1[9] = {x, y, 1, 0, 0, 0, -u * x, -u * y, u};
        double r2[9] = {0, 0, 0, x, y, 1, -v * x, -v * y, v};
        std::copy(r1, r1 + 9, A[i * 2]);
        std::copy(r2, r2 + 9, A[i * 2 + 1]);
    }
    for (int c = 0; c < 8; ++c) {
        int piv = c;
        for (int r = c + 1; r < 8; ++r)
            if (std::abs(A[r][c]) > std::abs(A[piv][c])) piv = r;
        if (std::abs(A[piv][c]) < 1e-12) return false;
        std::swap(A[c], A[piv]);
        for (int r = 0; r < 8; ++r) {
            if (r == c) continue;
            double f = A[r][c] / A[c][c];
            for (int k = c; k < 9; ++k) A[r][k] -= f * A[c][k];
        }
    }
    for (int i = 0; i < 8; ++i) out[size_t(i)] = A[i][8] / A[i][i];
    out[8] = 1;
    return true;
}

Img warpPerspective(const Img &src, const Mat3 &inv, int w, int h) {
    Img out(w, h);
#pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double cx = x + 0.5, cy = y + 0.5;
            double z = inv[6] * cx + inv[7] * cy + inv[8];
            if (std::abs(z) < 1e-9) continue;
            double sx = (inv[0] * cx + inv[1] * cy + inv[2]) / z, sy = (inv[3] * cx + inv[4] * cy + inv[5]) / z;
            if (sx < -1 || sy < -1 || sx > src.w + 1 || sy > src.h + 1) continue;
            sampleBilinear(src, sx, sy, out.px(x, y), false);
        }
    return out;
}

Img translate(const Img &m, double dx, double dy) {
    double inv[6] = {1, 0, -dx, 0, 1, -dy};
    return warpAffine(m, inv, m.w, m.h);
}

Img scaledAboutCentre(const Img &m, double sx, double sy, double angle) {
    if (sx <= 1e-3 || sy <= 1e-3) return Img(m.w, m.h);
    double th = angle * M_PI / 180, c = std::cos(th), s = std::sin(th), cx = m.w / 2.0, cy = m.h / 2.0;
    double f[6] = {c * sx, -s * sy, cx - (c * sx * cx - s * sy * cy), s * sx, c * sy, cy - (s * sx * cx + c * sy * cy)};
    double inv[6];
    invertAffine(f, inv);
    return warpAffine(m, inv, m.w, m.h);
}

void rgb2hsv(const float *rgb, float *hsv) {
    float r = rgb[0], g = rgb[1], b = rgb[2];
    float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    float h = 0;
    if (d > 1e-6f) {
        if (mx == r) h = 60 * std::fmod((g - b) / d, 6.0f);
        else if (mx == g) h = 60 * ((b - r) / d + 2);
        else h = 60 * ((r - g) / d + 4);
    }
    if (h < 0) h += 360;
    hsv[0] = h;
    hsv[1] = mx > 1e-6f ? d / mx : 0;
    hsv[2] = mx;
}

void hsv2rgb(const float *hsv, float *rgb) {
    float h = std::fmod(hsv[0], 360.0f), s = hsv[1], v = hsv[2];
    if (h < 0) h += 360;
    float c = v * s, x = c * (1 - std::abs(std::fmod(h / 60, 2.0f) - 1)), m = v - c;
    float r = 0, g = 0, b = 0;
    if (h < 60) r = c, g = x;
    else if (h < 120) r = x, g = c;
    else if (h < 180) g = c, b = x;
    else if (h < 240) g = x, b = c;
    else if (h < 300) r = x, b = c;
    else r = c, b = x;
    rgb[0] = r + m;
    rgb[1] = g + m;
    rgb[2] = b + m;
}

std::array<float, 3> hexRgb(const QString &s) {
    QColor c(s.isEmpty() ? "#000000" : s);
    return {float(c.redF()), float(c.greenF()), float(c.blueF())};
}

}  // namespace mj::img
