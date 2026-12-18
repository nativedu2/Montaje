// Playback: a render thread with a frame cache (keyed per timeline segment, so an edit only throws away the frames
// it touches) and the sound card clock driving the picture.
#pragma once
#include "core/Model.h"
#include "engine/AudioOut.h"
#include "render/Audio.h"
#include "render/Compositor.h"

#include <QImage>
#include <QObject>
#include <QTimer>
#include <condition_variable>
#include <list>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>

namespace mj {

class Player : public QObject {
    Q_OBJECT
public:
    explicit Player(QObject *parent = nullptr);
    ~Player() override;
    // A frozen copy of the project to play (the render threads never see the live, editable one).
    void setSource(ProjectP snapshot, const QString &sequenceId);
    void setScale(double s);
    double scale() const { return scale_; }
    void show(long long frame);  // paused: render and display this frame
    void play(double rate = 1.0, long long from = -1);
    void stop();
    bool playing() const { return playing_; }
    double rate() const { return rate_; }
    long long frame() const { return frame_; }
    void setLoop(bool on, long long a = 0, long long b = 0);
    // Renders [a, b) into the cache in the background (Premiere's "Render In to Out").
    void renderRange(long long a, long long b);
    std::set<long long> cachedFrames() const;  // for the green bar over the ruler
    std::map<QString, std::pair<float, float>> meters() const;
    void setMuted(bool m) { muted_ = m; }
    void clearCache();

signals:
    void frameShown(const QImage &img, long long frame);
    void positionChanged(long long frame);
    void stopped();
    void cacheChanged();
    void renderProgress(double p);

private:
    struct Snap {
        ProjectP project;
        SequenceP seq;
        std::vector<std::pair<long long, quint64>> segments;  // segment start, key
        quint64 key(long long frame) const;
    };
    void worker();
    void tick();
    QImage renderOne(const std::shared_ptr<Snap> &s, long long f, Renderer &r);
    QImage cached(quint64 key);
    void store(quint64 key, long long frame, const QImage &img);

    std::shared_ptr<Snap> snap_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::thread th_;
    bool quit_ = false;
    long long want_ = -1, ahead_ = -1, rangeA_ = -1, rangeB_ = -1;
    double scale_ = 0.5;
    quint64 gen_ = 0;
    // cache
    std::list<quint64> lru_;
    struct Entry {
        QImage img;
        long long frame;
        std::list<quint64>::iterator it;
    };
    std::unordered_map<quint64, Entry> cache_;
    size_t bytes_ = 0, maxBytes_ = size_t(1500) << 20;
    QImage last_;
    long long lastFrame_ = -1;
    // playback
    AudioOut out_;
    std::unique_ptr<AudioEngine> audio_;
    std::shared_ptr<Snap> audioSnap_;
    std::atomic<long long> audioPos_{0};
    std::atomic<bool> muted_{false};
    QTimer timer_;
    bool playing_ = false, loop_ = false;
    long long loopA_ = 0, loopB_ = 0;
    double rate_ = 1.0;
    long long startFrame_ = 0, frame_ = 0;
    qint64 startMs_ = 0;
    std::chrono::steady_clock::time_point wall0_;
};

}  // namespace mj
