// Float RGBA images and the pixel operations the renderer needs (blur, resize, warps, colour conversions).
// Layout: interleaved R G B A floats, row-major. Whether alpha is straight or premultiplied is up to the caller.
#pragma once
#include <QImage>
#include <array>
#include <vector>

namespace mj {

struct Img {
    int w = 0, h = 0;
    std::vector<float> d;
    Img() = default;
    Img(int w_, int h_, float fill = 0.0f) : w(w_), h(h_), d(size_t(w_) * h_ * 4, fill) {}
    bool empty() const { return w <= 0 || h <= 0; }
    float *px(int x, int y) { return &d[(size_t(y) * w + x) * 4]; }
    const float *px(int x, int y) const { return &d[(size_t(y) * w + x) * 4]; }
    size_t n() const { return size_t(w) * h; }
};

using Mat3 = std::array<double, 9>;  // row-major 3x3

namespace img {
Img fromQImage(const QImage &q);              // straight alpha
QImage toQImage(const Img &premult);          // RGB888 over black, from premultiplied
QImage toQImageRGBA(const Img &straight);     // RGBA8888
void premultiply(Img &m);
void unpremultiply(Img &m);
void gaussianBlur(Img &m, double sigma, int channels = 4);          // replicate borders
void gaussianBlurPlane(std::vector<float> &p, int w, int h, double sigma);
void boxBlurH(Img &m, int size);
Img resizeArea(const Img &m, int w, int h);
Img resizeLinear(const Img &m, int w, int h);
Img resizeNearest(const Img &m, int w, int h);
// Maps output pixels back through `inv` (output -> source) with bilinear (or bicubic) sampling, zero outside.
Img warpAffine(const Img &src, const double inv[6], int w, int h, bool cubic = false);
Img warpPerspective(const Img &src, const Mat3 &inv, int w, int h);
bool perspectiveTransform(const float src[8], const float dst[8], Mat3 &out);  // src->dst
Mat3 invert(const Mat3 &m);
void invertAffine(const double m[6], double inv[6]);
Img translate(const Img &m, double dx, double dy);
Img scaledAboutCentre(const Img &m, double sx, double sy, double angleDeg);
void sampleBilinear(const Img &m, double x, double y, float out[4], bool replicate);
inline float luma(const float *p) { return p[0] * 0.2126f + p[1] * 0.7152f + p[2] * 0.0722f; }
void rgb2hsv(const float *rgb, float *hsv);  // h in degrees
void hsv2rgb(const float *hsv, float *rgb);
std::array<float, 3> hexRgb(const QString &s);
}  // namespace img

}  // namespace mj
