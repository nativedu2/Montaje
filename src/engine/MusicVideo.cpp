#include "MusicVideo.h"
#include "../core/Edit.h"
#include "../media/Media.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>
#include <random>
#include <stdexcept>

namespace mj {

namespace {
constexpr int SR = 22050, N = 1024, HOP = 256;  // one onset value every 11.6 ms

void fft(std::vector<std::complex<float>> &a) {
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        float ang = float(-2 * M_PI / double(len));
        std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v, a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    size_t k = size_t(std::clamp(q, 0.0, 1.0) * double(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + long(k), v.end());
    return v[k];
}
}  // namespace

SongAnalysis analyseSong(const QString &path, const std::function<void(double)> &progress) {
    AudioReader reader(path, SR);
    if (!reader.ok()) throw std::runtime_error("No se pudo abrir el audio de la canción");
    // Whole song, mono.
    std::vector<float> mono;
    for (long long pos = 0;; pos += SR * 10) {
        auto buf = reader.read(pos, SR * 10);
        bool silentTail = true;
        for (size_t i = 0; i < buf.size() / 2; ++i) {
            float v = 0.5f * (buf[i * 2] + buf[i * 2 + 1]);
            mono.push_back(v);
            if (v != 0) silentTail = false;
        }
        if (silentTail || mono.size() > size_t(SR) * 60 * 30) break;  // reader pads silence past the end
        if (progress) progress(std::min(0.4, mono.size() / double(SR) / 600.0));
    }
    while (!mono.empty() && mono.back() == 0) mono.pop_back();
    SongAnalysis a;
    a.duration = double(mono.size()) / SR;
    {
        // Where the music really starts and ends: 50 ms windows 45 dB under the loudest one.
        const size_t W = SR / 20;
        std::vector<float> lv;
        float top = 0;
        for (size_t i = 0; i + W <= mono.size(); i += W) {
            double e = 0;
            for (size_t k = 0; k < W; ++k) e += double(mono[i + k]) * mono[i + k];
            lv.push_back(float(std::sqrt(e / W)));
            top = std::max(top, lv.back());
        }
        float th = top * 0.0056f;
        size_t f = 0, l = lv.empty() ? 0 : lv.size() - 1;
        while (f < lv.size() && lv[f] < th) ++f;
        while (l > f && lv[l] < th) --l;
        a.musicStart = double(f * W) / SR;
        a.musicEnd = std::min(a.duration, double((l + 1) * W) / SR);
    }
    if (a.duration < 2) throw std::runtime_error("La canción es demasiado corta o está vacía");

    // Onset strength: positive spectral flux of the log spectrum, emphasised on the lows (kick) and mids (snare).
    size_t frames = (mono.size() - N) / HOP + 1;
    std::vector<float> win(N);
    for (int i = 0; i < N; ++i) win[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
    std::vector<float> prev(N / 2, 0), onset(frames, 0), rms(frames, 0);
    std::vector<std::complex<float>> X(N);
    int maxBin = int(8000.0 * N / SR);
    for (size_t f = 0; f < frames; ++f) {
        double e = 0;
        for (int i = 0; i < N; ++i) {
            float s = mono[f * HOP + size_t(i)];
            X[size_t(i)] = s * win[size_t(i)];
            e += double(s) * s;
        }
        rms[f] = float(std::sqrt(e / N));
        fft(X);
        double flux = 0;
        for (int b = 1; b < maxBin; ++b) {
            float m = std::log1p(100.0f * std::abs(X[size_t(b)]));
            float d = m - prev[size_t(b)];
            if (d > 0) flux += d * (b < 12 ? 2.0 : 1.0);
            prev[size_t(b)] = m;
        }
        onset[f] = float(flux);
        if (progress && f % 2000 == 0) progress(0.4 + 0.3 * double(f) / frames);
    }
    // Remove the slow trend and normalise.
    {
        std::vector<float> o2(frames);
        const int W = 16;
        double acc = 0;
        std::vector<double> pre(frames + 1, 0);
        for (size_t i = 0; i < frames; ++i) pre[i + 1] = pre[i] + onset[i];
        for (size_t i = 0; i < frames; ++i) {
            size_t lo = i >= W ? i - W : 0, hi = std::min(frames, i + W + 1);
            double mean = (pre[hi] - pre[lo]) / double(hi - lo);
            o2[i] = float(std::max(0.0, onset[i] - mean));
            acc = std::max(acc, double(o2[i]));
        }
        for (auto &v : o2) v = float(v / std::max(acc, 1e-9));
        onset.swap(o2);
    }
    const double fpsOn = double(SR) / HOP;

    // Tempo: autocorrelation of the onset curve over 60–200 BPM, weighted towards ~120 BPM like most pop.
    int minLag = int(fpsOn * 60 / 200), maxLag = int(fpsOn * 60 / 60);
    size_t span = std::min(frames, size_t(fpsOn * 90));  // a minute and a half from the middle is plenty
    size_t s0 = frames > span ? (frames - span) / 2 : 0;
    double best = -1;
    int lag = int(fpsOn * 0.5);
    std::vector<double> ac(size_t(maxLag) + 2, 0);
    for (int L = minLag; L <= maxLag + 1; ++L) {
        double sum = 0;
        for (size_t i = s0; i + size_t(L) < s0 + span; ++i) sum += double(onset[i]) * onset[i + size_t(L)];
        ac[size_t(L)] = sum;
    }
    for (int L = minLag; L <= maxLag; ++L) {
        double bpm = 60 * fpsOn / L;
        double w = std::exp(-0.5 * std::pow(std::log2(bpm / 120.0) / 0.9, 2));
        // Harmonic support: the double period should also correlate.
        double score = (ac[size_t(L)] + 0.5 * (2 * L <= maxLag + 1 ? ac[size_t(2 * L)] : 0)) * w;
        if (score > best) best = score, lag = L;
    }
    // Parabolic refinement of the period.
    double period = lag;
    if (lag > minLag && lag < maxLag) {
        double y0 = ac[size_t(lag - 1)], y1 = ac[size_t(lag)], y2 = ac[size_t(lag + 1)], d = y0 - 2 * y1 + y2;
        if (std::abs(d) > 1e-12) period = lag + 0.5 * (y0 - y2) / d;
    }
    a.bpm = 60 * fpsOn / period;
    if (progress) progress(0.8);

    // Beat tracking by dynamic programming (Ellis 2007): beats on strong onsets, spaced close to the period.
    std::vector<double> score(frames, 0);
    std::vector<long> back(frames, -1);
    const double tight = 100;
    for (size_t t = 0; t < frames; ++t) {
        long lo = long(t) - long(std::round(2 * period)), hi = long(t) - long(std::round(period / 2));
        double bestPrev = 0;
        long arg = -1;
        for (long p = std::max(0L, lo); p <= hi; ++p) {
            double pen = std::log(double(long(t) - p) / period);
            double v = score[size_t(p)] - tight * pen * pen;
            if (arg < 0 || v > bestPrev) bestPrev = v, arg = p;
        }
        score[t] = onset[t] + (arg >= 0 ? bestPrev : 0);
        back[t] = arg;
    }
    // Start from the best-scoring frame within the last period.
    size_t last = frames - 1;
    double bs = -1e300;
    for (size_t t = frames > size_t(period) ? frames - size_t(period) : 0; t < frames; ++t)
        if (score[t] > bs) bs = score[t], last = t;
    std::vector<size_t> beatsF;
    for (long t = long(last); t >= 0; t = back[size_t(t)]) beatsF.push_back(size_t(t));
    std::reverse(beatsF.begin(), beatsF.end());
    // Fill the intro before the first tracked beat with the grid, so the clip can start at 0.
    while (!beatsF.empty() && double(beatsF.front()) - period > 0) beatsF.insert(beatsF.begin(), size_t(std::lround(double(beatsF.front()) - period)));
    for (auto f : beatsF) a.beats.push_back((double(f) * HOP + N / 2.0) / SR);

    // Loudness per beat, smoothed over two bars, mapped to 0..1 between the quiet and loud parts of this song.
    std::vector<double> e(a.beats.size(), 0);
    for (size_t i = 0; i < beatsF.size(); ++i) {
        size_t f0 = beatsF[i], f1 = i + 1 < beatsF.size() ? beatsF[i + 1] : std::min(frames, f0 + size_t(period));
        double acc = 0;
        for (size_t f = f0; f < f1; ++f) acc += rms[f];
        e[i] = acc / std::max<size_t>(1, f1 - f0);
    }
    std::vector<double> sm(e.size());
    for (size_t i = 0; i < e.size(); ++i) {
        size_t lo = i >= 4 ? i - 4 : 0, hi = std::min(e.size(), i + 5);
        sm[i] = std::accumulate(e.begin() + long(lo), e.begin() + long(hi), 0.0) / double(hi - lo);
    }
    double qlo = percentile(sm, 0.1), qhi = percentile(sm, 0.95);
    for (double v : sm) a.beatEnergy.push_back(std::clamp((v - qlo) / std::max(1e-9, qhi - qlo), 0.0, 1.0));

    // Bars: the phase (of 4) whose beats carry the strongest onsets.
    double ph[4] = {0, 0, 0, 0};
    for (size_t i = 0; i < beatsF.size(); ++i) ph[i % 4] += onset[beatsF[i]] + 2 * e[i];
    int phase = int(std::max_element(ph, ph + 4) - ph);
    for (size_t i = 0; i < a.beats.size(); ++i) a.downbeat.push_back(int(i % 4) == phase ? 1 : 0);

    // Loud sections: runs of at least two bars above 0.6.
    for (size_t i = 0; i < a.beats.size();) {
        if (a.beatEnergy[i] < 0.6) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < a.beats.size() && a.beatEnergy[j] >= 0.5) ++j;
        if (j - i >= 8) a.sections.push_back({a.beats[i], j < a.beats.size() ? a.beats[j] : a.duration});
        i = j;
    }
    if (progress) progress(1.0);
    return a;
}

SequenceP buildMusicVideo(Project &p, const QString &songId, const QStringList &scenes, const SongAnalysis &a,
                          const MusicVideoOptions &o, int width, int height, int fpsNum, int fpsDen) {
    auto song = p.mediaById(songId);
    if (!song || !song->hasAudio) throw std::runtime_error("La canción elegida no tiene audio");
    std::vector<MediaP> pool;
    for (auto &id : scenes)
        if (auto m = p.mediaById(id); m && (m->hasVideo || m->kind == "image" || m->kind == "sequence")) pool.push_back(m);
    if (pool.empty()) throw std::runtime_error("Elige al menos una escena con imagen");
    if (a.beats.size() < 2) throw std::runtime_error("No se encontró ritmo en la canción");

    auto s = std::make_shared<Sequence>(true);
    s->name = o.name;
    s->width = width, s->height = height, s->fpsNum = fpsNum, s->fpsDen = fpsDen;
    p.addSequence(s);
    p.activeSequence = s->id;
    const double fps = s->fps();
    double t0 = std::max(0.0, o.startOffset);
    double t1 = o.length > 0 ? std::min(a.duration, t0 + o.length) : a.duration;
    long long total = std::llround((t1 - t0) * fps);
    if (total < 2) throw std::runtime_error("El tramo de la canción es demasiado corto");

    // The song on A1.
    auto [sv, sa] = edit::makeClipsForMedia(p, *s, *song, 0, std::llround(t0 * fps), total);
    (void)sv;
    sa->linkId.clear();
    s->audioTracks[0]->clips.push_back(sa);
    s->audioTracks[0]->name = "Canción";

    // Cut points on the beat grid.
    struct Cut {
        long long frame;
        size_t beat;
    };
    std::vector<Cut> cuts{{0, 0}};
    size_t i = 0;
    while (i < a.beats.size() && a.beats[i] < t0 + 0.05) ++i;
    size_t first = i;
    if (i < a.beats.size()) cuts.push_back({std::llround((a.beats[i] - t0) * fps), i});
    while (i < a.beats.size()) {
        double e = a.beatEnergy[i];
        int k = std::max(1, o.beatsPerCut);
        if (o.adaptive) k = e > 0.75 ? std::max(1, k / 2) : e < 0.3 ? k * 2 : k;
        size_t j = i + size_t(k);
        // Long shots land on a bar line when one is near.
        if (k >= 4)
            for (size_t d = 0; d <= 1 && j + d < a.beats.size(); ++d)
                if (a.downbeat[j + d]) {
                    j += d;
                    break;
                }
        if (j >= a.beats.size() || a.beats[j] >= t1) break;
        long long f = std::llround((a.beats[j] - t0) * fps);
        if (f - cuts.back().frame >= std::max(4LL, std::llround(fps * 0.25))) cuts.push_back({f, j});
        i = j;
    }
    (void)first;
    if (cuts.size() > 1 && cuts[1].frame < std::llround(fps * 0.3)) cuts.erase(cuts.begin() + 1);  // no flash shot at the start
    cuts.push_back({total, a.beats.size()});

    std::mt19937 rng(o.seed);
    std::vector<long long> cursor(pool.size(), 0);
    std::vector<size_t> bag;
    size_t lastScene = size_t(-1), seqIdx = 0;
    auto nextScene = [&]() -> size_t {
        if (o.order != "random" || pool.size() == 1) return seqIdx++ % pool.size();
        if (bag.empty()) {
            bag.resize(pool.size());
            std::iota(bag.begin(), bag.end(), 0);
            std::shuffle(bag.begin(), bag.end(), rng);
            if (bag.back() == lastScene && bag.size() > 1) std::swap(bag.back(), bag.front());
        }
        size_t k = bag.back();
        bag.pop_back();
        return k;
    };
    auto track = s->videoTracks[0];
    std::vector<ClipP> placed;
    for (size_t c = 0; c + 1 < cuts.size(); ++c) {
        long long start = cuts[c].frame, dur = cuts[c + 1].frame - start;
        if (dur <= 0) continue;
        size_t k = nextScene();
        lastScene = k;
        auto &m = pool[k];
        long long len = edit::mediaLengthFrames(p, *s, m.get());
        long long srcIn = 0;
        double speed = 1.0;
        if (len < UNLIMITED) {
            if (len < dur) {
                speed = std::max(0.25, double(len) / double(dur));  // short scene: slow it down to fill the shot
                cursor[k] = 0;
            } else {
                if (cursor[k] + dur > len) cursor[k] = 0;
                srcIn = cursor[k];
                cursor[k] += dur;
            }
        }
        auto [v, au] = edit::makeClipsForMedia(p, *s, *m, start, srcIn, dur);
        (void)au;  // scenes are muted: the song is the soundtrack
        if (!v) continue;
        v->linkId.clear();
        v->speed = speed;
        if (o.beatZoom) {
            // A short push-in on each bar line inside the shot.
            auto &sc = v->fixed("motion").p("scale");
            double base = sc.value.toDouble(100.0);
            for (size_t b = cuts[c].beat; b < a.beats.size() && b < cuts[c + 1].beat; ++b) {
                if (!a.downbeat[b]) continue;
                long long rel = std::llround((a.beats[b] - t0) * fps) - start;
                if (rel < 0 || rel >= dur) continue;
                double amt = 1.03 + 0.05 * a.beatEnergy[b];
                sc.setKey(int(rel), base * amt, "linear");
                long long back = std::min(dur - 1, rel + std::max(3LL, std::llround(fps * 0.3)));
                if (back > rel) sc.setKey(int(back), base, "ease");
            }
            if (sc.animated()) {
                if (sc.keys.front().frame > 0) sc.setKey(0, base, "linear");
            }
        }
        track->clips.push_back(v);
        placed.push_back(v);
    }
    track->sort();
    track->name = "Escenas";

    for (size_t c = 1; c < placed.size(); ++c) {
        size_t b = std::min(cuts[c].beat, a.beats.size() - 1);
        bool drop = false;
        for (auto &sec : a.sections)
            if (std::abs(sec.first - a.beats[b]) < 0.05) drop = true;
        if (o.flashOnDrops && drop) {
            edit::addTransition(*s, placed[c]->id, "head", "flash", std::max(4LL, std::llround(fps * 0.33)), &p);
        } else if (o.transitions && a.beatEnergy[b] < 0.35) {
            long long d = std::min({std::llround(fps * 0.6), placed[c]->duration / 2, placed[c - 1]->duration / 2});
            if (d >= 4) edit::addTransition(*s, placed[c]->id, "head", "cross_dissolve", d, &p);
        }
    }
    // Markers on the loud sections, so they are easy to find.
    for (auto &sec : a.sections)
        if (sec.first >= t0 && sec.first < t1)
            edit::addMarker(*s, std::llround((sec.first - t0) * fps), "Parte fuerte", QString("%1 BPM").arg(a.bpm, 0, 'f', 1));
    s->normalize();
    return s;
}

}  // namespace mj
