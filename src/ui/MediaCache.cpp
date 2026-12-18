#include "MediaCache.h"
#include "media/Media.h"
#include <QImageReader>
#include <QMetaObject>
#include <cmath>

namespace mj {

MediaCache &MediaCache::instance() {
    static MediaCache c;
    return c;
}

MediaCache::MediaCache() { th_ = std::thread([this] { loop(); }); }

MediaCache::~MediaCache() {
    {
        std::lock_guard<std::mutex> l(m_);
        quit_ = true;
    }
    cv_.notify_all();
    if (th_.joinable()) th_.join();
}

const std::vector<float> *MediaCache::peaks(const QString &path) {
    std::lock_guard<std::mutex> l(m_);
    auto it = peaks_.find(path);
    if (it != peaks_.end()) return it->get();
    QString key = "p:" + path;
    if (!pending_.contains(key)) {
        pending_.insert(key);
        jobs_.push_back({path, 0, true});
        cv_.notify_all();
    }
    return nullptr;
}

QImage MediaCache::thumb(const QString &path, double t) {
    QString key = QString("t:%1@%2").arg(path).arg(t, 0, 'f', 1);
    std::lock_guard<std::mutex> l(m_);
    auto it = thumbs_.find(key);
    if (it != thumbs_.end()) return *it;
    if (!pending_.contains(key)) {
        pending_.insert(key);
        jobs_.push_front({path, t, false});  // thumbnails first: they are quick and visible
        cv_.notify_all();
    }
    return {};
}

void MediaCache::loop() {
    std::unique_lock<std::mutex> l(m_);
    while (!quit_) {
        if (jobs_.empty()) {
            cv_.wait(l);
            continue;
        }
        Job j = jobs_.front();
        jobs_.pop_front();
        l.unlock();
        if (j.peaks) {
            auto v = std::make_shared<std::vector<float>>();
            AudioReader r(j.path, 8000);
            if (r.ok()) {
                const int per = 8000 / PEAKS_PER_SEC;
                for (long long pos = 0;; pos += 8000 * 5) {
                    auto b = r.read(pos, 8000 * 5);
                    bool any = false;
                    for (size_t i = 0; i + per * 2 <= b.size(); i += per * 2) {
                        float m = 0;
                        for (int k = 0; k < per * 2; ++k) m = std::max(m, std::abs(b[i + size_t(k)]));
                        v->push_back(std::min(1.0f, m));
                        any = any || m > 0;
                    }
                    if (!any || v->size() > size_t(PEAKS_PER_SEC) * 3600 * 4) break;
                }
                while (!v->empty() && v->back() == 0) v->pop_back();
            }
            l.lock();
            peaks_[j.path] = v;
        } else {
            QImage img;
            if (isImagePath(j.path)) {
                QImageReader rd(j.path);
                rd.setAutoTransform(true);
                QSize s = rd.size();
                if (s.isValid()) rd.setScaledSize(s.scaled(160, 90, Qt::KeepAspectRatio));
                img = rd.read();
            } else {
                try {
                    VideoReader vr(j.path);
                    if (vr.ok()) {
                        QImage f = vr.frameAt(j.t, std::min(1.0, 320.0 / std::max(1, vr.width())));
                        if (!f.isNull()) img = f.scaled(160, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    }
                } catch (...) {
                }
            }
            l.lock();
            thumbs_[QString("t:%1@%2").arg(j.path).arg(j.t, 0, 'f', 1)] = img.isNull() ? QImage(1, 1, QImage::Format_RGB32) : img;
        }
        QMetaObject::invokeMethod(this, "ready", Qt::QueuedConnection);
    }
}

}  // namespace mj
