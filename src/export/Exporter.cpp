#include "Exporter.h"
#include "../render/Audio.h"
#include "../render/Compositor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <cmath>
#include <map>
#include <mutex>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#ifdef _WIN32
#include <objbase.h>
#endif

namespace mj {

// Media Foundation encoders need COM on the calling thread (exports run on their own thread).
static void comInit() {
#ifdef _WIN32
    static thread_local bool done = false;
    if (!done) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        done = true;
    }
#endif
}

const std::vector<Preset> &allPresets() {
    static const std::vector<Preset> p = [] {
        std::vector<Preset> v;
        auto add = [&](Preset x) { v.push_back(x); };
        // Windows builds encode H.264/H.265 with Media Foundation (the graphics card's encoder when present);
        // Linux builds with libx264/libx265 when the system FFmpeg has them.
        // Phones and messaging apps (WhatsApp, Telegram, Instagram): H.264 Main, at most 1280 px, 30 fps, AAC 128 kb/s,
        // index at the start of the file.
        add({"movil", "MP4 para móvil y WhatsApp (H.264, 720p)", "mp4", "mp4", {"libx264", "libopenh264", "h264_mf"}, "yuv420p", {"aac"}, "av", 23, 128000});
        add({"h264", "H.264 MP4 (alta calidad)", "mp4", "mp4", {"libx264", "libopenh264", "h264_nvenc", "h264_mf", "h264_qsv", "h264_amf"}, "yuv420p", {"aac"}, "av", 18});
        add({"h264_fast", "H.264 MP4 (borrador rápido)", "mp4", "mp4", {"libx264", "libopenh264", "h264_mf", "h264_nvenc"}, "yuv420p", {"aac"}, "av", 24, 192000});
        add({"youtube_1080", "Web 1080p H.264", "mp4", "mp4", {"libx264", "libopenh264", "h264_nvenc", "h264_mf"}, "yuv420p", {"aac"}, "av", 20});
        add({"h265", "H.265/HEVC MP4", "mp4", "mp4", {"libx265", "hevc_nvenc", "hevc_mf", "hevc_qsv", "hevc_amf"}, "yuv420p", {"aac"}, "av", 22});
        add({"prores_422", "Apple ProRes 422 MOV", "mov", "mov", {"prores_ks"}, "yuv422p10le", {"pcm_s16le"}, "av", -1, 0, "2"});
        add({"prores_hq", "Apple ProRes 422 HQ MOV", "mov", "mov", {"prores_ks"}, "yuv422p10le", {"pcm_s16le"}, "av", -1, 0, "3"});
        add({"prores_4444", "Apple ProRes 4444 MOV", "mov", "mov", {"prores_ks"}, "yuv444p10le", {"pcm_s16le"}, "av", -1, 0, "4"});
        add({"dnxhr_hq", "DNxHR HQ MOV", "mov", "mov", {"dnxhd"}, "yuv422p", {"pcm_s16le"}, "av", -1, 0, "dnxhr_hq"});
        add({"dnxhr_sq", "DNxHR SQ MXF", "mxf", "mxf", {"dnxhd"}, "yuv422p", {"pcm_s16le"}, "av", -1, 0, "dnxhr_sq"});
        add({"vp9", "VP9 WebM", "webm", "webm", {"libvpx-vp9"}, "yuv420p", {"libopus", "libvorbis"}, "av", 30, 160000});
        add({"av1", "AV1 MP4", "mp4", "mp4", {"libsvtav1", "av1_nvenc", "av1_mf"}, "yuv420p", {"aac"}, "av", 30});
        add({"mpeg4", "MPEG-4 Part 2 MP4 (compatible)", "mp4", "mp4", {"mpeg4"}, "yuv420p", {"aac"}, "av"});
        add({"mpeg2", "MPEG-2", "mpg", "mpeg", {"mpeg2video"}, "yuv420p", {"mp2"}, "av", -1, 224000});
        add({"wav", "Solo audio WAV", "wav", "wav", {}, "", {"pcm_s16le"}, "audio"});
        add({"aac", "Solo audio AAC", "m4a", "ipod", {}, "", {"aac"}, "audio"});
        add({"mp3", "Solo audio MP3", "mp3", "mp3", {}, "", {"libmp3lame"}, "audio"});
        add({"flac", "Solo audio FLAC", "flac", "flac", {}, "", {"flac"}, "audio"});
        add({"ac3", "Solo audio AC-3 (Dolby Digital)", "ac3", "ac3", {}, "", {"ac3"}, "audio", -1, 640000});
        add({"png_seq", "Secuencia de imágenes PNG", "png", "", {}, "", {}, "images"});
        add({"jpg_seq", "Secuencia de imágenes JPEG", "jpg", "", {}, "", {}, "images"});
        add({"png_still", "Fotograma actual PNG", "png", "", {}, "", {}, "still"});
        return v;
    }();
    return p;
}

const Preset *presetByKey(const QString &key) {
    for (auto &p : allPresets())
        if (p.key == key) return &p;
    return nullptr;
}

// Hardware encoders are listed even without the hardware, so a tiny frame is really encoded once.
static bool encoderWorks(const QString &name) {
    av_log_set_level(AV_LOG_ERROR);
    comInit();
    static std::mutex m;
    static std::map<QString, bool> ok;
    std::lock_guard<std::mutex> l(m);
    auto it = ok.find(name);
    if (it != ok.end()) return it->second;
    bool good = false;
    const AVCodec *c = avcodec_find_encoder_by_name(name.toUtf8().constData());
    bool hw = name.endsWith("_nvenc") || name.endsWith("_mf") || name.endsWith("_qsv") || name.endsWith("_amf");
    if (c && c->type == AVMEDIA_TYPE_VIDEO && hw) {
        AVCodecContext *cc = avcodec_alloc_context3(c);
        cc->width = 256, cc->height = 256, cc->pix_fmt = AV_PIX_FMT_YUV420P;
        if (name.endsWith("_mf") || name.endsWith("_qsv")) cc->pix_fmt = AV_PIX_FMT_NV12;
        cc->time_base = {1, 25};
        cc->framerate = {25, 1};
        cc->bit_rate = 1000000;
        if (avcodec_open2(cc, c, nullptr) >= 0) {
            AVFrame *f = av_frame_alloc();
            f->format = cc->pix_fmt, f->width = 256, f->height = 256;
            if (av_frame_get_buffer(f, 0) >= 0) {
                av_frame_make_writable(f);
                for (int p = 0; p < 3 && f->data[p]; ++p) memset(f->data[p], 128, size_t(f->linesize[p]) * (p ? 128 : 256));
                f->pts = 0;
                good = avcodec_send_frame(cc, f) >= 0 && avcodec_send_frame(cc, nullptr) >= 0;
                AVPacket *pk = av_packet_alloc();
                while (good && avcodec_receive_packet(cc, pk) >= 0) av_packet_unref(pk);
                av_packet_free(&pk);
            }
            av_frame_free(&f);
        }
        avcodec_free_context(&cc);
    } else if (c) {
        good = true;
    }
    ok[name] = good;
    return good;
}

static QString pickEncoder(const QStringList &names) {
    for (auto &n : names)
        if (avcodec_find_encoder_by_name(n.toUtf8().constData()) && encoderWorks(n)) return n;
    return {};
}

std::vector<Preset> availablePresets() {
    std::vector<Preset> out;
    for (auto &p : allPresets()) {
        if (p.kind == "av" && pickEncoder(p.vcodecs).isEmpty()) continue;
        if ((p.kind == "av" || p.kind == "audio") && pickEncoder(p.acodecs).isEmpty()) continue;
        out.push_back(p);
    }
    return out;
}

std::pair<long long, long long> exportRange(const Sequence &s, const ExportSettings &e) {
    long long a = e.start ? *e.start : (s.inPoint ? *s.inPoint : 0);
    long long b = e.end ? *e.end : (s.outPoint ? *s.outPoint : s.duration());
    a = std::max(0LL, a);
    return {a, std::max(a, b)};
}

static QString averr(int e) {
    char buf[256];
    av_strerror(e, buf, sizeof buf);
    return QString::fromUtf8(buf);
}
static void check(int r, const char *what) {
    if (r < 0) throw std::runtime_error(QString("%1: %2").arg(what, averr(r)).toStdString());
}

static QImage resized(const QImage &img, int w, int h) {
    if (img.width() == w && img.height() == h) return img;
    return img.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

namespace {
struct Muxer {
    AVFormatContext *fmt = nullptr;
    AVCodecContext *vc = nullptr, *ac = nullptr;
    AVStream *vs = nullptr, *as = nullptr;
    SwsContext *sws = nullptr;
    SwrContext *swr = nullptr;
    AVFrame *vf = nullptr, *af = nullptr;
    AVPacket *pkt = nullptr;
    long long apts = 0;
    std::vector<float> pending;  // interleaved stereo waiting for a full encoder frame
    ~Muxer() {
        if (sws) sws_freeContext(sws);
        if (swr) swr_free(&swr);
        av_frame_free(&vf);
        av_frame_free(&af);
        av_packet_free(&pkt);
        avcodec_free_context(&vc);
        avcodec_free_context(&ac);
        if (fmt) {
            if (fmt->pb) avio_closep(&fmt->pb);
            avformat_free_context(fmt);
        }
    }
    void drain(AVCodecContext *c, AVStream *s) {
        while (true) {
            int r = avcodec_receive_packet(c, pkt);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
            check(r, "codificar");
            av_packet_rescale_ts(pkt, c->time_base, s->time_base);
            pkt->stream_index = s->index;
            check(av_interleaved_write_frame(fmt, pkt), "escribir");
        }
    }
    void sendAudio(bool flush) {
        int fs = ac->frame_size > 0 && !(ac->codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE) ? ac->frame_size : 2048;
        while (pending.size() / 2 >= size_t(fs) || (flush && !pending.empty())) {
            int n = int(std::min<size_t>(fs, pending.size() / 2));
            av_frame_unref(af);
            af->format = ac->sample_fmt;
            af->sample_rate = ac->sample_rate;
            av_channel_layout_copy(&af->ch_layout, &ac->ch_layout);
            af->nb_samples = n;
            check(av_frame_get_buffer(af, 0), "audio");
            const uint8_t *in[1] = {reinterpret_cast<const uint8_t *>(pending.data())};
            check(swr_convert(swr, af->data, n, in, n), "remuestrear");
            af->pts = apts;
            apts += n;
            check(avcodec_send_frame(ac, af), "codificar audio");
            drain(ac, as);
            pending.erase(pending.begin(), pending.begin() + n * 2);
        }
    }
};
}  // namespace

QString runExport(ProjectP project, const Sequence &seq, const ExportSettings &s, Progress progress, Cancelled cancelled) {
    av_log_set_level(AV_LOG_ERROR);
    comInit();
    const Preset *preset = presetByKey(s.preset);
    if (!preset) throw std::runtime_error("Formato de exportación desconocido");
    auto report = progress ? progress : [](double, const QString &) {};
    auto stop = cancelled ? cancelled : [] { return false; };
    QFileInfo out(s.output);
    if ((preset->kind == "av" || preset->kind == "audio") && out.suffix().toLower() != preset->ext)
        out = QFileInfo(out.path() + "/" + out.completeBaseName() + "." + preset->ext);
    QDir().mkpath(out.path());
    auto pool = std::make_shared<MediaPool>();
    int w = s.width > 0 ? s.width : seq.width, h = s.height > 0 ? s.height : seq.height;
    // Smaller output: render at that size directly (much faster than rendering full size and scaling down).
    Renderer renderer(project, std::min(1.0, std::max(double(w) / seq.width, double(h) / seq.height)), pool);

    if (preset->kind == "still") {
        long long f = s.stillFrame ? *s.stillFrame : seq.playhead;
        if (!resized(renderer.render(seq, f), w, h).save(out.filePath(), "PNG")) throw std::runtime_error("No se pudo guardar el PNG");
        return out.filePath();
    }
    auto [a, b] = exportRange(seq, s);
    if (b <= a) throw std::runtime_error("El intervalo de exportación está vacío");
    long long total = b - a;
    if (preset->kind == "images") {
        QString dir = out.suffix().isEmpty() ? out.filePath() : out.path();
        QString stem = out.suffix().isEmpty() ? "frame" : out.completeBaseName();
        QDir().mkpath(dir);
        for (long long i = 0; i < total; ++i) {
            if (stop()) throw ExportCancelled();
            QString name = QString("%1/%2_%3.%4").arg(dir, stem).arg(i, 6, 10, QChar('0')).arg(preset->ext);
            resized(renderer.render(seq, a + i), w, h).save(name, preset->ext == "jpg" ? "JPG" : "PNG", 95);
            report(double(i + 1) / total, QString("Fotograma %1/%2").arg(i + 1).arg(total));
        }
        return dir;
    }

    bool mobile = preset->key == "movil";
    if (mobile && s.width <= 0) {
        // Fit within 1280 px on the long side, keeping the shape (vertical stays vertical).
        double k = std::min(1.0, 1280.0 / std::max(seq.width, seq.height));
        w = int(std::lround(seq.width * k)) & ~1;
        h = int(std::lround(seq.height * k)) & ~1;
    }
    QString vname = preset->kind == "av" && s.includeVideo ? pickEncoder(preset->vcodecs) : QString();
    QString aname = s.includeAudio ? pickEncoder(preset->acodecs) : QString();
    if (vname.isEmpty() && aname.isEmpty()) throw std::runtime_error("No hay nada que exportar (o falta el codificador)");
    if (preset->pixFmt.startsWith("yuv4")) w += w % 2;
    if (preset->pixFmt == "yuv420p") h += h % 2;

    QString tmp = out.path() + "/" + out.completeBaseName() + ".partial." + out.suffix();
    Muxer m;
    m.pkt = av_packet_alloc();
    check(avformat_alloc_output_context2(&m.fmt, nullptr, preset->container.toUtf8().constData(), tmp.toUtf8().constData()),
          "contenedor");
    AVRational fr{seq.fpsNum, seq.fpsDen};
    if (!vname.isEmpty()) {
        const AVCodec *c = avcodec_find_encoder_by_name(vname.toUtf8().constData());
        m.vc = avcodec_alloc_context3(c);
        m.vc->width = w, m.vc->height = h;
        AVPixelFormat pf = av_get_pix_fmt(preset->pixFmt.toUtf8().constData());
        if (vname.endsWith("_mf") || vname.endsWith("_qsv")) pf = AV_PIX_FMT_NV12;
        m.vc->pix_fmt = pf;
        m.vc->time_base = av_inv_q(fr);
        m.vc->framerate = fr;
        m.vc->gop_size = std::max(1, int(std::lround(seq.fps() * 2)));
        m.vc->colorspace = AVCOL_SPC_BT709, m.vc->color_primaries = AVCOL_PRI_BT709, m.vc->color_trc = AVCOL_TRC_BT709;
        m.vc->color_range = AVCOL_RANGE_MPEG;
        AVDictionary *opt = nullptr;
        int crf = s.crf >= 0 ? s.crf : preset->crf;
        if (s.videoBitrate > 0) {
            m.vc->bit_rate = s.videoBitrate;
        } else if (vname.startsWith("lib") && crf >= 0) {
            av_dict_set(&opt, "crf", QByteArray::number(crf).constData(), 0);
            if (vname == "libvpx-vp9") m.vc->bit_rate = 0;
        } else if (vname.endsWith("_nvenc") && crf >= 0) {
            av_dict_set(&opt, "cq", QByteArray::number(crf).constData(), 0);
            av_dict_set(&opt, "rc", "vbr", 0);
        } else if (vname.endsWith("_mf") || vname.endsWith("_qsv") || vname.endsWith("_amf") || vname == "mpeg4" || vname == "mpeg2video") {
            // No CRF: a bit rate that keeps the "alta calidad" promise (about 0.12 bits per pixel at 25 fps, more for CRF 18).
            double bpp = crf >= 0 ? 0.30 * std::pow(0.85, crf - 18) : 0.25;
            m.vc->bit_rate = (long long)(double(w) * h * seq.fps() * bpp);
            if (vname.endsWith("_mf")) {
                av_dict_set(&opt, "rate_control", "quality", 0);
                av_dict_set(&opt, "quality", QByteArray::number(std::clamp(100 - crf * 2, 40, 95)).constData(), 0);
                av_dict_set(&opt, "hw_encoding", "1", 0);
            }
            if (vname == "mpeg4") av_dict_set(&opt, "qscale", "3", 0), m.vc->flags |= AV_CODEC_FLAG_QSCALE, m.vc->global_quality = FF_QP2LAMBDA * 3;
        }
        if (vname == "libopenh264") {
            // OpenH264 has no CRF: a bit rate by size and quality (about 8 Mb/s at 1080p25 for "alta calidad").
            double bpp = crf >= 0 ? 0.16 * std::pow(0.88, crf - 18) : 0.12;
            m.vc->bit_rate = s.videoBitrate > 0 ? s.videoBitrate : (long long)(double(w) * h * seq.fps() * bpp);
            av_dict_set(&opt, "profile", "main", 0);
            av_dict_set(&opt, "rc_mode", "bitrate", 0);
            av_dict_set(&opt, "allow_skip_frames", "0", 0);
            av_dict_set(&opt, "coder", "cabac", 0);
            m.vc->flags &= ~AV_CODEC_FLAG_QSCALE;
        }
        if (mobile) {
            m.vc->bit_rate = s.videoBitrate > 0 ? s.videoBitrate : std::min<long long>(3000000, (long long)(double(w) * h * 30 * 0.11));
            if (vname == "libx264") av_dict_set(&opt, "profile", "main", 0), av_dict_set(&opt, "maxrate", "3500k", 0), av_dict_set(&opt, "bufsize", "7000k", 0);
            if (vname.endsWith("_mf")) av_dict_set(&opt, "rate_control", "cbr", 0);
        }
        if (vname == "libx264" || vname == "libx265") av_dict_set(&opt, "preset", preset->key == "h264_fast" ? "veryfast" : "medium", 0);
        if (vname == "libx265") av_dict_set(&opt, "x265-params", "log-level=error", 0);
        if (!preset->profile.isEmpty()) av_dict_set(&opt, "profile", preset->profile.toUtf8().constData(), 0);
        if (vname.contains("hevc") || vname == "libx265") m.vc->codec_tag = MKTAG('h', 'v', 'c', '1');
        if (m.fmt->oformat->flags & AVFMT_GLOBALHEADER) m.vc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        int r = avcodec_open2(m.vc, c, &opt);
        if (r < 0 && vname.endsWith("_mf")) {  // older drivers reject the quality mode
            av_dict_free(&opt);
            r = avcodec_open2(m.vc, c, nullptr);
        }
        av_dict_free(&opt);
        check(r, "abrir codificador de vídeo");
        m.vs = avformat_new_stream(m.fmt, nullptr);
        avcodec_parameters_from_context(m.vs->codecpar, m.vc);
        m.vs->time_base = m.vc->time_base;
        m.vs->avg_frame_rate = fr;
        m.vf = av_frame_alloc();
        m.vf->format = pf, m.vf->width = w, m.vf->height = h;
        check(av_frame_get_buffer(m.vf, 0), "fotograma");
        m.sws = sws_getContext(w, h, AV_PIX_FMT_RGB24, w, h, pf, SWS_BICUBIC, nullptr, nullptr, nullptr);
        const int *coef = sws_getCoefficients(SWS_CS_ITU709);
        int *invT, *t, srcR, dstR, br, ct, sat;
        sws_getColorspaceDetails(m.sws, &invT, &srcR, &t, &dstR, &br, &ct, &sat);
        sws_setColorspaceDetails(m.sws, coef, 1, coef, 0, br, ct, sat);
    }
    if (!aname.isEmpty()) {
        const AVCodec *c = avcodec_find_encoder_by_name(aname.toUtf8().constData());
        m.ac = avcodec_alloc_context3(c);
        m.ac->sample_rate = seq.sampleRate;
        AVChannelLayout st = AV_CHANNEL_LAYOUT_STEREO;
        av_channel_layout_copy(&m.ac->ch_layout, &st);
        const enum AVSampleFormat *fmts = c->sample_fmts;
        m.ac->sample_fmt = fmts ? fmts[0] : AV_SAMPLE_FMT_FLTP;
        if (aname != "pcm_s16le" && aname != "flac") m.ac->bit_rate = s.audioBitrate > 0 ? s.audioBitrate : preset->audioBitrate;
        m.ac->time_base = {1, seq.sampleRate};
        if (m.fmt->oformat->flags & AVFMT_GLOBALHEADER) m.ac->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        check(avcodec_open2(m.ac, c, nullptr), "abrir codificador de audio");
        m.as = avformat_new_stream(m.fmt, nullptr);
        avcodec_parameters_from_context(m.as->codecpar, m.ac);
        m.as->time_base = m.ac->time_base;
        m.af = av_frame_alloc();
        check(swr_alloc_set_opts2(&m.swr, &m.ac->ch_layout, m.ac->sample_fmt, seq.sampleRate, &st, AV_SAMPLE_FMT_FLT,
                                  seq.sampleRate, 0, nullptr),
              "remuestreador");
        check(swr_init(m.swr), "remuestreador");
    }
    check(avio_open(&m.fmt->pb, tmp.toUtf8().constData(), AVIO_FLAG_WRITE), "crear archivo");
    AVDictionary *mux = nullptr;
    if (preset->container == "mp4" || preset->container == "mov" || preset->container == "ipod")
        av_dict_set(&mux, "movflags", "+faststart", 0);  // index at the start: plays while downloading; apps accept it
    int hr = avformat_write_header(m.fmt, &mux);
    av_dict_free(&mux);
    check(hr, "cabecera");
    if (!vname.isEmpty()) report(0.0, "Codificando con " + vname);

    AudioEngine engine(project, pool);
    const int sr = seq.sampleRate;
    const double fps = seq.fps();
    try {
        for (long long i = 0; i < total; ++i) {
            if (stop()) throw ExportCancelled();
            long long f = a + i;
            if (m.vc) {
                QImage img = resized(renderer.render(seq, f), w, h).convertToFormat(QImage::Format_RGB888);
                check(av_frame_make_writable(m.vf), "fotograma");
                const uint8_t *src[1] = {img.constBits()};
                int stride[1] = {int(img.bytesPerLine())};
                sws_scale(m.sws, src, stride, 0, h, m.vf->data, m.vf->linesize);
                m.vf->pts = i;
                check(avcodec_send_frame(m.vc, m.vf), "codificar vídeo");
                m.drain(m.vc, m.vs);
            }
            if (m.ac) {
                long long s0 = std::llround(double(f) * sr / fps), s1 = std::llround(double(f + 1) * sr / fps);
                auto buf = engine.mix(seq, s0, s1 - s0);
                for (auto &v : buf) v = std::clamp(v, -1.0f, 1.0f);
                m.pending.insert(m.pending.end(), buf.begin(), buf.end());
                m.sendAudio(false);
            }
            if (i % 4 == 0 || i == total - 1) report(double(i + 1) / total, QString("Fotograma %1/%2").arg(i + 1).arg(total));
        }
        if (m.vc) {
            avcodec_send_frame(m.vc, nullptr);
            m.drain(m.vc, m.vs);
        }
        if (m.ac) {
            m.sendAudio(true);
            avcodec_send_frame(m.ac, nullptr);
            m.drain(m.ac, m.as);
        }
        check(av_write_trailer(m.fmt), "cerrar");
    } catch (...) {
        avio_closep(&m.fmt->pb);
        QFile::remove(tmp);
        throw;
    }
    avio_closep(&m.fmt->pb);
    QFile::remove(out.filePath());
    if (!QFile::rename(tmp, out.filePath())) throw std::runtime_error("No se pudo renombrar el archivo final");
    report(1.0, "Terminado");
    return out.filePath();
}

}  // namespace mj
