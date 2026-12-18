// Imports a videoclip package (ZIP), builds the music video and exports a small preview.
#include "core/Model.h"
#include "engine/Package.h"
#include "media/Media.h"
#include "export/Exporter.h"
#include <QGuiApplication>
#include <QElapsedTimer>
#include <cstdio>
using namespace mj;
int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QString zip = argc > 1 ? argv[1] : "paquete.zip";
    QString out = argc > 2 ? argv[2] : "/tmp/mt/pkg";
    QElapsedTimer t; t.start();
    auto pkg = loadPackage(zip, out);
    std::printf("paquete «%s»: %zu planos, canción %s\n", qPrintable(pkg.name), pkg.shots.size(), qPrintable(pkg.audio));
    auto p = std::make_shared<Project>();
    importPackage(*p, pkg);
    auto an = analyseSong(pkg.audio);
    std::printf("%.1f s, %.1f BPM, %zu golpes, %zu partes fuertes (%lld ms)\n", an.duration, an.bpm, an.beats.size(), an.sections.size(), t.elapsed());
    for (auto &[a, b, k] : songStructure(an)) std::printf("  %6.1f – %6.1f  %s\n", a, b, qPrintable(k));
    PackageBuildOptions o;
    auto s = buildFromPackage(*p, pkg, an, o);
    auto &tr = s->videoTracks[0];
    std::printf("secuencia %s: %zu planos, %zu transiciones, %lld fotogramas\n", qPrintable(s->name), tr->clips.size(), tr->transitions.size(), s->duration());
    for (auto &c : tr->clips) std::printf("   %7.2f s  %-4s %5.2f s\n", c->start / s->fps(), qPrintable(c->name), c->duration / s->fps());
    s->extra["package"] = pkg.name;
    s->extra["package_options"] = optionsToJson(o);
    p->save(out + "/videoclip.mtj");
    if (argc > 4) {
        // Fake AI shots (made from the photos with ffmpeg): the videoclip must be rebuilt with them.
        for (auto &sh : pkg.shots) {
            QString vid = out + "/ia_" + sh.id + ".mp4";
            auto m = probe(vid, pkg.name + "/Planos IA");
            m->aiGenerated = true;
            m->extra["package"] = pkg.name;
            m->extra["shot_id"] = sh.id;
            p->media.push_back(m);
        }
        QString sid = s->id;
        auto s2 = buildPackageVideoclip(*p, pkg.name, optionsFromJson(s->extra.value("package_options").toObject()), sid);
        int ai = 0, photos = 0;
        for (auto &c : s2->videoTracks[0]->clips) {
            auto m = p->mediaById(c->mediaId);
            (m && m->aiGenerated ? ai : photos)++;
        }
        std::printf("reconstruido: mismo id %d, %zu secuencias, planos IA %d, fotos %d\n", s2->id == sid, p->sequences.size(), ai, photos);
        s = s2;
        p->save(out + "/videoclip_ia.mtj");
    }
    if (argc > 3) {
        ExportSettings es; es.output = out + "/videoclip.mp4"; es.preset = qEnvironmentVariable("MJ_PRESET", "h264_fast"); if (es.preset == "h264_fast") { es.width = 640; es.height = 360; }
        t.restart();
        runExport(p, *s, es, [](double v, const QString &) { static int last = -1; int k = int(v * 10); if (k != last) { last = k; std::printf("  %d%%\n", k * 10); std::fflush(stdout);} });
        std::printf("exportado en %lld ms\n", t.elapsed());
    }
    return 0;
}
