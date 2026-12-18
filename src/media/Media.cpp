#include <QDir>
#include "Media.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <QFileInfo>
#include <QImageReader>
#include <QSet>
#include <cmath>
#include <stdexcept>

namespace mj {

static const QSet<QString> IMAGE_EXT{"png", "jpg", "jpeg", "tif", "tiff", "bmp", "webp", "gif"};
static const QSet<QString> VIDEO_EXT{"mp4", "mov", "mkv", "avi", "mxf",  "webm", "m4v", "mts", "m2ts",
                                     "ts",  "mpg", "mpeg", "wmv", "flv", "3gp", "ogv", "vob", "dv"};
static const QSet<QString> AUDIO_EXT{"wav", "mp3", "aac", "m4a", "flac", "ogg", "opus", "aif", "aiff", "wma"};

bool isImagePath(const QString &p) { return IMAGE_EXT.contains(QFileInfo(p).suffix().toLower()); }
bool isMediaPath(const QString &p) {
    auto e = QFileInfo(p).suffix().toLower();
    return IMAGE_EXT.contains(e) || VIDEO_EXT.contains(e) || AUDIO_EXT.contains(e);
}
QStringList mediaFileFilter() {
    QStringList pats;
    for (auto *set : {&VIDEO_EXT, &AUDIO_EXT, &IMAGE_EXT})
        for (auto &e : *set) pats << "*." + e;
    return {QString("Medios (%1)").arg(pats.join(' ')), "Todos los archivos (*)"};
}

static QByteArray local(const QString &p) { return p.toUtf8(); }  // FFmpeg takes UTF-8 paths on Windows too

static int bestVideo(AVFormatContext *f) {
    for (unsigned i = 0; i < f->nb_streams; ++i) {
        auto *s = f->streams[i];
        if (s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(s->disposition & AV_DISPOSITION_ATTACHED_PIC)) return int(i);
    }
    return -1;
}
static int bestAudio(AVFormatContext *f) {
    for (unsigned i = 0; i < f->nb_streams; ++i)
        if (f->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) return int(i);
    return -1;
}
static double streamFps(AVStream *s) {
    AVRational r = s->avg_frame_rate;
    if (!r.num || !r.den) r = s->r_frame_rate;
    if (!r.num || !r.den) return 25.0;
    return av_q2d(r);
}

MediaP probe(const QString &path, const QString &bin) {
    QFileInfo fi(path);
    auto m = std::make_shared<MediaItem>();
    m->path = QDir::toNativeSeparators(fi.absoluteFilePath());
    m->name = fi.fileName();
    m->bin = bin;
    if (isImagePath(path)) {
        QImageReader r(path);
        QSize sz = r.size();
        if (!sz.isValid()) {
            QImage img = r.read();
            if (img.isNull()) throw std::runtime_error(("No se pudo leer la imagen: " + path).toStdString());
            sz = img.size();
        }
        m->kind = "image";
        m->width = sz.width();
        m->height = sz.height();
        m->hasVideo = true;
        m->codec = fi.suffix().toLower();
        return m;
    }
    AVFormatContext *f = nullptr;
    if (avformat_open_input(&f, local(path).constData(), nullptr, nullptr) < 0)
        throw std::runtime_error(("No se pudo abrir: " + path).toStdString());
    avformat_find_stream_info(f, nullptr);
    int vs = bestVideo(f), as = bestAudio(f);
    if (vs < 0 && as < 0) {
        avformat_close_input(&f);
        throw std::runtime_error(("Sin pistas de vídeo ni audio: " + path).toStdString());
    }
    double duration = f->duration > 0 ? double(f->duration) / AV_TIME_BASE : 0.0;
    if (duration <= 0)
        for (int i : {vs, as})
            if (i >= 0 && f->streams[i]->duration > 0)
                duration = std::max(duration, f->streams[i]->duration * av_q2d(f->streams[i]->time_base));
    m->kind = vs >= 0 ? "video" : "audio";
    m->duration = duration;
    m->hasVideo = vs >= 0;
    m->hasAudio = as >= 0;
    if (vs >= 0) {
        auto *s = f->streams[vs];
        m->width = s->codecpar->width;
        m->height = s->codecpar->height;
        m->fps = streamFps(s);
        m->codec = avcodec_get_name(s->codecpar->codec_id);
    }
    if (as >= 0) {
        auto *s = f->streams[as];
        m->channels = s->codecpar->ch_layout.nb_channels;
        m->sampleRate = s->codecpar->sample_rate;
        if (vs < 0) m->codec = avcodec_get_name(s->codecpar->codec_id);
    }
    avformat_close_input(&f);
    return m;
}

static AVCodecContext *openDecoder(AVFormatContext *f, int stream) {
    auto *par = f->streams[stream]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    if (!codec) return nullptr;
    AVCodecContext *c = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(c, par);
    c->thread_count = 0;
    c->pkt_timebase = f->streams[stream]->time_base;
    if (avcodec_open2(c, codec, nullptr) < 0) {
        avcodec_free_context(&c);
        return nullptr;
    }
    return c;
}

// ------------------------------------------------------------------ VideoReader
static constexpr size_t CACHE_BYTES = 400u * 1024 * 1024;
static constexpr long long FORWARD_DECODE_LIMIT = 90;

VideoReader::VideoReader(const QString &path) : path_(path) {
    if (avformat_open_input(&fmt_, local(path).constData(), nullptr, nullptr) < 0) {
        fmt_ = nullptr;
        return;
    }
    avformat_find_stream_info(fmt_, nullptr);
    stream_ = bestVideo(fmt_);
    if (stream_ < 0 || !(dec_ = openDecoder(fmt_, stream_))) {
        avformat_close_input(&fmt_);
        fmt_ = nullptr;
        return;
    }
    auto *s = fmt_->streams[stream_];
    fps_ = streamFps(s);
    tb_ = av_q2d(s->time_base);
    offset_ = fmt_->start_time != AV_NOPTS_VALUE ? double(fmt_->start_time) / AV_TIME_BASE : 0.0;
    width_ = dec_->width;
    height_ = dec_->height;
    frame_ = av_frame_alloc();
    pkt_ = av_packet_alloc();
}

VideoReader::~VideoReader() {
    if (sws_) sws_freeContext(sws_);
    if (frame_) av_frame_free(&frame_);
    if (pkt_) av_packet_free(&pkt_);
    if (dec_) avcodec_free_context(&dec_);
    if (fmt_) avformat_close_input(&fmt_);
}

long long VideoReader::indexOf(const AVFrame *f) const {
    long long pts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    if (pts == AV_NOPTS_VALUE) return lastIndex_ + 1;
    return std::llround((pts * tb_ - offset_) * fps_);
}

bool VideoReader::seek(long long index) {
    double t = std::max(0.0, index / fps_) + offset_;
    long long ts = (long long)(t / tb_);
    avcodec_flush_buffers(dec_);
    eof_ = false;
    lastIndex_ = -1000000000;
    return av_seek_frame(fmt_, stream_, ts, AVSEEK_FLAG_BACKWARD) >= 0;
}

AVFrame *VideoReader::decodeNext() {
    while (true) {
        int r = avcodec_receive_frame(dec_, frame_);
        if (r == 0) return frame_;
        if (r == AVERROR_EOF) {
            eof_ = true;
            return nullptr;
        }
        if (eof_) return nullptr;
        r = av_read_frame(fmt_, pkt_);
        if (r < 0) {
            avcodec_send_packet(dec_, nullptr);
            eof_ = true;
            r = avcodec_receive_frame(dec_, frame_);
            if (r == 0) {
                eof_ = false;  // still draining
                return frame_;
            }
            return nullptr;
        }
        if (pkt_->stream_index == stream_) avcodec_send_packet(dec_, pkt_);
        av_packet_unref(pkt_);
    }
}

QImage VideoReader::convert(const AVFrame *f, double scale) {
    int w = std::max(2, int(std::lround(f->width * scale))), h = std::max(2, int(std::lround(f->height * scale)));
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    bool alpha = d && (d->flags & AV_PIX_FMT_FLAG_ALPHA);
    sws_ = sws_getCachedContext(sws_, f->width, f->height, AVPixelFormat(f->format), w, h, AV_PIX_FMT_RGBA,
                                SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws_) return {};
    // Decoders often leave the colour space unset: HD and larger is BT.709 by convention.
    int cs = f->colorspace;
    if (cs != AVCOL_SPC_BT709 && cs != AVCOL_SPC_BT470BG && cs != AVCOL_SPC_SMPTE170M && cs != AVCOL_SPC_BT2020_NCL)
        cs = f->height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    int fullIn = f->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
    sws_setColorspaceDetails(sws_, sws_getCoefficients(cs), fullIn, sws_getCoefficients(AVCOL_SPC_BT709), 1, 0, 1 << 16,
                             1 << 16);
    QImage img(w, h, QImage::Format_RGBA8888);
    uint8_t *dst[4] = {img.bits(), nullptr, nullptr, nullptr};
    int stride[4] = {int(img.bytesPerLine()), 0, 0, 0};
    sws_scale(sws_, f->data, f->linesize, 0, f->height, dst, stride);
    if (!alpha)
        for (int y = 0; y < h; ++y) {
            uint8_t *row = img.scanLine(y);
            for (int x = 0; x < w; ++x) row[x * 4 + 3] = 255;
        }
    return img;
}

QImage VideoReader::frameAt(double seconds, double scale) {
    QMutexLocker l(&lock_);
    if (!ok()) return {};
    long long n = std::max(0LL, (long long)std::floor(seconds * fps_ + 1e-3));
    if (eofIndex_ >= 0 && n > eofIndex_) n = eofIndex_;
    QString key = QString("%1@%2").arg(n).arg(scale, 0, 'f', 4);
    for (auto it = cache_.begin(); it != cache_.end(); ++it)
        if (it->first == key) {
            cache_.splice(cache_.begin(), cache_, it);
            return cache_.front().second;
        }
    if (n <= lastIndex_ || n > lastIndex_ + FORWARD_DECODE_LIMIT) seek(n);
    QImage best;
    long long bestIndex = -1;
    for (int guard = 0; guard < 2000; ++guard) {
        AVFrame *f = decodeNext();
        if (!f) {
            if (bestIndex < 0 && n > 0) {
                // Past the end, or a seek that landed after the frame: try a little earlier.
                if (eofIndex_ < 0) eofIndex_ = std::max(0LL, lastIndex_);
                if (!lastFrame_.isNull()) best = lastFrame_.scaled(lastFrame_.width() * scale / lastScale_,
                                                                   lastFrame_.height() * scale / lastScale_);
            }
            break;
        }
        long long idx = indexOf(f);
        lastIndex_ = idx;
        if (idx < n) {
            if (n - idx <= 2) {
                best = convert(f, scale);
                bestIndex = idx;
            }
            continue;
        }
        if (idx > n && bestIndex >= 0) {
            // We passed it: the previous frame is the one showing at n.
            break;
        }
        best = convert(f, scale);
        bestIndex = idx;
        break;
    }
    if (best.isNull()) return best;
    lastFrame_ = best;
    lastScale_ = scale;
    cache_.push_front({key, best});
    cacheBytes_ += best.sizeInBytes();
    while (cacheBytes_ > CACHE_BYTES && cache_.size() > 1) {
        cacheBytes_ -= cache_.back().second.sizeInBytes();
        cache_.pop_back();
    }
    return best;
}

// ------------------------------------------------------------------ AudioReader
AudioReader::AudioReader(const QString &path, int sampleRate) : rate_(sampleRate) {
    if (avformat_open_input(&fmt_, local(path).constData(), nullptr, nullptr) < 0) {
        fmt_ = nullptr;
        return;
    }
    avformat_find_stream_info(fmt_, nullptr);
    stream_ = bestAudio(fmt_);
    if (stream_ < 0 || !(dec_ = openDecoder(fmt_, stream_))) {
        avformat_close_input(&fmt_);
        fmt_ = nullptr;
        return;
    }
    tb_ = av_q2d(fmt_->streams[stream_]->time_base);
    offset_ = fmt_->start_time != AV_NOPTS_VALUE ? double(fmt_->start_time) / AV_TIME_BASE : 0.0;
    frame_ = av_frame_alloc();
    pkt_ = av_packet_alloc();
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    swr_alloc_set_opts2(&swr_, &stereo, AV_SAMPLE_FMT_FLT, rate_, &dec_->ch_layout, dec_->sample_fmt, dec_->sample_rate, 0,
                        nullptr);
    if (dec_->ch_layout.nb_channels == 1) {
        // A mono file plays on both sides at full level.
        av_opt_set_double(swr_, "center_mix_level", 1.0, 0);
    }
    swr_init(swr_);
}

AudioReader::~AudioReader() {
    if (swr_) swr_free(&swr_);
    if (frame_) av_frame_free(&frame_);
    if (pkt_) av_packet_free(&pkt_);
    if (dec_) avcodec_free_context(&dec_);
    if (fmt_) avformat_close_input(&fmt_);
}

void AudioReader::seekTo(long long sample) {
    double t = std::max(0.0, double(sample) / rate_ - 0.05) + offset_;
    av_seek_frame(fmt_, stream_, (long long)(t / tb_), AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(dec_);
    swr_init(swr_);
    buf_.clear();
    eof_ = false;
    bufStart_ = -1;  // set from the first decoded frame
}

bool AudioReader::decodeMore() {
    while (true) {
        int r = avcodec_receive_frame(dec_, frame_);
        if (r == 0) {
            if (bufStart_ < 0) {
                long long pts = frame_->best_effort_timestamp != AV_NOPTS_VALUE ? frame_->best_effort_timestamp : frame_->pts;
                bufStart_ = pts == AV_NOPTS_VALUE ? 0 : std::llround((pts * tb_ - offset_) * rate_);
            }
            int maxOut = swr_get_out_samples(swr_, frame_->nb_samples) + 32;
            std::vector<float> tmp(size_t(maxOut) * 2);
            uint8_t *out[1] = {reinterpret_cast<uint8_t *>(tmp.data())};
            int got = swr_convert(swr_, out, maxOut, const_cast<const uint8_t **>(frame_->extended_data), frame_->nb_samples);
            if (got > 0) buf_.insert(buf_.end(), tmp.begin(), tmp.begin() + size_t(got) * 2);
            return true;
        }
        if (r == AVERROR_EOF || eof_) {
            eof_ = true;
            return false;
        }
        r = av_read_frame(fmt_, pkt_);
        if (r < 0) {
            avcodec_send_packet(dec_, nullptr);
            eof_ = true;
            continue;
        }
        if (pkt_->stream_index == stream_) avcodec_send_packet(dec_, pkt_);
        av_packet_unref(pkt_);
    }
}

std::vector<float> AudioReader::read(long long start, long long n) {
    QMutexLocker l(&lock_);
    std::vector<float> out(size_t(std::max(0LL, n)) * 2, 0.0f);
    if (!ok() || n <= 0) return out;
    long long have = bufStart_ < 0 ? 0 : (long long)buf_.size() / 2;
    if (bufStart_ < 0 || start < bufStart_ || start > bufStart_ + have + rate_ * 2) seekTo(start);
    while (true) {
        have = (long long)buf_.size() / 2;
        if (bufStart_ >= 0 && bufStart_ + have >= start + n) break;
        if (!decodeMore()) break;
    }
    if (bufStart_ < 0) return out;
    have = (long long)buf_.size() / 2;
    for (long long i = 0; i < n; ++i) {
        long long j = start + i - bufStart_;
        if (j < 0 || j >= have) continue;
        out[size_t(i) * 2] = buf_[size_t(j) * 2];
        out[size_t(i) * 2 + 1] = buf_[size_t(j) * 2 + 1];
    }
    // Keep a little history for small backward reads; drop the rest.
    long long keepFrom = start + n - rate_ / 2 - bufStart_;
    if (keepFrom > rate_) {
        buf_.erase(buf_.begin(), buf_.begin() + size_t(keepFrom) * 2);
        bufStart_ += keepFrom;
    }
    return out;
}

// ------------------------------------------------------------------ MediaPool
std::shared_ptr<VideoReader> MediaPool::video(const QString &path) {
    QMutexLocker l(&lock_);
    auto &r = videos_[path];
    if (!r) r = std::make_shared<VideoReader>(path);
    return r->ok() ? r : nullptr;
}
std::shared_ptr<AudioReader> MediaPool::audio(const QString &path, int rate) {
    QMutexLocker l(&lock_);
    auto &r = audios_[path + "#" + QString::number(rate)];
    if (!r) r = std::make_shared<AudioReader>(path, rate);
    return r->ok() ? r : nullptr;
}
QImage MediaPool::image(const QString &path, double scale) {
    QMutexLocker l(&lock_);
    QString key = path + "@" + QString::number(scale, 'f', 4);
    auto it = images_.find(key);
    if (it != images_.end()) return it->second;
    QImageReader r(path);
    r.setAutoTransform(true);
    QImage img = r.read();
    if (img.isNull()) return img;
    img = img.convertToFormat(QImage::Format_RGBA8888);
    if (std::abs(scale - 1.0) > 1e-6)
        img = img.scaled(std::max(1, int(std::lround(img.width() * scale))), std::max(1, int(std::lround(img.height() * scale))),
                         Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (images_.size() > 64) images_.clear();
    images_[key] = img;
    return img;
}
void MediaPool::clear() {
    QMutexLocker l(&lock_);
    videos_.clear();
    audios_.clear();
    images_.clear();
}

}  // namespace mj
