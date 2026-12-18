// Background waveform peaks and thumbnails for the timeline and the project panel.
#pragma once
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace mj {

class MediaCache : public QObject {
    Q_OBJECT
public:
    static MediaCache &instance();
    ~MediaCache() override;
    static constexpr int PEAKS_PER_SEC = 100;
    // Peak magnitude (0..1, max of both channels) per 10 ms; empty until computed.
    const std::vector<float> *peaks(const QString &path);
    QImage thumb(const QString &path, double seconds = 0.0);  // ~160 px wide; null until ready

signals:
    void ready();

private:
    MediaCache();
    void loop();
    struct Job {
        QString path;
        double t;
        bool peaks;
    };
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    QHash<QString, std::shared_ptr<std::vector<float>>> peaks_;
    QHash<QString, QImage> thumbs_;
    QSet<QString> pending_;
    std::thread th_;
    bool quit_ = false;
};

}  // namespace mj
