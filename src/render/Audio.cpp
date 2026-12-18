#include "Audio.h"
#include <array>
#include <functional>
#include "../core/Schema.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <random>
#include <map>
#include <string>

namespace mj {

static constexpr int MAX_NEST = 8;
double dbToGain(double x) { return x <= -96 ? 0.0 : std::pow(10.0, x / 20.0); }

// ------------------------------------------------------------------ DSP blocks
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

// RBJ cookbook designs. Butterworth 2nd order = Q 0.7071.
static Biquad design(const QString &kind, double f, double gainDb, double q, int sr) {
    f = std::clamp(f, 5.0, sr * 0.49);
    q = std::max(q, 0.05);
    double A = std::pow(10, gainDb / 40), w = 2 * M_PI * f / sr, cw = std::cos(w), sw = std::sin(w), al = sw / (2 * q);
    double b0, b1, b2, a0, a1, a2;
    if (kind == "peak") {
        b0 = 1 + al * A, b1 = -2 * cw, b2 = 1 - al * A, a0 = 1 + al / A, a1 = -2 * cw, a2 = 1 - al / A;
    } else if (kind == "low") {
        double s = 2 * std::sqrt(A) * al;
        b0 = A * ((A + 1) - (A - 1) * cw + s), b1 = 2 * A * ((A - 1) - (A + 1) * cw), b2 = A * ((A + 1) - (A - 1) * cw - s);
        a0 = (A + 1) + (A - 1) * cw + s, a1 = -2 * ((A - 1) + (A + 1) * cw), a2 = (A + 1) + (A - 1) * cw - s;
    } else if (kind == "high") {
        double s = 2 * std::sqrt(A) * al;
        b0 = A * ((A + 1) + (A - 1) * cw + s), b1 = -2 * A * ((A - 1) + (A + 1) * cw), b2 = A * ((A + 1) + (A - 1) * cw - s);
        a0 = (A + 1) - (A - 1) * cw + s, a1 = 2 * ((A - 1) - (A + 1) * cw), a2 = (A + 1) - (A - 1) * cw - s;
    } else if (kind == "hp") {
        b0 = (1 + cw) / 2, b1 = -(1 + cw), b2 = (1 + cw) / 2, a0 = 1 + al, a1 = -2 * cw, a2 = 1 - al;
    } else if (kind == "lp") {
        b0 = (1 - cw) / 2, b1 = 1 - cw, b2 = (1 - cw) / 2, a0 = 1 + al, a1 = -2 * cw, a2 = 1 - al;
    } else if (kind == "bp") {
        b0 = al, b1 = 0, b2 = -al, a0 = 1 + al, a1 = -2 * cw, a2 = 1 - al;
    } else if (kind == "notch") {
        b0 = 1, b1 = -2 * cw, b2 = 1, a0 = 1 + al, a1 = -2 * cw, a2 = 1 - al;
    } else if (kind == "lp1") {  // first order
        double k = std::tan(M_PI * f / sr);
        return {k / (1 + k), k / (1 + k), 0, (k - 1) / (k + 1), 0};
    } else {  // hp1
        double k = std::tan(M_PI * f / sr);
        return {1 / (1 + k), -1 / (1 + k), 0, (k - 1) / (k + 1), 0};
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

struct Cascade {
    std::vector<Biquad> s;
    std::vector<std::array<double, 4>> z;  // per section: z1 z2 for L, z1 z2 for R
    void set(std::vector<Biquad> sections) {
        if (sections.size() != s.size()) z.assign(sections.size(), {0, 0, 0, 0});
        s = std::move(sections);
    }
    void run(Buf &x) {
        size_t n = x.size() / 2;
        for (size_t k = 0; k < s.size(); ++k) {
            auto &b = s[k];
            auto &zz = z[k];
            for (int ch = 0; ch < 2; ++ch) {
                double z1 = zz[ch * 2], z2 = zz[ch * 2 + 1];
                for (size_t i = 0; i < n; ++i) {
                    double in = x[i * 2 + ch], out = b.b0 * in + z1;
                    z1 = b.b1 * in - b.a1 * out + z2;
                    z2 = b.b2 * in - b.a2 * out;
                    x[i * 2 + ch] = float(out);
                }
                zz[ch * 2] = z1, zz[ch * 2 + 1] = z2;
            }
        }
    }
};

struct FxState {
    Cascade f, f2;
    double g = 1, prev = -1, clock = 0, phase = 0;
    std::vector<float> line, line2;
    size_t pos = 0;
    QString key;
    std::vector<float> ir, tail;
    float held[2] = {0, 0};
    // denoise
    std::vector<float> in, ola, out, floorv, smooth, gain, win;
    bool fresh = true;
    // Montaje Studio
    std::map<std::string, Cascade> cas;
    std::map<std::string, double> num;
    std::map<std::string, std::vector<double>> vec;
    std::vector<std::vector<double>> bufs;
};

using V = std::function<double(const char *)>;

// Chunked gain computer: a gain per 64 samples, smoothed with attack and release, interpolated per sample.
template <class T> static std::vector<float> envelope(const Buf &x, FxState &st, int sr, double atkMs, double relMs, T target, int chunk = 64) {
    size_t n = x.size() / 2;
    std::vector<float> g(n, 1.0f);
    if (!n) return g;
    size_t count = std::max<size_t>(1, n / chunk);
    double dt = double(n) / count / sr, atk = std::exp(-dt / std::max(atkMs / 1000, 1e-4)), rel = std::exp(-dt / std::max(relMs / 1000, 1e-4));
    std::vector<double> gains(count), centers(count);
    double gv = st.g;
    for (size_t c = 0; c < count; ++c) {
        size_t a = c * n / count, b = (c + 1) * n / count;
        float peak = 0;
        for (size_t i = a; i < b; ++i) peak = std::max({peak, std::abs(x[i * 2]), std::abs(x[i * 2 + 1])});
        double t = target(peak);
        gv = t + (gv - t) * (t < gv ? atk : rel);
        gains[c] = gv;
        centers[c] = (a + b) / 2.0;
    }
    double prev = st.prev < 0 ? gains[0] : st.prev;
    st.g = gv;
    st.prev = gains.back();
    size_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        while (c < count && centers[c] < i) ++c;
        double x0 = c == 0 ? -1 : centers[c - 1], y0 = c == 0 ? prev : gains[c - 1];
        double x1 = c < count ? centers[c] : centers.back(), y1 = c < count ? gains[c] : gains.back();
        double t = x1 > x0 ? (i - x0) / (x1 - x0) : 1;
        g[i] = float(y0 + (y1 - y0) * std::clamp(t, 0.0, 1.0));
    }
    return g;
}

static double clock(FxState &st, size_t n, std::vector<double> &t) {
    t.resize(n);
    for (size_t i = 0; i < n; ++i) t[i] = st.clock + double(i);
    st.clock += double(n);
    return t.empty() ? 0 : t[0];
}

static void fft(std::vector<std::complex<double>> &a, bool inv) {
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = 2 * M_PI / double(len) * (inv ? 1 : -1);
        std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inv)
        for (auto &x : a) x /= double(n);
}

static float readLine(const std::vector<float> &line, size_t pos, double delay, int ch) {
    // Stereo interleaved circular line of L frames; reads `delay` samples back from `pos`.
    size_t L = line.size() / 2;
    double p = double(pos) - delay;
    while (p < 0) p += double(L);
    size_t i0 = size_t(p) % L, i1 = (i0 + 1) % L;
    double f = p - std::floor(p);
    return float(line[i0 * 2 + ch] * (1 - f) + line[i1 * 2 + ch] * f);
}

static void process(const QString &t, Buf &x, const V &v, int sr, FxState &st) {
    size_t n = x.size() / 2;
    auto each = [&](auto f) {
        for (size_t i = 0; i < n; ++i) f(x[i * 2], x[i * 2 + 1], i);
    };
    auto bq = [&](const QString &key, std::vector<Biquad> secs) {
        st.f.set(std::move(secs));
        st.f.run(x);
        (void)key;
    };
    if (t == "gain") {
        float g = float(dbToGain(v("gain")));
        for (auto &s : x) s *= g;
    } else if (t == "eq3") {
        std::vector<Biquad> s;
        s.push_back(v("low_gain") ? design("low", v("low_freq"), v("low_gain"), 0.707, sr) : Biquad{});
        s.push_back(v("mid_gain") ? design("peak", v("mid_freq"), v("mid_gain"), std::max(0.1, v("mid_q")), sr) : Biquad{});
        s.push_back(v("high_gain") ? design("high", v("high_freq"), v("high_gain"), 0.707, sr) : Biquad{});
        bq("eq", s);
    } else if (t == "highpass") bq("f", {design("hp", v("freq"), 0, 0.7071, sr)});
    else if (t == "lowpass") bq("f", {design("lp", v("freq"), 0, 0.7071, sr)});
    else if (t == "compressor" || t == "deesser") {
        bool de = t == "deesser";
        Buf detect = x;
        if (de) {
            st.f.set({design("hp", v("freq"), 0, 0.7071, sr)});
            st.f.run(detect);
        }
        double th = v("threshold"), ratio = std::max(v("ratio"), 1.0);
        auto target = [&](float p) {
            if (p <= 1e-6f) return 1.0;
            double over = 20 * std::log10(p) - th;
            return over <= 0 ? 1.0 : std::pow(10.0, -over * (1 - 1 / ratio) / 20);
        };
        auto g = de ? envelope(detect, st, sr, 1.0, 60.0, target, 32) : envelope(x, st, sr, v("attack"), v("release"), target);
        float mk = de ? 1.0f : float(dbToGain(v("makeup")));
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) {
                if (de) x[i * 2 + c] = x[i * 2 + c] - detect[i * 2 + c] + detect[i * 2 + c] * g[i];
                else x[i * 2 + c] *= g[i] * mk;
            }
    } else if (t == "limiter") {
        float ceil = float(dbToGain(v("ceiling")));
        auto g = envelope(x, st, sr, 0.2, v("release"), [&](float p) { return p <= ceil ? 1.0 : ceil / p; }, 32);
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) x[i * 2 + c] = std::clamp(x[i * 2 + c] * g[i], -ceil, ceil);
    } else if (t == "delay" || t == "ping_pong") {
        size_t d = std::max<size_t>(1, size_t(v("time") / 1000.0 * sr));
        if (st.line.size() != d * 2) st.line.assign(d * 2, 0), st.pos = 0;
        float fb = float(v("feedback") / 100), mix = float(v("mix") / 100);
        bool pp = t == "ping_pong";
        for (size_t i = 0; i < n; ++i) {
            float wl = st.line[st.pos * 2], wr = st.line[st.pos * 2 + 1];
            float l = x[i * 2], r = x[i * 2 + 1];
            x[i * 2] = l * (1 - mix) + wl * mix;
            x[i * 2 + 1] = r * (1 - mix) + wr * mix;
            if (pp) {  // the echo swaps sides on every repeat
                st.line[st.pos * 2] = (l + r) * 0.5f + wr * fb;
                st.line[st.pos * 2 + 1] = wl * fb;
            } else {
                st.line[st.pos * 2] = l + wl * fb;
                st.line[st.pos * 2 + 1] = r + wr * fb;
            }
            st.pos = (st.pos + 1) % d;
        }
    } else if (t == "reverb") {
        double room = v("room") / 100, damp = v("damp") / 100, mix = v("mix") / 100;
        size_t length = size_t(sr * (0.25 + room * 2.5));
        QString key = QString("%1/%2").arg(length).arg(damp, 0, 'f', 3);
        if (st.key != key) {
            std::mt19937 rng(7);
            std::normal_distribution<float> nd(0, 1);
            st.ir.assign(length * 2, 0);
            for (size_t i = 0; i < length; ++i) {
                float dec = float(std::exp(-6.9 * (double(i) / sr) / (0.25 + room * 2.5)));
                st.ir[i * 2] = nd(rng) * dec;
                st.ir[i * 2 + 1] = nd(rng) * dec;
            }
            if (damp > 0) {
                Cascade c;
                c.set({design("lp1", std::max(500.0, 16000.0 * (1 - damp * 0.9)), 0, 0.7, sr)});
                c.run(st.ir);
            }
            double el = 0, er = 0;
            for (size_t i = 0; i < length; ++i) el += st.ir[i * 2] * st.ir[i * 2], er += st.ir[i * 2 + 1] * st.ir[i * 2 + 1];
            float norm = float(1 / std::max(1e-6, std::sqrt(std::max(el, er))));
            for (auto &s : st.ir) s *= norm;
            st.tail.assign(length * 2, 0);
            st.key = key;
        }
        // FFT convolution of this block with the impulse response, overlap-add through `tail`.
        size_t L = st.ir.size() / 2, N = 1;
        while (N < n + L) N <<= 1;
        static thread_local std::map<std::pair<QString, size_t>, std::array<std::vector<std::complex<double>>, 2>> irCache;
        auto &H = irCache[{key + QString::number(sr), N}];
        if (H[0].empty())
            for (int c = 0; c < 2; ++c) {
                H[c].assign(N, 0);
                for (size_t i = 0; i < L; ++i) H[c][i] = st.ir[i * 2 + c];
                fft(H[c], false);
            }
        std::vector<float> wet(n * 2);
        for (int c = 0; c < 2; ++c) {
            std::vector<std::complex<double>> X(N, 0);
            for (size_t i = 0; i < n; ++i) X[i] = x[i * 2 + c];
            fft(X, false);
            for (size_t i = 0; i < N; ++i) X[i] *= H[c][i];
            fft(X, true);
            // y = conv + carried tail; the part past this block becomes the next tail.
            std::vector<float> tail(L, 0);
            for (size_t i = 0; i < n + L - 1; ++i) {
                float y = float(X[i].real()) + (i < L ? st.tail[i * 2 + c] : 0.0f);
                if (i < n) wet[i * 2 + c] = y;
                else tail[i - n] = y;
            }
            for (size_t i = 0; i < L; ++i) st.tail[i * 2 + c] = tail[i];
        }
        for (size_t i = 0; i < n * 2; ++i) x[i] = float(x[i] * (1 - mix) + wet[i] * mix);
    } else if (t == "swap_channels") each([](float &l, float &r, size_t) { std::swap(l, r); });
    else if (t == "invert_polarity") for (auto &s : x) s = -s;
    else if (t == "mono") each([](float &l, float &r, size_t) { l = r = (l + r) * 0.5f; });
    else if (t == "bandpass") bq("f", {design("bp", v("freq"), 0, std::max(v("q"), 0.1), sr)});
    else if (t == "notch") bq("f", {design("notch", v("freq"), 0, std::max(v("q"), 0.1), sr)});
    else if (t == "low_shelf") bq("f", {design("low", v("freq"), v("gain"), 0.707, sr)});
    else if (t == "high_shelf") bq("f", {design("high", v("freq"), v("gain"), 0.707, sr)});
    else if (t == "eq10") {
        std::vector<Biquad> s;
        for (int f : {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000}) {
            double g = v(QString("b%1").arg(f).toLatin1().constData());
            s.push_back(g && f < sr * 0.45 ? design("peak", f, g, 1.4, sr) : Biquad{});
        }
        bq("f", s);
    } else if (t == "telephone") {
        bq("f", {design("hp", 300, 0, 0.7071, sr), design("lp", std::min(3400.0, sr * 0.45), 0, 0.7071, sr)});
        double k = 1 + v("drive") / 100 * 8;
        for (auto &s : x) s = float(std::tanh(s * k) / std::tanh(k));
    } else if (t == "gate") {
        double th = dbToGain(v("threshold")), fl = dbToGain(v("floor"));
        auto g = envelope(x, st, sr, v("attack"), v("release"), [&](float p) { return p >= th ? 1.0 : fl; });
        for (size_t i = 0; i < n; ++i) x[i * 2] *= g[i], x[i * 2 + 1] *= g[i];
    } else if (t == "leveler") {
        double goal = dbToGain(v("target")), top = dbToGain(v("max_gain"));
        auto g = envelope(x, st, sr, v("speed") / 4, v("speed"), [&](float p) { return p < 1e-3 ? 1.0 : std::min(top, goal / p); });
        for (size_t i = 0; i < n; ++i) x[i * 2] *= g[i], x[i * 2 + 1] *= g[i];
    } else if (t == "dehum") {
        double base = v("mains");
        std::vector<Biquad> s;
        for (int i = 1; i <= int(v("harmonics")); ++i)
            if (base * i < sr * 0.45) s.push_back(design("notch", base * i, 0, 30.0, sr));
        bq("f", s);
    } else if (t == "dc_remove") bq("f", {design("hp1", 10, 0, 0.7, sr)});
    else if (t == "tremolo" || t == "autopan" || t == "ringmod") {
        std::vector<double> tt;
        clock(st, n, tt);
        for (size_t i = 0; i < n; ++i) {
            if (t == "tremolo") {
                float g = float(1 - v("depth") / 100 * (0.5 + 0.5 * std::sin(2 * M_PI * v("rate") * tt[i] / sr)));
                x[i * 2] *= g, x[i * 2 + 1] *= g;
            } else if (t == "autopan") {
                double p = std::sin(2 * M_PI * v("rate") * tt[i] / sr) * v("depth") / 100;
                x[i * 2] *= float(std::min(1.0, 1 - p)), x[i * 2 + 1] *= float(std::min(1.0, 1 + p));
            } else {
                double mix = v("mix") / 100;
                float g = float(1 - mix + mix * std::sin(2 * M_PI * v("freq") * tt[i] / sr));
                x[i * 2] *= g, x[i * 2 + 1] *= g;
            }
        }
    } else if (t == "overdrive") {
        double d = dbToGain(v("drive"));
        for (auto &s : x) s = float(std::tanh(s * d));
        bq("f", {design("lp1", v("tone"), 0, 0.7, sr)});
        float lv = float(dbToGain(v("level")));
        for (auto &s : x) s *= lv;
    } else if (t == "bitcrush") {
        long long k = std::max(1, int(v("downsample")));
        double levels = std::pow(2.0, std::max(1, int(v("bits"))) - 1);
        for (size_t i = 0; i < n; ++i) {
            long long tt = (long long)st.clock + (long long)i;
            if (tt % k == 0) st.held[0] = x[i * 2], st.held[1] = x[i * 2 + 1];
            x[i * 2] = float(std::round(st.held[0] * levels) / levels);
            x[i * 2 + 1] = float(std::round(st.held[1] * levels) / levels);
        }
        st.clock += double(n);
    } else if (t == "exciter") {
        Buf high = x;
        st.f.set({design("hp", v("freq"), 0, 0.7071, sr)});
        st.f.run(high);
        float a = float(v("amount") / 100 * 0.25);
        for (size_t i = 0; i < x.size(); ++i) x[i] += float(std::tanh(high[i] * 4.0)) * a;
    } else if (t == "chorus" || t == "vibrato" || t == "flanger") {
        // Modulated delay lines: chorus mixes 3 voices, vibrato only the moving voice, flanger a short line with feedback.
        bool ch = t == "chorus", vib = t == "vibrato", fl = t == "flanger";
        double base = ch ? 15.0 : vib ? 5.0 : 1.0, depth = v("depth"), rate = v("rate");
        double mix = vib ? 1.0 : v("mix") / 100, fb = fl ? v("feedback") / 100 * 0.9 : 0;
        size_t L = size_t((base + depth + 5) / 1000 * sr) + 4;
        if (st.line.size() != L * 2) st.line.assign(L * 2, 0), st.pos = 0;
        int voices = ch ? 3 : 1;
        for (size_t i = 0; i < n; ++i) {
            float wet[2] = {0, 0};
            for (int k = 0; k < voices; ++k) {
                double ph = 2 * M_PI * (rate * (st.clock + i) / sr + double(k) / voices);
                double d = (base + depth * 0.5 * (1 + std::sin(ph))) / 1000 * sr;
                for (int c = 0; c < 2; ++c) wet[c] += readLine(st.line, st.pos, d, c) / voices;
            }
            for (int c = 0; c < 2; ++c) {
                float in = x[i * 2 + c];
                st.line[st.pos * 2 + c] = float(in + wet[c] * fb);
                x[i * 2 + c] = float(in * (1 - mix) + wet[c] * mix);
            }
            st.pos = (st.pos + 1) % L;
        }
        st.clock += double(n);
    } else if (t == "phaser") {
        int stages = std::max(1, int(v("stages")));
        double mix = v("mix") / 100;
        if (st.line.size() != size_t(stages) * 4) st.line.assign(size_t(stages) * 4, 0);
        for (size_t i = 0; i < n; ++i) {
            double f = 400 + 1600 * (0.5 + 0.5 * std::sin(2 * M_PI * v("rate") * (st.clock + i) / sr));
            double k = std::tan(M_PI * f / sr), a = (k - 1) / (k + 1);
            for (int c = 0; c < 2; ++c) {
                float s = x[i * 2 + c], y = s;
                for (int j = 0; j < stages; ++j) {  // first-order all-pass sections
                    float &xz = st.line[size_t(j) * 4 + c * 2], &yz = st.line[size_t(j) * 4 + c * 2 + 1];
                    float o = float(a * y + xz - a * yz);
                    xz = y;
                    yz = o;
                    y = o;
                }
                x[i * 2 + c] = float(s * (1 - mix * 0.5) + y * mix * 0.5);
            }
        }
        st.clock += double(n);
    } else if (t == "pitch_shift") {
        // Two crossfading read heads moving through a 60 ms window at the pitch ratio.
        double ratio = std::pow(2.0, v("semitones") / 12), mix = v("mix") / 100;
        size_t W = size_t(0.06 * sr), L = W * 2 + 4;
        if (st.line.size() != L * 2) st.line.assign(L * 2, 0), st.pos = 0, st.phase = 0;
        for (size_t i = 0; i < n; ++i) {
            for (int c = 0; c < 2; ++c) st.line[st.pos * 2 + c] = x[i * 2 + c];
            st.phase = std::fmod(st.phase + (1 - ratio) + W, double(W));
            double d1 = st.phase, d2 = std::fmod(st.phase + W / 2.0, double(W));
            double g1 = std::sin(M_PI * d1 / W), g2 = std::sin(M_PI * d2 / W);
            for (int c = 0; c < 2; ++c) {
                float y = float(readLine(st.line, st.pos, d1 + 1, c) * g1 * g1 + readLine(st.line, st.pos, d2 + 1, c) * g2 * g2);
                x[i * 2 + c] = float(x[i * 2 + c] * (1 - mix) + y * mix);
            }
            st.pos = (st.pos + 1) % L;
        }
    } else if (t == "denoise") {
        // Spectral gate following the noise floor (1024-point frames, hop 256): adds about 21 ms of latency.
        const size_t N = 1024, HOP = 256, B = N / 2 + 1;
        if (st.fresh) {
            st.win.resize(N);
            for (size_t i = 0; i < N; ++i) st.win[i] = float(std::sqrt(0.5 - 0.5 * std::cos(2 * M_PI * i / N)));
            st.in.assign((N - HOP) * 2, 0);
            st.ola.assign(N * 2, 0);
            st.out.assign(N * 2, 0);
            st.floorv.clear();
            st.smooth.clear();
            st.gain.assign(B * 2, 1);
            st.fresh = false;
        }
        std::vector<float> pending = st.in;
        pending.insert(pending.end(), x.begin(), x.end());
        std::vector<float> done = st.out;
        double minGain = dbToGain(-v("reduction")), k = v("sensitivity"), norm = 2.0 / (double(N) / HOP);
        size_t pos = 0, total = pending.size() / 2;
        while (pos + N <= total) {
            for (int c = 0; c < 2; ++c) {
                std::vector<std::complex<double>> X(N);
                for (size_t i = 0; i < N; ++i) X[i] = pending[(pos + i) * 2 + c] * st.win[i];
                fft(X, false);
                if (st.smooth.empty()) st.smooth.assign(B * 2, -1), st.floorv.assign(B * 2, -1);
                for (size_t b = 0; b < B; ++b) {
                    double mag = std::abs(X[b]);
                    float &sm = st.smooth[b * 2 + c], &fl = st.floorv[b * 2 + c], &g = st.gain[b * 2 + c];
                    sm = sm < 0 ? float(mag) : float(0.85 * sm + 0.15 * mag);
                    fl = fl < 0 ? sm : std::min(sm, float(fl * 1.003 + 1e-7));
                    double gn = std::clamp((mag - k * fl) / std::max(mag, 1e-9), minGain, 1.0);
                    g = float(0.6 * g + 0.4 * gn);
                    X[b] *= g;
                    if (b > 0 && b < N / 2) X[N - b] = std::conj(X[b]);
                }
                fft(X, true);
                for (size_t i = 0; i < N; ++i) st.ola[i * 2 + c] += float(X[i].real() * st.win[i] * norm);
            }
            done.insert(done.end(), st.ola.begin(), st.ola.begin() + HOP * 2);
            st.ola.erase(st.ola.begin(), st.ola.begin() + HOP * 2);
            st.ola.resize(N * 2, 0);
            pos += HOP;
        }
        st.in.assign(pending.begin() + pos * 2, pending.end());
        std::copy(done.begin(), done.begin() + x.size(), x.begin());
        st.out.assign(done.begin() + x.size(), done.end());
    } else if (t == "stereo_width") {
        float w = float(v("width") / 100);
        each([&](float &l, float &r, size_t) {
            float m = (l + r) * 0.5f, s = (l - r) * 0.5f * w;
            l = m + s, r = m - s;
        });
    } else if (t == "fill_left") each([](float &l, float &r, size_t) { r = l; });
    else if (t == "fill_right") each([](float &l, float &r, size_t) { l = r; });
}

// ------------------------------------------------------------------ Montaje Studio (port of render/studio_fx.py)
static Biquad flat() { return Biquad{}; }

static void runCas(FxState &st, const std::string &key, Buf &x, std::vector<Biquad> secs) {
    auto &c = st.cas[key];
    c.set(std::move(secs));
    c.run(x);
}

// Per-chunk gain computer for the compressor and the voice strip: target dB per 32 samples, smoothed.
static std::vector<float> compGains(const Buf &detect, FxState &st, const std::string &k, int sr, double thr, double ratio,
                                    double knee, double attack, double release, double &maxGr) {
    size_t n = detect.size() / 2;
    std::vector<float> g(n, 1.0f);
    if (!n) return g;
    size_t count = std::max<size_t>(1, n / 32);
    double dt = double(n) / count / sr, atk = std::exp(-dt / (std::max(0.05, attack) / 1000)), rel = std::exp(-dt / (std::max(5.0, release) / 1000));
    double gv = st.num.count(k + "g") ? st.num[k + "g"] : 0.0;
    std::vector<double> gains(count), centers(count);
    double slope = 1 - 1 / std::max(ratio, 1.0);
    maxGr = 0;
    for (size_t c = 0; c < count; ++c) {
        size_t a = c * n / count, b = (c + 1) * n / count;
        float peak = 0;
        for (size_t i = a; i < b; ++i) peak = std::max({peak, std::abs(detect[i * 2]), std::abs(detect[i * 2 + 1])});
        double lv = 20 * std::log10(std::max(1e-6, double(peak))), over = lv - thr, t;
        if (over <= -knee / 2) t = 0;
        else if (knee > 0 && std::abs(over) < knee / 2) t = -slope * (over + knee / 2) * (over + knee / 2) / (2 * knee);
        else t = -slope * over;
        gv = t + (gv - t) * (t < gv ? atk : rel);
        gains[c] = gv;
        centers[c] = (a + b) / 2.0;
        maxGr = std::max(maxGr, -gv);
    }
    double prev = st.num.count(k + "p") ? st.num[k + "p"] : gains[0];
    st.num[k + "g"] = gv;
    st.num[k + "p"] = gains.back();
    size_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        while (c < count && centers[c] < double(i)) ++c;
        double x0 = c == 0 ? -1 : centers[c - 1], y0 = c == 0 ? prev : gains[c - 1];
        double x1 = c < count ? centers[c] : centers.back(), y1 = c < count ? gains[c] : gains.back();
        double t = x1 > x0 ? (double(i) - x0) / (x1 - x0) : 1;
        g[i] = float(std::pow(10.0, (y0 + (y1 - y0) * std::clamp(t, 0.0, 1.0)) / 20));
    }
    return g;
}

static double coefMs(double ms, int sr) { return std::exp(-1.0 / std::max(1e-6, ms / 1000 * sr)); }

static void studio(const QString &t, Buf &x, const V &v, int sr, FxState &st) {
    size_t n = x.size() / 2;
    if (!n) return;
    if (t == "studio_eq") {
        std::vector<Biquad> s;
        double lc = v("lc_freq"), hc = v("hc_freq");
        s.push_back(lc > 20.5 ? design("hp", lc, 0, 0.707, sr) : flat());
        s.push_back(std::abs(v("lo_gain")) > 1e-3 ? design("low", v("lo_freq"), v("lo_gain"), 0.707, sr) : flat());
        s.push_back(std::abs(v("m1_gain")) > 1e-3 ? design("peak", v("m1_freq"), v("m1_gain"), v("m1_q"), sr) : flat());
        s.push_back(std::abs(v("m2_gain")) > 1e-3 ? design("peak", v("m2_freq"), v("m2_gain"), v("m2_q"), sr) : flat());
        s.push_back(std::abs(v("hi_gain")) > 1e-3 ? design("high", v("hi_freq"), v("hi_gain"), 0.707, sr) : flat());
        s.push_back(hc < 19900 ? design("lp", hc, 0, 0.707, sr) : flat());
        runCas(st, "eq", x, s);
        float g = float(dbToGain(v("output")));
        for (auto &s2 : x) s2 *= g;
    } else if (t == "studio_comp") {
        Buf detect = x;
        if (v("sc_hpf") > 21) runCas(st, "sc", detect, {design("hp", v("sc_hpf"), 0, 0.707, sr)});
        double gr;
        auto g = compGains(detect, st, "c", sr, v("threshold"), v("ratio"), v("knee"), v("attack"), v("release"), gr);
        float mk = float(dbToGain(v("makeup"))), mix = float(v("mix") / 100);
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) {
                float d = x[i * 2 + c];
                x[i * 2 + c] = d * (1 - mix) + d * g[i] * mk * mix;
            }
    } else if (t == "studio_reverb") {
        static const int primes[8] = {1031, 1153, 1279, 1381, 1499, 1621, 1741, 1867};
        double size = 0.35 + 1.3 * v("size") / 100;
        int L[8];
        std::string key;
        for (int i = 0; i < 8; ++i) L[i] = std::max(64, int(primes[i] * size * sr / 48000)), key += std::to_string(L[i]) + ",";
        key += std::to_string(sr);
        if (st.key != QString::fromStdString(key)) {
            st.key = QString::fromStdString(key);
            st.bufs.assign(8, {});
            for (int i = 0; i < 8; ++i) st.bufs[size_t(i)].assign(size_t(L[i]) + 4096, 0.0);
            st.pos = 0;
            st.vec["damp"].assign(8, 0.0);
            st.vec["pre"].clear();
        }
        double rt60 = std::max(0.1, v("decay"));
        double gains[8];
        for (int i = 0; i < 8; ++i) gains[i] = std::pow(10.0, -3.0 * L[i] / sr / rt60);
        double a = std::exp(-2 * M_PI * std::min(v("damping"), sr * 0.45) / sr);
        size_t pre = size_t(std::max(0.0, v("predelay")) / 1000 * sr);
        auto &ph = st.vec["pre"];
        if (ph.size() != pre) ph.assign(pre, 0.0);
        std::vector<double> in(n);
        for (size_t i = 0; i < n; ++i) in[i] = (x[i * 2] + x[i * 2 + 1]) * 0.5;
        if (pre) {  // simple FIFO delay
            std::vector<double> joined = ph;
            joined.insert(joined.end(), in.begin(), in.end());
            for (size_t i = 0; i < n; ++i) in[i] = joined[i];
            ph.assign(joined.end() - long(pre), joined.end());
        }
        auto &damp = st.vec["damp"];
        static double H[8][8];
        static bool init = false;
        if (!init) {
            for (int i = 0; i < 8; ++i)
                for (int j = 0; j < 8; ++j) H[i][j] = (__builtin_popcount(unsigned(i & j)) % 2 == 0 ? 1.0 : -1.0) / std::sqrt(8.0);
            init = true;
        }
        std::vector<double> wl(n), wr(n);
        for (size_t s = 0; s < n; ++s) {
            double lines[8];
            for (int i = 0; i < 8; ++i) {
                auto &b = st.bufs[size_t(i)];
                double r = b[(st.pos + b.size() - size_t(L[i])) % b.size()];
                damp[size_t(i)] = (1 - a) * r + a * damp[size_t(i)];
                lines[i] = damp[size_t(i)];
            }
            for (int i = 0; i < 8; ++i) {
                double fb = 0;
                for (int j = 0; j < 8; ++j) fb += H[i][j] * lines[j];
                auto &b = st.bufs[size_t(i)];
                b[st.pos % b.size()] = fb * gains[i] + in[s] * 0.35;
            }
            wl[s] = lines[0] + lines[2] + lines[4] + lines[6];
            wr[s] = lines[1] + lines[3] + lines[5] + lines[7];
            ++st.pos;
        }
        double width = v("width") / 100;
        Buf wet(n * 2);
        for (size_t i = 0; i < n; ++i) {
            double mid = (wl[i] + wr[i]) / 2, side = (wl[i] - wr[i]) / 2 * width;
            wet[i * 2] = float(mid + side);
            wet[i * 2 + 1] = float(mid - side);
        }
        if (v("low_cut") > 21) runCas(st, "lc", wet, {design("hp", v("low_cut"), 0, 0.707, sr)});
        float mix = float(v("mix") / 100);
        for (size_t i = 0; i < n * 2; ++i) x[i] = x[i] * (1 - mix) + wet[i] * mix * 0.6f;
    } else if (t == "studio_saturator") {
        double drive = dbToGain(v("drive")), bias = 0.25 * v("character") / 100, tb = std::tanh(bias);
        auto &prev = st.vec["prev"];
        if (prev.size() != 2) prev.assign(2, bias);
        Buf y(x.size());
        auto F = [](double z) { z = std::clamp(z, -20.0, 20.0); return std::log(std::cosh(z)); };
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) {
                double a = x[i * 2 + c] * drive + bias, b = prev[size_t(c)];
                double d = a - b;
                double o = std::abs(d) < 1e-5 ? std::tanh((a + b) / 2) : (F(a) - F(b)) / d;  // antiderivative anti-aliasing
                prev[size_t(c)] = a;
                y[i * 2 + c] = float(drive > 1 ? (o - tb) / std::max(1e-3, std::tanh(drive)) : o - tb);
            }
        runCas(st, "dc", y, {design("hp1", 15, 0, 0.7, sr)});
        double tone = v("tone");
        if (std::abs(tone) > 0.05) runCas(st, "tilt", y, {design("low", 1000, -tone, 0.5, sr), design("high", 1000, tone, 0.5, sr)});
        float out = float(dbToGain(v("output"))), mix = float(v("mix") / 100);
        for (size_t i = 0; i < x.size(); ++i) x[i] = x[i] * (1 - mix) + y[i] * out * mix;
    } else if (t == "studio_limiter") {
        double ceiling = dbToGain(v("ceiling")), gin = dbToGain(v("gain"));
        size_t look = size_t(std::lround(1.5 / 1000 * sr));
        auto &need = st.vec["need"];
        auto &sig = st.vec["sig"];
        if (need.size() != look) need.assign(look, 1.0);
        if (sig.size() != look * 2) sig.assign(look * 2, 0.0);
        std::vector<double> win = need;
        std::vector<double> xs(n * 2);
        for (size_t i = 0; i < n; ++i) {
            double l = x[i * 2] * gin, r = x[i * 2 + 1] * gin;
            xs[i * 2] = l, xs[i * 2 + 1] = r;
            win.push_back(std::min(1.0, ceiling / std::max(1e-9, std::max(std::abs(l), std::abs(r)))));
        }
        need.assign(win.end() - long(look), win.end());
        double a = std::exp(-1 / (std::max(1.0, v("release")) / 1000 * sr));
        double &rel = st.num["rel"];
        if (!st.num.count("relset")) rel = 1.0, st.num["relset"] = 1;
        // Lowest gain needed in the next `look` samples (a sliding minimum), smoothed on release.
        std::vector<double> sigAll = sig;
        sigAll.insert(sigAll.end(), xs.begin(), xs.end());
        for (size_t i = 0; i < n; ++i) {
            double held = 1.0;
            for (size_t k = i; k <= i + look && k < win.size(); ++k) held = std::min(held, win[k]);
            rel = (1 - a) * held + a * rel;
            double g = std::min(held, rel);
            for (int c = 0; c < 2; ++c) x[i * 2 + c] = float(std::clamp(sigAll[i * 2 + size_t(c)] * g, -ceiling, ceiling));
        }
        sig.assign(sigAll.end() - long(look * 2), sigAll.end());
    } else if (t == "studio_delay") {
        size_t dl = std::max<size_t>(1, size_t(v("time_l") / 1000 * sr)), dr = std::max<size_t>(1, size_t(v("time_r") / 1000 * sr));
        size_t size = std::max(dl, dr) + 8192;
        if (st.bufs.size() != 2 || st.bufs[0].size() != size) {
            st.bufs.assign(2, std::vector<double>(size, 0.0));
            st.pos = 0;
        }
        double fb = std::min(0.95, v("feedback") / 100);
        bool pp = v("pingpong") > 0.5;
        auto &cas = st.cas["fbf"];
        cas.set({design("hp", v("low_cut"), 0, 0.707, sr), design("lp", v("high_cut"), 0, 0.707, sr)});
        float mix = float(v("mix") / 100);
        for (size_t i = 0; i < n; ++i) {
            Buf tap{float(st.bufs[0][(st.pos + size - dl) % size]), float(st.bufs[1][(st.pos + size - dr) % size])};
            cas.run(tap);
            double inL = x[i * 2], inR = x[i * 2 + 1];
            if (pp) inL = (inL + inR) * 0.5, inR = 0;
            st.bufs[0][st.pos % size] = inL + (pp ? tap[1] : tap[0]) * fb;
            st.bufs[1][st.pos % size] = inR + (pp ? tap[0] : tap[1]) * fb;
            x[i * 2] = x[i * 2] * (1 - mix) + tap[0] * mix;
            x[i * 2 + 1] = x[i * 2 + 1] * (1 - mix) + tap[1] * mix;
            ++st.pos;
        }
    } else if (t == "studio_chorus") {
        int voices = std::max(1, int(std::lround(v("voices"))));
        double rate = v("rate"), depth = v("depth") / 1000 * sr, base = v("delay") / 1000 * sr;
        size_t L = size_t(base + depth + 4) + 2;
        if (st.line.size() != L * 2) st.line.assign(L * 2, 0), st.pos = 0;
        double spread = v("width") / 100, norm = std::sqrt(2.0) / std::sqrt(double(voices));
        float mix = float(v("mix") / 100);
        for (size_t i = 0; i < n; ++i) {
            st.line[st.pos * 2] = x[i * 2];
            st.line[st.pos * 2 + 1] = x[i * 2 + 1];
            double ol = 0, orr = 0;
            for (int k = 0; k < voices; ++k) {
                double ph = st.phase + double(k) / voices;
                double d = base + depth * 0.5 * (1 + std::sin(2 * M_PI * ph));
                double mono = (readLine(st.line, st.pos, d, 0) + readLine(st.line, st.pos, d, 1)) * 0.5;
                double pan = voices > 1 ? (double(k) / (voices - 1) - 0.5) * 2 * spread : 0.0;
                ol += mono * std::cos((pan + 1) * M_PI / 4);
                orr += mono * std::sin((pan + 1) * M_PI / 4);
            }
            st.phase = std::fmod(st.phase + rate / sr, 1.0);
            x[i * 2] = float(x[i * 2] * (1 - mix) + ol * norm * mix);
            x[i * 2 + 1] = float(x[i * 2 + 1] * (1 - mix) + orr * norm * mix);
            st.pos = (st.pos + 1) % L;
        }
    } else if (t == "studio_voice") {
        if (v("hpf") > 21) runCas(st, "hp", x, {design("hp", v("hpf"), 0, 0.707, sr)});
        double amount = v("deess") / 100;
        if (amount > 0) {
            Buf band = x;
            runCas(st, "ess", band, {design("hp", 5000, 0, 0.707, sr), design("lp", 10000, 0, 0.707, sr)});
            double c5 = coefMs(5, sr);
            double &ze = st.num["essenv"], &zf = st.num["fullenv"];
            for (size_t a0 = 0; a0 < n; a0 += 128) {
                size_t b0 = std::min(n, a0 + 128);
                double depth = 0;
                for (size_t i = a0; i < b0; ++i) {
                    double e = std::max(std::abs(band[i * 2]), std::abs(band[i * 2 + 1]));
                    double f = std::max(std::abs(x[i * 2]), std::abs(x[i * 2 + 1]));
                    ze = (1 - c5) * e + c5 * ze;
                    zf = (1 - c5) * f + c5 * zf;
                    double ratioDb = 20 * std::log10((ze + 1e-9) / (zf + 1e-9));
                    depth = std::max(depth, std::clamp((ratioDb + 12) * amount * 1.5, 0.0, 12 * amount));
                }
                Buf part(x.begin() + long(a0 * 2), x.begin() + long(b0 * 2));
                runCas(st, "deshelf", part, {design("high", 5500, -depth, 0.6, sr)});
                std::copy(part.begin(), part.end(), x.begin() + long(a0 * 2));
            }
        }
        std::vector<Biquad> tone;
        if (std::abs(v("warmth")) > 0.05) tone.push_back(design("low", 220, v("warmth"), 0.7, sr));
        if (std::abs(v("presence")) > 0.05) tone.push_back(design("peak", 3500, v("presence"), 0.9, sr));
        if (!tone.empty()) runCas(st, "tone", x, tone);
        double comp = v("compress") / 100;
        if (comp > 0) {
            double gr;
            auto g = compGains(x, st, "v", sr, -10 - 20 * comp, 1.5 + 4.5 * comp, 6.0, 5.0, 120.0, gr);
            float mk = float(dbToGain(8 * comp));
            for (size_t i = 0; i < n; ++i) x[i * 2] *= g[i] * mk, x[i * 2 + 1] *= g[i] * mk;
        }
        float out = float(dbToGain(v("output")));
        for (auto &s2 : x) s2 *= out;
    } else if (t == "studio_gate") {
        double thr = v("threshold"), floor = dbToGain(-v("range"));
        Buf detect = x;
        if (v("sc_hpf") > 21) runCas(st, "sc", detect, {design("hp", v("sc_hpf"), 0, 0.707, sr)});
        size_t count = std::max<size_t>(1, n / 32);
        double dt = double(n) / count / sr;
        double atk = std::exp(-dt / std::max(1e-4, v("attack") / 1000)), rel = std::exp(-dt / std::max(1e-4, v("release") / 1000));
        double holdChunks = v("hold") / 1000 / dt;
        double g = st.num.count("g") ? st.num["g"] : floor, held = st.num["held"];
        bool open = st.num["open"] > 0.5;
        std::vector<double> gains(count), centers(count);
        for (size_t c = 0; c < count; ++c) {
            size_t a0 = c * n / count, b0 = (c + 1) * n / count;
            float peak = 0;
            for (size_t i = a0; i < b0; ++i) peak = std::max({peak, std::abs(detect[i * 2]), std::abs(detect[i * 2 + 1])});
            double lv = 20 * std::log10(std::max(1e-9, double(peak)));
            if (lv >= thr) open = true, held = holdChunks;
            else if (lv < thr - 4) {
                held -= 1;
                if (held <= 0) open = false;
            }
            double target = open ? 1.0 : floor;
            g = target + (g - target) * (target > g ? atk : rel);
            gains[c] = g;
            centers[c] = (a0 + b0) / 2.0;
        }
        double prev = st.num.count("prev") ? st.num["prev"] : gains[0];
        st.num["g"] = g, st.num["held"] = held, st.num["open"] = open ? 1 : 0, st.num["prev"] = gains.back();
        size_t c = 0;
        for (size_t i = 0; i < n; ++i) {
            while (c < count && centers[c] < double(i)) ++c;
            double x0 = c == 0 ? -1 : centers[c - 1], y0 = c == 0 ? prev : gains[c - 1];
            double x1 = c < count ? centers[c] : centers.back(), y1 = c < count ? gains[c] : gains.back();
            double tt = x1 > x0 ? (double(i) - x0) / (x1 - x0) : 1;
            float gg = float(y0 + (y1 - y0) * std::clamp(tt, 0.0, 1.0));
            x[i * 2] *= gg, x[i * 2 + 1] *= gg;
        }
    } else if (t == "studio_imager") {
        double xo = v("crossover");
        Buf low = x, high = x;
        runCas(st, "lo", low, {design("lp", xo, 0, 0.7071, sr), design("lp", xo, 0, 0.7071, sr)});
        runCas(st, "hi", high, {design("hp", xo, 0, 0.7071, sr), design("hp", xo, 0, 0.7071, sr)});
        bool monoBass = v("mono_bass") > 0.5;
        double wl = monoBass ? 0.0 : v("width_low") / 100, wh = v("width_high") / 100, bal = v("balance") / 100;
        bool passthrough = !monoBass && std::abs(wl - 1) < 1e-9 && std::abs(wh - 1) < 1e-9;
        for (size_t i = 0; i < n; ++i) {
            double l, r;
            if (passthrough) {
                l = low[i * 2] + high[i * 2], r = low[i * 2 + 1] + high[i * 2 + 1];
            } else {
                double ml = (low[i * 2] + low[i * 2 + 1]) / 2, sl = (low[i * 2] - low[i * 2 + 1]) / 2 * wl;
                double mh = (high[i * 2] + high[i * 2 + 1]) / 2, sh = (high[i * 2] - high[i * 2 + 1]) / 2 * wh;
                l = ml + sl + mh + sh, r = ml - sl + mh - sh;
            }
            x[i * 2] = float(l * std::min(1.0, 1 - bal));
            x[i * 2 + 1] = float(r * std::min(1.0, 1 + bal));
        }
    } else if (t == "studio_transient") {
        double cf = coefMs(1.0, sr), cs = coefMs(40.0, sr), ct = coefMs(300.0, sr);
        double &zf = st.num["fast"], &zs = st.num["slow"], &zt = st.num["tail"];
        double ka = v("attack") / 100 * 12, ks = v("sustain") / 100 * 12;
        float out = float(dbToGain(v("output"))), mix = float(v("mix") / 100);
        for (size_t i = 0; i < n; ++i) {
            double lv = std::max(std::abs(x[i * 2]), std::abs(x[i * 2 + 1]));
            zf = (1 - cf) * lv + cf * zf;
            zs = (1 - cs) * lv + cs * zs;
            zt = (1 - ct) * lv + ct * zt;
            double att = std::clamp((zf - zs) / (zf + 1e-6), 0.0, 1.0);
            double sus = -std::clamp((zs - zt) / (zs + 1e-6), -1.0, 0.0);
            double gdb = att * ka + (1 - att) * sus * ks;
            float g = float(std::pow(10.0, gdb / 20)) * out;
            for (int c = 0; c < 2; ++c) x[i * 2 + c] = x[i * 2 + c] * (1 - mix) + x[i * 2 + c] * g * mix;
        }
    }
}

bool hasAudioEffect(const QString &t) {
    static const QStringList known{"gain", "eq3", "highpass", "lowpass", "compressor", "limiter", "delay", "reverb",
                                   "swap_channels", "invert_polarity", "mono", "bandpass", "notch", "low_shelf",
                                   "high_shelf", "eq10", "telephone", "gate", "leveler", "deesser", "denoise", "dehum",
                                   "dc_remove", "chorus", "flanger", "phaser", "tremolo", "vibrato", "autopan", "ringmod",
                                   "overdrive", "bitcrush", "exciter", "ping_pong", "pitch_shift", "stereo_width",
                                   "fill_left", "fill_right", "studio_eq", "studio_comp", "studio_reverb",
                                   "studio_saturator", "studio_limiter", "studio_delay", "studio_chorus", "studio_voice",
                                   "studio_gate", "studio_imager", "studio_transient"};
    return known.contains(t);
}

void transitionGains(const QString &kind, double p, float &ga, float &gb) {
    p = std::clamp(p, 0.0, 1.0);
    if (kind == "constant_gain") ga = float(1 - p), gb = float(p);
    else if (kind == "exponential") ga = float(std::pow(1 - p, 3)), gb = float(p * p * p);
    else if (kind == "s_curve") {
        double s = p * p * (3 - 2 * p);
        ga = float(std::cos(s * M_PI / 2)), gb = float(std::sin(s * M_PI / 2));
    } else if (kind == "logarithmic") ga = float(1 - p * p * p), gb = float(1 - std::pow(1 - p, 3));
    else if (kind == "dip_silence") {
        ga = float(std::pow(std::clamp(1 - 2 * p, 0.0, 1.0), 2));
        gb = float(std::pow(std::clamp(2 * p - 1, 0.0, 1.0), 2));
    } else ga = float(std::cos(p * M_PI / 2)), gb = float(std::sin(p * M_PI / 2));
}

// ------------------------------------------------------------------ engine
AudioEngine::AudioEngine(ProjectP project, std::shared_ptr<MediaPool> pool)
    : project_(std::move(project)), pool_(pool ? pool : std::make_shared<MediaPool>()) {}
AudioEngine::~AudioEngine() = default;
void AudioEngine::setProject(ProjectP p) { project_ = std::move(p); }
void AudioEngine::reset() {
    states_.clear();
    expected_.clear();
}
FxState &AudioEngine::state(const QString &key) {
    auto &p = states_[key];
    if (!p) p = std::make_unique<FxState>();
    return *p;
}
std::map<QString, std::pair<float, float>> AudioEngine::meters() const {
    QMutexLocker l(&meterLock_);
    return meters_;
}

Buf AudioEngine::applyChain(Buf x, const std::vector<EffectP> &effects, double frame, int sr, const QString &owner) {
    for (auto &e : effects) {
        auto d = e->def();
        if (!e->enabled || !d || d->fixed || !hasAudioEffect(e->type)) continue;
        V v = [&](const char *n) { return e->num(QString::fromLatin1(n), frame); };
        if (e->type.startsWith("studio_")) studio(e->type, x, v, sr, state(owner + "/" + e->id));
        else process(e->type, x, v, sr, state(owner + "/" + e->id));
    }
    return x;
}

static void readInto(MediaPool &pool, const MediaItem &m, int sr, long long start, long long count, Buf &data) {
    data.assign(size_t(std::max(0LL, count)) * 2, 0.0f);
    auto r = pool.audio(m.path, sr);
    if (!r || count <= 0) return;
    long long neg = std::max(0LL, -start);
    if (count > neg) {
        auto got = r->read(std::max(start, 0LL), count - neg);
        std::copy(got.begin(), got.end(), data.begin() + neg * 2);
    }
}

Buf AudioEngine::readSource(const Sequence &s, const Clip &c, double rel0, long long n, int depth) {
    const int sr = s.sampleRate;
    const double fps = s.fps();
    Buf out(size_t(n) * 2, 0.0f);
    auto media = project_->mediaById(c.mediaId);
    if (!media) return out;
    auto fetch = [&](long long a, long long count, Buf &data) {
        if (media->kind == "sequence") {
            auto nested = project_->sequenceById(media->sequenceId);
            if (!nested || depth >= MAX_NEST) {
                data.assign(size_t(count) * 2, 0);
                return;
            }
            data = mix(*nested, a, count, depth + 1);
        } else if (media->hasAudio) {
            readInto(*pool_, *media, sr, a, count, data);
        } else {
            data.assign(size_t(count) * 2, 0);
        }
    };
    if (!c.remap.empty()) {
        // A speed ramp: each output sample reads its own source position, like tape at varying speed.
        std::vector<double> pos(static_cast<size_t>(n));
        double lo = 1e300, hi = -1e300;
        for (long long i = 0; i < n; ++i) {
            pos[size_t(i)] = c.sourceFrame(rel0 + double(i) / sr * fps) / fps * sr;
            lo = std::min(lo, pos[size_t(i)]);
            hi = std::max(hi, pos[size_t(i)]);
        }
        long long a = (long long)std::floor(lo), count = (long long)std::ceil(hi) + 2 - a;
        Buf data;
        fetch(a, count, data);
        long long len = (long long)data.size() / 2;
        if (len < 2) return out;
        for (long long i = 0; i < n; ++i) {
            double p = pos[size_t(i)] - a;
            long long i0 = std::clamp((long long)std::floor(p), 0LL, len - 2);
            float f = float(std::clamp(p - i0, 0.0, 1.0));
            for (int ch = 0; ch < 2; ++ch) out[size_t(i) * 2 + ch] = data[size_t(i0) * 2 + ch] * (1 - f) + data[size_t(i0 + 1) * 2 + ch] * f;
        }
        return out;
    }
    double relEnd = rel0 + double(n) / sr * fps;
    double s0 = c.reverse ? c.sourceFrame(relEnd - 1) : c.sourceFrame(rel0);
    long long start = std::llround(s0 / fps * sr);
    long long count = std::max(1LL, (long long)std::ceil(n * c.speed));
    Buf data;
    fetch(start, count, data);
    if (c.reverse)
        for (long long i = 0; i < count / 2; ++i)
            for (int ch = 0; ch < 2; ++ch) std::swap(data[size_t(i) * 2 + ch], data[size_t(count - 1 - i) * 2 + ch]);
    if (count == n) return data;
    for (long long i = 0; i < n; ++i) {
        double p = double(i) * count / n;
        long long i0 = std::min((long long)p, count - 1), i1 = std::min(i0 + 1, count - 1);
        float f = float(p - i0);
        for (int ch = 0; ch < 2; ++ch) out[size_t(i) * 2 + ch] = data[size_t(i0) * 2 + ch] * (1 - f) + data[size_t(i1) * 2 + ch] * f;
    }
    return out;
}

static void pan(Buf &x, double p) {
    if (!p) return;
    p = std::clamp(p, -100.0, 100.0) / 100.0;
    float gl = float(std::min(1.0, 1 - p)), gr = float(std::min(1.0, 1 + p));
    for (size_t i = 0; i < x.size() / 2; ++i) x[i * 2] *= gl, x[i * 2 + 1] *= gr;
}

bool AudioEngine::clipAudio(const Sequence &s, const Track &t, const Clip &c, long long start, long long n, int depth,
                            Buf &x, long long &offset) {
    const int sr = s.sampleRate;
    const double fps = s.fps();
    long long firstF = c.start, lastF = c.end();
    struct Fade {
        const Transition *tr;
        std::pair<long long, long long> rng;
        bool a;
    };
    std::vector<Fade> fades;
    for (auto &tr : t.transitions) {
        auto rng = t.transitionRange(*tr);
        if (!rng) continue;
        if (tr->clipA == c.id) lastF = std::max(lastF, rng->second), fades.push_back({tr.get(), *rng, true});
        else if (tr->clipB == c.id) firstF = std::min(firstF, rng->first), fades.push_back({tr.get(), *rng, false});
    }
    long long c0 = std::llround(firstF * sr / fps), c1 = std::llround(lastF * sr / fps);
    long long a = std::max(start, c0), b = std::min(start + n, c1);
    if (b <= a) return false;
    long long count = b - a;
    double rel0 = a / double(sr) * fps - c.start;
    x = readSource(s, c, rel0, count, depth);
    x = applyChain(std::move(x), c.effects, rel0, sr, c.id);
    if (auto *vol = c.fixedC("volume"); vol && vol->enabled) {
        auto *p = vol->param("level");
        if (p && p->animated()) {
            for (long long i = 0; i < count; ++i) {
                double dbv = p->num(rel0 + double(i) / sr * fps);
                float g = dbv <= -96 ? 0.0f : float(std::pow(10.0, dbv / 20.0));
                x[size_t(i) * 2] *= g, x[size_t(i) * 2 + 1] *= g;
            }
        } else if (p) {
            float g = float(dbToGain(p->value.toDouble()));
            if (g != 1.0f)
                for (auto &v : x) v *= g;
        }
    }
    if (auto *pf = c.fixedC("pan"); pf && pf->enabled) pan(x, pf->num("pan", rel0));
    for (auto &f : fades) {
        for (long long i = 0; i < count; ++i) {
            double pos = double(a + i) / sr * fps;
            double p = (pos - f.rng.first) / std::max(1LL, f.rng.second - f.rng.first);
            float ga, gb;
            transitionGains(f.tr->type, p, ga, gb);
            float g = (f.tr->clipA.isEmpty() || f.tr->clipB.isEmpty()) ? (f.a ? ga : gb) : (f.a ? ga : gb);
            x[size_t(i) * 2] *= g, x[size_t(i) * 2 + 1] *= g;
        }
    }
    offset = a - start;
    return true;
}

Buf AudioEngine::mix(const Sequence &s, long long start, long long n, int depth) {
    Buf out(size_t(std::max(0LL, n)) * 2, 0.0f);
    if (n <= 0) return out;
    const int sr = s.sampleRate;
    double blockFrame = double(start) / sr * s.fps();
    if (depth == 0) {
        auto it = expected_.find(s.id);
        if (it == expected_.end() || it->second != start) reset();  // a jump: effect tails start over
        expected_[s.id] = start + n;
    }
    bool anySolo = std::any_of(s.audioTracks.begin(), s.audioTracks.end(), [](const TrackP &t) { return t->solo; });
    std::map<QString, std::pair<float, float>> meters;
    for (auto &t : s.audioTracks) {
        bool silent = t->muted || (anySolo && !t->solo);
        Buf buf(size_t(n) * 2, 0.0f);
        if (!silent) {
            for (auto &c : t->clips) {
                if (!c->enabled) continue;
                Buf x;
                long long off = 0;
                if (clipAudio(s, *t, *c, start, n, depth, x, off))
                    for (size_t i = 0; i < x.size() && off * 2 + i < buf.size(); ++i) buf[size_t(off) * 2 + i] += x[i];
            }
            buf = applyChain(std::move(buf), t->effects, blockFrame, sr, t->id);
            float g = float(dbToGain(t->volume.num(blockFrame)));
            if (g != 1.0f)
                for (auto &v : buf) v *= g;
            pan(buf, t->pan.num(blockFrame));
            for (size_t i = 0; i < out.size(); ++i) out[i] += buf[i];
        }
        if (depth == 0) {
            float l = 0, r = 0;
            for (size_t i = 0; i < buf.size() / 2; ++i) l = std::max(l, std::abs(buf[i * 2])), r = std::max(r, std::abs(buf[i * 2 + 1]));
            meters[t->id] = {l, r};
        }
    }
    out = applyChain(std::move(out), s.masterEffects, blockFrame, sr, "master" + s.id);
    float g = float(dbToGain(s.masterDb.num(blockFrame)));
    if (g != 1.0f)
        for (auto &v : out) v *= g;
    if (depth == 0) {
        float l = 0, r = 0;
        for (size_t i = 0; i < out.size() / 2; ++i) l = std::max(l, std::abs(out[i * 2])), r = std::max(r, std::abs(out[i * 2 + 1]));
        meters["master"] = {l, r};
        QMutexLocker lk(&meterLock_);
        meters_ = meters;
    }
    return out;
}

}  // namespace mj
