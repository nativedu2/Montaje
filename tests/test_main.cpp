// Headless checks of the engine: model round-trip, edits, video render, audio mix, every effect and transition.
#include "core/Edit.h"
#include "core/Schema.h"
#include "engine/MusicVideo.h"
#include "export/Exporter.h"
#include "media/Media.h"
#include "render/Audio.h"
#include "render/Compositor.h"
#include <QGuiApplication>
#include <QElapsedTimer>
#include <cmath>
#include <cstdio>

using namespace mj;
using namespace mj::edit;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FALLO %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QString path = argc > 1 ? argv[1] : "/tmp/mt/clip.mp4";
    auto p = std::make_shared<Project>();
    auto s = p->addSequence(std::make_shared<Sequence>());
    CHECK(s);
    auto m = probe(path);
    CHECK(m->hasVideo && m->hasAudio);
    p->media.push_back(m);
    auto clips = placeMedia(*p, *s, *m, 0);
    CHECK(clips.size() == 2);
    long long dur = s->duration();
    std::printf("duración %lld fotogramas\n", dur);
    CHECK(dur == 100);
    razorLinked(*s, clips[0]->id, 50);
    CHECK(s->videoTracks[0]->clips.size() == 2);
    addDefaultTransitions(*p, *s, 50, "video");
    addDefaultTransitions(*p, *s, 50, "audio");
    auto title = addGenerator(*s, "text", 10, 60, 1);
    title->generator->p("text").value = "Montaje C++";

    // round trip
    QString f = "/tmp/mt/t.mtj";
    p->save(f);
    auto q = Project::load(f);
    CHECK(jsonToString(q->toJson()) == jsonToString(p->toJson()));

    Renderer r(p, 0.5);
    QElapsedTimer t; t.start();
    for (long long fr : {0LL, 30LL, 50LL, 70LL}) {
        QImage img = r.render(*s, fr);
        CHECK(!img.isNull());
        img.save(QString("/tmp/mt/f%1.png").arg(fr));
    }
    std::printf("4 fotogramas a mitad: %lld ms\n", t.elapsed());

    AudioEngine ae(p, r.pool());
    double e = 0;
    for (int b = 0; b < 10; ++b) {
        auto buf = ae.mix(*s, b * 4800LL, 4800);
        for (float v : buf) e += v * v;
    }
    std::printf("energía audio %.2f\n", e);
    CHECK(e > 100);

    // every video effect on the first clip
    auto &defs = Schema::instance();
    int nv = 0, na = 0;
    for (auto &d0 : defs.all()) {
        if (d0.fixed) continue;
        std::pair<QString, const EffectDef &> d{d0.type, d0};
        if (d.second.kind == "video") {
            auto c = s->videoTracks[0]->clips[0];
            c->effects.push_back(std::make_shared<Effect>(d.first));
            QImage img = r.render(*s, 20);
            CHECK(!img.isNull());
            c->effects.pop_back();
            ++nv;
        } else if (d.second.kind == "audio" && hasAudioEffect(d.first)) {
            auto c = s->audioTracks[0]->clips[0];
            c->effects.push_back(std::make_shared<Effect>(d.first));
            ae.reset();
            auto buf = ae.mix(*s, 0, 4800);
            bool finite = true;
            for (float v : buf) finite = finite && std::isfinite(v);
            if (!finite) std::printf("  no finito: %s\n", qPrintable(d.first));
            CHECK(finite);
            c->effects.pop_back();
            ++na;
        }
    }
    std::printf("efectos vídeo %d, audio %d\n", nv, na);
    int nt = 0;
    auto tr = s->videoTracks[0]->transitions.empty() ? nullptr : s->videoTracks[0]->transitions[0];
    CHECK(tr);
    if (tr)
        for (auto &d : defs.videoTransitions()) {
            tr->type = d.type;
            CHECK(!r.render(*s, 50).isNull());
            ++nt;
        }
    std::printf("transiciones %d\n", nt);

    // Videoclip automático
    {
        QElapsedTimer tt; tt.start();
        auto an = analyseSong("/tmp/mt/song.wav");
        std::printf("canción: %.1f s, %.1f BPM, %zu golpes, %zu partes fuertes (%lld ms)\n", an.duration, an.bpm, an.beats.size(), an.sections.size(), tt.elapsed());
        CHECK(std::abs(an.bpm - 120) < 3 || std::abs(an.bpm - 60) < 2 || std::abs(an.bpm - 240) < 5);
        double maxErr = 0;
        for (size_t i = 2; i + 2 < an.beats.size(); ++i) {
            double ph = std::fmod(an.beats[i], 0.5);
            maxErr = std::max(maxErr, std::min(ph, 0.5 - ph));
        }
        std::printf("desfase máximo de golpe %.3f s\n", maxErr);
        CHECK(maxErr < 0.04);
        auto pv = std::make_shared<Project>();
        auto song = probe("/tmp/mt/song.wav");
        pv->media.push_back(song);
        QStringList sc;
        for (auto f : {"/tmp/mt/clip.mp4", "/tmp/mt/sc2.mp4", "/tmp/mt/sc3.mp4"}) { auto m = probe(f); pv->media.push_back(m); sc << m->id; }
        MusicVideoOptions o; o.beatZoom = true; o.flashOnDrops = true; o.order = "random";
        auto sv = buildMusicVideo(*pv, song->id, sc, an, o, 640, 360);
        std::printf("videoclip: %zu planos, %zu transiciones, %lld fotogramas\n", sv->videoTracks[0]->clips.size(), sv->videoTracks[0]->transitions.size(), sv->duration());
        CHECK(sv->videoTracks[0]->clips.size() >= 5);
        CHECK(sv->duration() == 500);
        for (auto &c : sv->videoTracks[0]->clips) {
            double b = c->start / 25.0, ph = std::fmod(b, 0.5);
            if (c->start > 0 && std::min(ph, 0.5 - ph) > 0.05) { std::printf("  corte fuera de ritmo en %.2f s\n", b); ++fails; }
        }
        pv->save("/tmp/mt/videoclip.mtj");
        ExportSettings es; es.output = "/tmp/mt/videoclip.mp4"; es.preset = "h264_fast";
        for (auto &pr : availablePresets()) std::printf("  [%s]", qPrintable(pr.key));
        std::printf("\n");
        tt.restart();
        QString outp = runExport(pv, *sv, es);
        std::printf("exportado %s en %lld ms\n", qPrintable(outp), tt.elapsed());
        auto chk = probe(outp);
        CHECK(chk->hasVideo && chk->hasAudio && std::abs(chk->duration - 20) < 0.2);
    }
    std::printf(fails ? "%d FALLOS\n" : "TODO OK\n", fails);
    return fails ? 1 : 0;
}
