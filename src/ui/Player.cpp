#include "Player.h"
#include "core/Edit.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <cmath>

namespace mj {

static quint64 hash64(const QByteArray &b) {
    QByteArray h = QCryptographicHash::hash(b, QCryptographicHash::Md5);
    quint64 v = 0;
    memcpy(&v, h.constData(), 8);
    return v;
}

quint64 Player::Snap::key(long long frame) const {
    // Last segment starting at or before the frame.
    auto it = std::upper_bound(segments.begin(), segments.end(), std::make_pair(frame, ~quint64(0)));
    quint64 seg = it == segments.begin() ? 0 : std::prev(it)->second;
    return seg * 1000003ULL ^ quint64(frame) * 0x9E3779B97F4A7C15ULL;
}

Player::Player(QObject *parent) : QObject(parent) {
    th_ = std::thread([this] { worker(); });
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(4);
    connect(&timer_, &QTimer::timeout, this, &Player::tick);
}

Player::~Player() {
    stop();
    {
        std::lock_guard<std::mutex> l(m_);
        quit_ = true;
    }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

void Player::setSource(ProjectP project, const QString &seqId) {
    auto s = std::make_shared<Snap>();
    s->project = project;
    s->seq = project ? project->sequenceById(seqId) : nullptr;
    if (s->seq) {
        // Segment keys: everything visible between two edit points (clips, transitions, nested sequences, settings).
        auto &seq = *s->seq;
        std::set<long long> pts{0};
        for (auto &t : seq.videoTracks)
            for (auto &c : t->clips) {
                pts.insert(c->start);
                pts.insert(c->end());
            }
        for (auto &t : seq.videoTracks)
            for (auto &tr : t->transitions)
                if (auto r = t->transitionRange(*tr)) pts.insert(r->first), pts.insert(r->second);
        QByteArray head = QString("%1x%2|%3/%4").arg(seq.width).arg(seq.height).arg(seq.fpsNum).arg(seq.fpsDen).toUtf8();
        std::vector<long long> v(pts.begin(), pts.end());
        for (size_t i = 0; i < v.size(); ++i) {
            long long a = v[i], b = i + 1 < v.size() ? v[i + 1] : a + 1;
            QJsonArray parts;
            for (auto &t : seq.videoTracks) {
                QJsonObject to;
                to["m"] = t->muted;
                QJsonArray cl;
                for (auto &c : t->clips)
                    if (c->start < b && c->end() > a) {
                        cl.append(c->toJson());
                        if (auto m = project->mediaById(c->mediaId); m && m->kind == "sequence")
                            if (auto n = project->sequenceById(m->sequenceId)) cl.append(n->toJson());
                    }
                to["c"] = cl;
                QJsonArray tl;
                for (auto &tr : t->transitions)
                    if (auto r = t->transitionRange(*tr); r && r->first < b && r->second > a) tl.append(tr->toJson());
                to["t"] = tl;
                parts.append(to);
            }
            s->segments.push_back({a, hash64(head + QJsonDocument(parts).toJson(QJsonDocument::Compact))});
        }
    }
    {
        std::lock_guard<std::mutex> l(m_);
        snap_ = s;
        ++gen_;
        if (rangeA_ >= 0) rangeA_ = rangeB_ = -1;
    }
    std::atomic_store(&audioSnap_, s);
    emit cacheChanged();
}

void Player::setScale(double s) {
    if (std::abs(s - scale_) < 1e-6) return;
    {
        std::lock_guard<std::mutex> l(m_);
        scale_ = s;
    }
    clearCache();
}

void Player::clearCache() {
    {
        std::lock_guard<std::mutex> l(m_);
        cache_.clear();
        lru_.clear();
        bytes_ = 0;
        ++gen_;
    }
    emit cacheChanged();
}

QImage Player::cached(quint64 key) {
    auto it = cache_.find(key);
    if (it == cache_.end()) return {};
    lru_.splice(lru_.begin(), lru_, it->second.it);
    return it->second.img;
}

void Player::store(quint64 key, long long frame, const QImage &img) {
    if (cache_.count(key)) return;
    lru_.push_front(key);
    cache_[key] = {img, frame, lru_.begin()};
    bytes_ += size_t(img.sizeInBytes());
    while (bytes_ > maxBytes_ && !lru_.empty()) {
        auto k = lru_.back();
        lru_.pop_back();
        bytes_ -= size_t(cache_[k].img.sizeInBytes());
        cache_.erase(k);
    }
}

std::set<long long> Player::cachedFrames() const {
    std::lock_guard<std::mutex> l(m_);
    std::set<long long> out;
    if (!snap_ || !snap_->seq) return out;
    for (auto &[k, e] : cache_)
        if (snap_->key(e.frame) == k) out.insert(e.frame);
    return out;
}

QImage Player::renderOne(const std::shared_ptr<Snap> &s, long long f, Renderer &r) {
    if (!s || !s->seq) return {};
    r.setProject(s->project);
    try {
        return r.render(*s->seq, f);
    } catch (const std::exception &) {
        QImage img(16, 9, QImage::Format_RGB888);
        img.fill(Qt::black);
        return img;
    }
}

void Player::worker() {
    Renderer r(nullptr, 0.5);
    std::unique_lock<std::mutex> l(m_);
    int rangeDone = 0;
    while (!quit_) {
        // Priority: the frame on screen, then a few frames ahead while playing, then a requested render range.
        long long f = -1;
        bool display = false;
        if (want_ >= 0) {
            f = want_;
            want_ = -1;
            display = true;
        } else if (ahead_ >= 0) {
            f = ahead_;
            ahead_ = -1;
        } else if (rangeA_ >= 0 && rangeA_ < rangeB_) {
            f = rangeA_++;
            if (rangeA_ >= rangeB_) rangeA_ = rangeB_ = -1;
        } else {
            cv_.wait(l);
            continue;
        }
        auto s = snap_;
        if (!s || !s->seq) continue;
        quint64 key = s->key(f);
        quint64 gen = gen_;
        QImage img = cached(key);
        if (img.isNull()) {
            r.setScale(scale_);
            l.unlock();
            img = renderOne(s, f, r);
            l.lock();
            if (gen == gen_ && !img.isNull()) store(key, f, img);
            if (!display && ++rangeDone % 6 == 0) QMetaObject::invokeMethod(this, "cacheChanged", Qt::QueuedConnection);
        }
        if (display && !img.isNull()) {
            QImage copy = img;
            QMetaObject::invokeMethod(
                this, [this, copy, f] {
                    last_ = copy;
                    lastFrame_ = f;
                    emit frameShown(copy, f);
                },
                Qt::QueuedConnection);
        }
    }
}

void Player::show(long long frame) {
    frame_ = frame;
    {
        std::lock_guard<std::mutex> l(m_);
        want_ = frame;
    }
    cv_.notify_all();
}

void Player::renderRange(long long a, long long b) {
    {
        std::lock_guard<std::mutex> l(m_);
        rangeA_ = a;
        rangeB_ = b;
    }
    cv_.notify_all();
}

void Player::setLoop(bool on, long long a, long long b) {
    loop_ = on;
    loopA_ = a;
    loopB_ = b;
}

std::map<QString, std::pair<float, float>> Player::meters() const {
    if (!playing_ || !audio_) return {};
    return audio_->meters();
}

void Player::play(double rate, long long from) {
    stop();
    auto s = std::atomic_load(&audioSnap_);
    if (!s || !s->seq) return;
    rate_ = rate;
    startFrame_ = from >= 0 ? from : frame_;
    frame_ = startFrame_;
    playing_ = true;
    wall0_ = std::chrono::steady_clock::now();
    const int sr = s->seq->sampleRate;
    const double fps = s->seq->fps();
    if (std::abs(rate - 1.0) < 1e-9) {
        audio_ = std::make_unique<AudioEngine>(s->project);
        audioPos_ = std::llround(startFrame_ * sr / fps);
        out_.start(sr, [this](float *buf, int n) {
            auto snap = std::atomic_load(&audioSnap_);
            if (!snap || !snap->seq || muted_) {
                std::fill(buf, buf + n * 2, 0.0f);
                audioPos_ += n;
                return;
            }
            audio_->setProject(snap->project);
            Buf b;
            try {
                b = audio_->mix(*snap->seq, audioPos_, n);
            } catch (...) {
                b.assign(size_t(n) * 2, 0.0f);
            }
            std::copy(b.begin(), b.begin() + std::min<size_t>(b.size(), size_t(n) * 2), buf);
            audioPos_ += n;
        });
    }
    timer_.start();
}

void Player::stop() {
    if (!playing_) return;
    playing_ = false;
    timer_.stop();
    out_.stop();
    audio_.reset();
    emit stopped();
}

void Player::tick() {
    auto s = std::atomic_load(&audioSnap_);
    if (!s || !s->seq) return stop();
    const double fps = s->seq->fps();
    double elapsed;
    if (out_.running()) elapsed = double(out_.played()) / out_.rate();
    else elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0_).count();
    long long f = startFrame_ + (long long)std::floor(elapsed * fps * rate_);
    long long end = loop_ ? loopB_ : std::max(s->seq->duration(), startFrame_ + 1);
    if (rate_ > 0 && f >= end) {
        if (loop_) {
            play(rate_, loopA_);
            return;
        }
        f = end - 1;
        frame_ = f;
        stop();
        show(f);
        emit positionChanged(f);
        return;
    }
    if (rate_ < 0 && f <= 0) {
        frame_ = 0;
        stop();
        show(0);
        emit positionChanged(0);
        return;
    }
    if (f == frame_ && lastFrame_ == f) return;
    frame_ = f;
    emit positionChanged(f);
    // Show it from the cache when ready, otherwise ask for it (and keep the old picture: frames drop, sound never).
    QImage img;
    {
        std::lock_guard<std::mutex> l(m_);
        img = cached(s->key(f));
        if (img.isNull()) want_ = f;
        long long next = f + (rate_ > 0 ? 1 : -1);
        for (int k = 0; k < 8; ++k, next += rate_ > 0 ? 1 : -1)
            if (next >= 0 && !cache_.count(s->key(next))) {
                ahead_ = next;
                break;
            }
    }
    cv_.notify_all();
    if (!img.isNull() && lastFrame_ != f) {
        last_ = img;
        lastFrame_ = f;
        emit frameShown(img, f);
    }
}

}  // namespace mj
