// Media access through FFmpeg: probing, frame-accurate video reading, audio reading, stills.
#pragma once
#include "../core/Model.h"
#include "../render/Image.h"

#include <QHash>
#include <QMutex>
#include <QString>
#include <list>
#include <map>
#include <memory>

struct AVFormatContext;
struct AVCodecContext;
struct SwsContext;
struct SwrContext;
struct AVFrame;
struct AVPacket;

namespace mj {

bool isImagePath(const QString &path);
bool isMediaPath(const QString &path);
QStringList mediaFileFilter();
MediaP probe(const QString &path, const QString &bin = QString());  // throws std::runtime_error

class VideoReader {
public:
    explicit VideoReader(const QString &path);
    ~VideoReader();
    bool ok() const { return fmt_ != nullptr; }
    int width() const { return width_; }
    int height() const { return height_; }
    double fps() const { return fps_; }
    // RGBA8 frame (straight alpha) at `seconds`, scaled by `scale`. Null image on failure.
    QImage frameAt(double seconds, double scale = 1.0);

private:
    bool seek(long long index);
    AVFrame *decodeNext();
    long long indexOf(const AVFrame *f) const;
    QImage convert(const AVFrame *f, double scale);

    QString path_;
    AVFormatContext *fmt_ = nullptr;
    AVCodecContext *dec_ = nullptr;
    SwsContext *sws_ = nullptr;
    AVFrame *frame_ = nullptr;
    AVPacket *pkt_ = nullptr;
    int stream_ = -1, width_ = 0, height_ = 0;
    double fps_ = 25, tb_ = 0, offset_ = 0;
    long long lastIndex_ = -1000000000;
    bool eof_ = false;
    long long eofIndex_ = -1;
    QMutex lock_;
    std::list<std::pair<QString, QImage>> cache_;
    size_t cacheBytes_ = 0;
    QImage lastFrame_;
    double lastScale_ = 0;
};

class AudioReader {
public:
    AudioReader(const QString &path, int sampleRate);
    ~AudioReader();
    bool ok() const { return fmt_ != nullptr; }
    // Stereo float samples (interleaved L R), `n` frames from sample `start` of the file. Silence past the end.
    std::vector<float> read(long long start, long long n);

private:
    void seekTo(long long sample);
    bool decodeMore();

    AVFormatContext *fmt_ = nullptr;
    AVCodecContext *dec_ = nullptr;
    SwrContext *swr_ = nullptr;
    AVFrame *frame_ = nullptr;
    AVPacket *pkt_ = nullptr;
    int stream_ = -1, rate_ = 48000;
    double tb_ = 0, offset_ = 0;
    std::vector<float> buf_;  // interleaved stereo
    long long bufStart_ = 0;  // sample index of buf_[0]
    bool eof_ = false;
    QMutex lock_;
};

// One reader per file and use, shared by preview and export of the same thread.
class MediaPool {
public:
    std::shared_ptr<VideoReader> video(const QString &path);
    std::shared_ptr<AudioReader> audio(const QString &path, int rate);
    QImage image(const QString &path, double scale);
    void clear();

private:
    QMutex lock_;
    std::map<QString, std::shared_ptr<VideoReader>> videos_;
    std::map<QString, std::shared_ptr<AudioReader>> audios_;
    std::map<QString, QImage> images_;
};

}  // namespace mj
