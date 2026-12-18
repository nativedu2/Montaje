#include "Package.h"
#include "../core/Edit.h"
#include "../media/Media.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtGui/private/qzipreader_p.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mj {

static QString readText(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(f.readAll()).trimmed();
}

static QString safeName(QString s) {
    s.replace(QRegularExpression("[^\\w\\- ]+", QRegularExpression::UseUnicodePropertiesOption), "_");
    return s.trimmed().isEmpty() ? QString("paquete") : s.trimmed();
}

static void unzip(const QString &zip, const QString &dest) {
    QZipReader r(zip);
    if (!r.isReadable() || r.status() != QZipReader::NoError) throw std::runtime_error("No se pudo leer el ZIP");
    const QString base = QDir(dest).absolutePath();
    for (const auto &fi : r.fileInfoList()) {
        QString rel = QDir::cleanPath(fi.filePath);
        if (rel.startsWith("..") || QDir::isAbsolutePath(rel) || rel.contains(":")) continue;  // nothing outside the folder
        QString out = base + "/" + rel;
        if (fi.isDir) {
            QDir().mkpath(out);
            continue;
        }
        if (!fi.isFile) continue;
        QDir().mkpath(QFileInfo(out).path());
        QFile f(out);
        if (!f.open(QIODevice::WriteOnly)) throw std::runtime_error(QString("No se pudo escribir %1").arg(out).toStdString());
        f.write(r.fileData(fi.filePath));
    }
    if (r.status() != QZipReader::NoError) throw std::runtime_error("El ZIP está dañado");
}

static QString findRoot(const QString &dir) {
    // The manifest may sit in a sub-folder when the ZIP was made from a folder.
    if (QFile::exists(dir + "/manifest.json")) return dir;
    QDirIterator it(dir, {"manifest.json"}, QDir::Files, QDirIterator::Subdirectories);
    if (it.hasNext()) return QFileInfo(it.next()).path();
    QDir d(dir);
    auto subs = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    if (subs.size() == 1 && d.entryList(QDir::Files).isEmpty()) return dir + "/" + subs[0];
    return dir;
}

MusicPackage loadPackage(const QString &src, const QString &destDir) {
    QFileInfo si(src);
    MusicPackage pkg;
    QString dir;
    if (si.isDir()) {
        dir = si.absoluteFilePath();
        pkg.name = si.fileName();
    } else {
        pkg.name = si.completeBaseName();
        dir = QDir(destDir).absoluteFilePath(safeName(pkg.name));
        QDir().mkpath(dir);
        unzip(src, dir);
    }
    pkg.root = findRoot(dir);
    QString manifest = pkg.root + "/manifest.json";
    if (QFile::exists(manifest)) {
        QFile f(manifest);
        f.open(QIODevice::ReadOnly);
        QJsonParseError err{};
        QJsonObject m = QJsonDocument::fromJson(f.readAll(), &err).object();
        if (err.error != QJsonParseError::NoError) throw std::runtime_error("manifest.json no es un JSON válido");
        if (!m.value("project").toString().isEmpty()) pkg.name = m.value("project").toString();
        pkg.aspect = m.value("aspect_ratio").toString("16:9");
        pkg.style = m.value("style").toString().trimmed();
        QJsonObject au = m.value("audio").toObject();
        if (!au.value("file").toString().isEmpty()) pkg.audio = QDir(pkg.root).absoluteFilePath(au.value("file").toString());
        for (const auto &v : m.value("shots").toArray()) {
            QJsonObject s = v.toObject();
            PackageShot sh;
            sh.id = s.value("id").toString();
            sh.scene = s.value("scene").toString();
            if (!s.value("image").toString().isEmpty()) sh.image = QDir(pkg.root).absoluteFilePath(s.value("image").toString());
            sh.prompt = s.value("prompt").toString().trimmed();
            if (sh.prompt.isEmpty() && !s.value("prompt_file").toString().isEmpty())
                sh.prompt = readText(QDir(pkg.root).absoluteFilePath(s.value("prompt_file").toString()));
            sh.seconds = s.value("duration_seconds").toDouble(5);
            if (s.contains("sings")) sh.sings = s.value("sings").toBool() ? 1 : 0;
            else if (s.contains("lipsync")) sh.sings = s.value("lipsync").toBool() ? 1 : 0;
            if (sh.id.isEmpty()) sh.id = QFileInfo(sh.image).completeBaseName();
            pkg.shots.push_back(sh);
        }
    }
    if (pkg.shots.empty()) {
        // No manifest: every picture is a shot (sorted by name) and a .txt with the same name is its prompt.
        QDirIterator it(pkg.root, QDir::Files, QDirIterator::Subdirectories);
        QStringList images;
        while (it.hasNext()) {
            QString f = it.next();
            if (isImagePath(f)) images << f;
            else if (pkg.audio.isEmpty() && isMediaPath(f) && QRegularExpression("\\.(wav|mp3|flac|m4a|aac|ogg|opus)$",
                                                                                QRegularExpression::CaseInsensitiveOption).match(f).hasMatch())
                pkg.audio = f;
        }
        std::sort(images.begin(), images.end(), [](const QString &a, const QString &b) {
            return QFileInfo(a).completeBaseName().localeAwareCompare(QFileInfo(b).completeBaseName()) < 0;
        });
        for (auto &img : images) {
            PackageShot sh;
            sh.id = QFileInfo(img).completeBaseName();
            sh.image = img;
            QDirIterator t(pkg.root, {sh.id + ".txt"}, QDir::Files, QDirIterator::Subdirectories);
            if (t.hasNext()) sh.prompt = readText(t.next());
            pkg.shots.push_back(sh);
        }
    }
    if (pkg.audio.isEmpty() || !QFile::exists(pkg.audio)) throw std::runtime_error("El paquete no trae la canción (audio)");
    pkg.shots.erase(std::remove_if(pkg.shots.begin(), pkg.shots.end(), [](const PackageShot &s) { return !QFile::exists(s.image); }),
                    pkg.shots.end());
    if (pkg.shots.empty()) throw std::runtime_error("El paquete no trae ninguna imagen");
    pkg.notes = readText(pkg.root + "/LEEME.txt");
    return pkg;
}

void importPackage(Project &p, MusicPackage &pkg) {
    pkg.bin = pkg.name;
    auto addBin = [&](const QString &b) {
        if (!p.bins.contains(b)) p.bins << b;
    };
    addBin(pkg.bin);
    addBin(pkg.bin + "/Audio");
    addBin(pkg.bin + "/Imágenes");
    auto song = probe(pkg.audio, pkg.bin + "/Audio");
    song->extra["package"] = pkg.name;
    song->extra["package_role"] = "song";
    if (!pkg.style.isEmpty()) song->extra["style"] = pkg.style;
    p.media.push_back(song);
    pkg.audioMediaId = song->id;
    for (auto &s : pkg.shots) {
        auto m = probe(s.image, pkg.bin + "/Imágenes");
        m->name = s.id;
        m->extra["package"] = pkg.name;
        m->extra["shot_id"] = s.id;
        m->extra["scene"] = s.scene;
        m->extra["prompt"] = s.prompt;
        m->extra["seconds"] = s.seconds;
        if (s.sings >= 0) m->extra["sings"] = s.sings == 1;
        p.media.push_back(m);
        s.mediaId = m->id;
    }
}

MusicPackage packageFromProject(const Project &p, const QString &name) {
    MusicPackage pkg;
    pkg.name = pkg.bin = name;
    for (auto &m : p.media) {
        if (m->extra.value("package").toString() != name) continue;
        if (m->extra.value("package_role").toString() == "song") {
            pkg.audio = m->path;
            pkg.audioMediaId = m->id;
        } else if (!m->extra.value("shot_id").toString().isEmpty() && !m->aiGenerated) {
            PackageShot s;
            s.id = m->extra.value("shot_id").toString();
            s.scene = m->extra.value("scene").toString();
            s.prompt = m->extra.value("prompt").toString();
            s.seconds = m->extra.value("seconds").toDouble(5);
            s.image = m->path;
            s.mediaId = m->id;
            pkg.shots.push_back(s);
        }
    }
    return pkg;
}

// ------------------------------------------------------------------ song structure
static QString sceneKind(QString s) {
    s = s.toLower();
    if (s.contains("intro") || s.contains("inicio") || s.contains("apertura") || s.contains("comienzo")) return "intro";
    if (s.contains("estribillo") || s.contains("coro") || s.contains("chorus") || s.contains("drop")) return "estribillo";
    if (s.contains("cierre") || s.contains("final") || s.contains("outro") || s.contains("fin") || s.contains("despedida")) return "cierre";
    if (s.contains("puente") || s.contains("bridge")) return "puente";
    if (s.contains("estrofa") || s.contains("verso") || s.contains("verse")) return "estrofa";
    return s;
}

static double snapBeat(const SongAnalysis &a, double t) {
    double best = t, d = 1e9;
    for (double b : a.beats)
        if (std::abs(b - t) < d) d = std::abs(b - t), best = b;
    return best;
}

static double snapBar(const SongAnalysis &a, double t) {
    double best = t, d = 1e9;
    for (size_t i = 0; i < a.beats.size(); ++i)
        if (a.downbeat[i] && std::abs(a.beats[i] - t) < d) d = std::abs(a.beats[i] - t), best = a.beats[i];
    return d < 3.0 ? best : snapBeat(a, t);
}

std::vector<std::tuple<double, double, QString>> songStructure(const SongAnalysis &a, double introS, double outroS) {
    double D = a.duration, bar = a.bpm > 0 ? 4 * 60.0 / a.bpm : 2.0;
    double ms = a.musicStart, me = a.musicEnd > ms ? a.musicEnd : D;
    double len = me - ms;
    if (introS <= 0) introS = std::clamp(8 * bar, 6.0, len * 0.15);
    if (outroS <= 0) outroS = std::clamp(8 * bar, 8.0, len * 0.15);
    introS = std::min(introS, len * 0.25);
    outroS = std::min(outroS, len * 0.25);
    double introEnd = snapBar(a, ms + introS);
    double outroStart = snapBar(a, std::max(introEnd + bar, me - outroS));
    std::vector<std::tuple<double, double, QString>> out{{0, introEnd, "intro"}};
    // The body in phrases of 8 bars; the louder half are choruses, the rest verses (the first phrase is a verse).
    std::vector<std::pair<double, double>> phrases;
    double phrase = 8 * bar;
    if (phrase < 8.0) phrase *= 2;  // fast songs: 16-bar phrases
    for (double t = introEnd; t < outroStart - 0.5;) {
        double e = std::min(outroStart, snapBar(a, t + phrase));
        if (e <= t + bar) e = std::min(outroStart, t + phrase);
        if (outroStart - e < phrase * 0.5) e = outroStart;  // no tiny last phrase
        phrases.push_back({t, e});
        t = e;
    }
    std::vector<double> en;
    for (auto [s, e] : phrases) {
        double acc = 0;
        int n = 0;
        for (size_t i = 0; i < a.beats.size(); ++i)
            if (a.beats[i] >= s && a.beats[i] < e) acc += a.beatEnergy[i], ++n;
        en.push_back(n ? acc / n : 0);
    }
    std::vector<double> sorted = en;
    std::sort(sorted.begin(), sorted.end());
    double median = sorted.empty() ? 0 : sorted[sorted.size() / 2];
    std::vector<QString> kind;
    for (size_t i = 0; i < phrases.size(); ++i) kind.push_back(en[i] >= median && i > 0 ? "estribillo" : "estrofa");
    // Never three phrases of the same kind in a row: songs alternate.
    for (size_t i = 2; i < kind.size(); ++i)
        if (kind[i] == kind[i - 1] && kind[i] == kind[i - 2]) kind[i] = kind[i] == "estrofa" ? "estribillo" : "estrofa";
    for (size_t i = 0; i < phrases.size(); ++i) {
        if (std::get<2>(out.back()) == kind[i]) std::get<1>(out.back()) = phrases[i].second;
        else out.push_back({phrases[i].first, phrases[i].second, kind[i]});
    }
    out.push_back({outroStart, D, "cierre"});
    return out;
}

// ------------------------------------------------------------------ camera moves from the prompt
static void kenBurns(Clip &c, const QString &prompt, double baseScale, long long dur) {
    QString p = prompt.toLower();
    auto &m = c.fixed("motion");
    double s0 = baseScale * 1.02, s1 = baseScale * 1.08, x0 = 0, x1 = 0, y0 = 0, y1 = 0, r0 = 0, r1 = 0;
    if (p.contains("alej") || p.contains("abre el plano") || p.contains("retrocede")) std::swap(s0, s1);
    if (p.contains("acerc") || p.contains("zoom") || p.contains("empuj")) s0 = baseScale * 1.0, s1 = baseScale * 1.12;
    if (p.contains("alejamiento") || p.contains("aléjate")) s0 = baseScale * 1.14, s1 = baseScale * 1.0;
    double pan = 0.035 * 1920;  // the photo moves against the camera
    if (p.contains("derecha")) s0 = s1 = std::max(s0, s1), x0 = pan, x1 = -pan;
    if (p.contains("izquierda")) s0 = s1 = std::max(s0, s1), x0 = -pan, x1 = pan;
    if (p.contains("arco")) s0 = s1 = baseScale * 1.1, x0 = pan, x1 = -pan, r0 = -1.2, r1 = 1.2;
    if (p.contains("desde abajo") || p.contains("contrapicado")) y0 = 25, y1 = -10;
    if (p.contains("lateral") && x0 == 0) x0 = -0.015 * 1920, x1 = 0.015 * 1920;
    long long last = std::max(1LL, dur - 1);
    m.p("scale").setKey(0, s0, "ease");
    m.p("scale").setKey(int(last), s1, "ease");
    if (x0 != x1) m.p("pos_x").setKey(0, x0, "ease"), m.p("pos_x").setKey(int(last), x1, "ease");
    if (y0 != y1) m.p("pos_y").setKey(0, y0, "ease"), m.p("pos_y").setKey(int(last), y1, "ease");
    if (r0 != r1) m.p("rotation").setKey(0, r0, "ease"), m.p("rotation").setKey(int(last), r1, "ease");
}

SequenceP buildFromPackage(Project &p, const MusicPackage &pkg, const SongAnalysis &a, const PackageBuildOptions &o) {
    auto song = p.mediaById(pkg.audioMediaId);
    if (!song) throw std::runtime_error("La canción del paquete ya no está en el proyecto");
    if (pkg.shots.empty()) throw std::runtime_error("El paquete no tiene planos");
    if (a.beats.size() < 4) throw std::runtime_error("No se encontró ritmo en la canción");

    int W = 1920, H = 1080;
    if (pkg.aspect == "9:16") std::swap(W, H);
    else if (pkg.aspect == "1:1") W = H = 1080;
    else if (pkg.aspect == "4:5") W = 1080, H = 1350;
    auto s = std::make_shared<Sequence>(true);
    s->name = o.name.isEmpty() || o.name == "Videoclip" ? pkg.name : o.name;
    s->width = W, s->height = H;
    p.addSequence(s);
    p.activeSequence = s->id;
    const double fps = s->fps();
    long long total = std::llround(a.duration * fps);
    auto [sv, sa] = edit::makeClipsForMedia(p, *s, *song, 0, 0, total);
    (void)sv;
    sa->linkId.clear();
    s->audioTracks[0]->clips.push_back(sa);
    s->audioTracks[0]->name = "Canción";
    s->videoTracks[0]->name = "Planos";

    // The newest AI video made for each shot, if any.
    std::map<QString, MediaP> aiFor;
    for (auto &m : p.media)
        if (m->aiGenerated && m->hasVideo && m->extra.value("package").toString() == pkg.name)
            aiFor[m->extra.value("shot_id").toString()] = m;

    // Scene groups in manifest order.
    std::vector<std::pair<QString, std::vector<const PackageShot *>>> groups;
    for (auto &sh : pkg.shots) {
        QString k = sceneKind(sh.scene.isEmpty() ? sh.id : sh.scene);
        if (groups.empty() || groups.back().first != k) groups.push_back({k, {}});
        groups.back().second.push_back(&sh);
    }
    auto groupFor = [&](const QString &kind, size_t partIndex, size_t parts) -> const std::vector<const PackageShot *> & {
        for (auto &g : groups)
            if (g.first == kind) return g.second;
        if (kind == "puente")
            for (auto &g : groups)
                if (g.first == "estrofa") return g.second;
        // Unknown scene names: spread the groups over the song in order.
        size_t gi = std::min(groups.size() - 1, partIndex * groups.size() / std::max<size_t>(1, parts));
        return groups[gi].second;
    };

    double introS = 0, outroS = 0;
    for (auto &sh : pkg.shots) {
        QString k = sceneKind(sh.scene.isEmpty() ? sh.id : sh.scene);
        if (k == "intro") introS += sh.seconds;
        if (k == "cierre") outroS += sh.seconds;
    }
    auto structure = songStructure(a, introS, outroS);
    if (o.length > 0 || o.startOffset > 0) {
        // not used for packages: the whole song is the videoclip
    }
    auto track = s->videoTracks[0];
    std::map<const PackageShot *, long long> cursor;
    struct Placed {
        ClipP clip;
        double energy;
        bool sectionStart;
    };
    std::vector<Placed> placed;
    std::map<QString, size_t> alt;  // alternation index per scene kind, so the verses continue where they left off
    for (size_t pi = 0; pi < structure.size(); ++pi) {
        auto [t0, t1, kind] = structure[pi];
        auto &shots = groupFor(kind, pi, structure.size());
        if (shots.empty() || t1 - t0 < 0.2) continue;
        long long f0 = std::llround(t0 * fps), f1 = std::min(total, (long long)std::llround(t1 * fps));
        // Cut points inside the part.
        std::vector<long long> cuts{f0};
        bool sequential = kind == "intro" || kind == "cierre";
        if (sequential) {
            // A → B: each shot one long take, the part split at the bar lines nearest to equal shares.
            for (size_t k = 1; k < shots.size(); ++k) {
                double t = snapBar(a, t0 + (t1 - t0) * double(k) / shots.size());
                long long f = std::llround(t * fps);
                if (f > cuts.back() + fps && f < f1 - fps) cuts.push_back(f);
            }
        } else {
            size_t bi = 0;
            while (bi < a.beats.size() && a.beats[bi] < t0 + 0.05) ++bi;
            const double beat = a.bpm > 0 ? 60.0 / a.bpm : 0.5;
            while (bi < a.beats.size()) {
                // Shot length in seconds, whatever the tempo: calmer in verses, quicker in loud choruses.
                // beatsPerCut scales it (4 = normal, 2 = twice as fast, 8 = twice as slow).
                double e = a.beatEnergy[bi];
                double target = kind == "estribillo" ? 2.4 : 3.6;
                if (o.adaptive) target *= e > 0.75 ? 0.75 : e < 0.3 ? 1.35 : 1.0;
                target *= std::clamp(o.beatsPerCut / 4.0, 0.25, 4.0);
                int k = std::max(2, int(std::lround(target / beat / 2.0)) * 2);
                size_t j = bi + size_t(k);
                if (k >= 4)
                    for (size_t d = 0; d <= 1 && j + d < a.beats.size(); ++d)
                        if (a.downbeat[j + d]) {
                            j += d;
                            break;
                        }
                if (j >= a.beats.size() || a.beats[j] >= t1 - 0.3) break;
                long long f = std::llround(a.beats[j] * fps);
                if (f - cuts.back() >= std::llround(fps * 0.6)) cuts.push_back(f);
                bi = j;
            }
        }
        // A shot shorter than ~1.2 s at the end of a part is folded into the one before.
        if (cuts.size() > 1 && f1 - cuts.back() < std::llround(fps * 1.2)) cuts.pop_back();
        cuts.push_back(f1);
        for (size_t c = 0; c + 1 < cuts.size(); ++c) {
            long long start = cuts[c], dur = cuts[c + 1] - start;
            if (dur <= 0) continue;
            const PackageShot *sh = sequential ? shots[std::min(c, shots.size() - 1)] : shots[alt[kind]++ % shots.size()];
            MediaP m = aiFor.count(sh->id) ? aiFor[sh->id] : p.mediaById(sh->mediaId);
            if (!m) continue;
            long long len = edit::mediaLengthFrames(p, *s, m.get());
            long long srcIn = 0;
            double speed = 1.0;
            if (len < UNLIMITED) {
                long long &cur = cursor[sh];
                if (len < dur) {
                    speed = std::max(0.5, double(len) / double(dur));  // a short AI shot is slowed down to fill
                    cur = 0;
                } else {
                    if (cur + dur > len) cur = 0;
                    srcIn = cur;
                    cur += dur;
                }
            }
            auto [v, au] = edit::makeClipsForMedia(p, *s, *m, start, srcIn, dur);
            (void)au;
            if (!v) continue;
            v->linkId.clear();
            v->speed = speed;
            v->name = sh->id;
            double base = edit::fitScale(m->width, m->height, *s);
            if (o.kenBurns && m->kind == "image") kenBurns(*v, sh->prompt, base, dur);
            track->clips.push_back(v);
            size_t bi = 0;
            while (bi + 1 < a.beats.size() && a.beats[bi] * fps < start) ++bi;
            placed.push_back({v, a.beatEnergy.empty() ? 0.5 : a.beatEnergy[bi], c == 0});
        }
    }
    track->sort();

    // Transitions: dissolves between song parts and on the soft cuts; a flash where a chorus starts.
    for (size_t i = 1; i < placed.size(); ++i) {
        auto &pl = placed[i];
        long long d = std::min({std::llround(fps * 0.8), pl.clip->duration / 2, placed[i - 1].clip->duration / 2});
        if (d < 4) continue;
        bool chorusStart = false;
        for (auto &[t0, t1, kind] : structure)
            if (kind == "estribillo" && std::llabs(std::llround(t0 * fps) - pl.clip->start) <= 1) chorusStart = true;
        if (chorusStart && o.flashOnDrops) edit::addTransition(*s, pl.clip->id, "head", "flash", std::max(4LL, std::llround(fps * 0.3)), &p);
        else if (pl.sectionStart && o.transitions) edit::addTransition(*s, pl.clip->id, "head", "cross_dissolve", std::llround(fps), &p);
        else if (o.transitions && pl.energy < 0.35) edit::addTransition(*s, pl.clip->id, "head", "cross_dissolve", d, &p);
    }
    if (!placed.empty()) {
        // Fade in from black at the start; fade to black at the end.
        auto first = placed.front().clip;
        edit::addTransition(*s, first->id, "head", "dip_black", std::min(first->duration, std::llround(fps * 1.0)), &p);
        if (o.fadeOut) {
            auto last = placed.back().clip;
            auto &op = last->fixed("opacity").p("opacity");
            long long L = last->duration;
            // Black when the last note dies away (the file may carry silence after it).
            long long endRel = std::clamp(std::llround(a.musicEnd * fps) - last->start, 2LL, L - 1);
            long long fade = std::min(endRel - 1, std::llround(fps * 3.0));
            op.setKey(int(endRel - fade), 100.0, "ease");
            op.setKey(int(endRel), 0.0, "ease");
        }
    }
    if (o.sectionMarkers) {
        static const std::map<QString, QString> names{{"intro", "Intro"}, {"estrofa", "Estrofa"}, {"estribillo", "Estribillo"},
                                                      {"cierre", "Cierre"}, {"puente", "Puente"}};
        for (auto &[t0, t1, kind] : structure)
            edit::addMarker(*s, std::llround(t0 * fps), names.count(kind) ? names.at(kind) : kind,
                            QString("%1 BPM").arg(a.bpm, 0, 'f', 1));
    }
    s->normalize();
    return s;
}

QJsonObject optionsToJson(const PackageBuildOptions &o) {
    return QJsonObject{{"beats_per_cut", o.beatsPerCut}, {"adaptive", o.adaptive}, {"transitions", o.transitions},
                       {"beat_zoom", o.beatZoom},      {"flash", o.flashOnDrops}, {"ken_burns", o.kenBurns},
                       {"fade_out", o.fadeOut},        {"markers", o.sectionMarkers}};
}

PackageBuildOptions optionsFromJson(const QJsonObject &j) {
    PackageBuildOptions o;
    o.beatsPerCut = j.value("beats_per_cut").toInt(4);
    o.adaptive = j.value("adaptive").toBool(true);
    o.transitions = j.value("transitions").toBool(true);
    o.beatZoom = j.value("beat_zoom").toBool(false);
    o.flashOnDrops = j.value("flash").toBool(true);
    o.kenBurns = j.value("ken_burns").toBool(true);
    o.fadeOut = j.value("fade_out").toBool(true);
    o.sectionMarkers = j.value("markers").toBool(true);
    return o;
}

SequenceP buildPackageVideoclip(Project &p, const QString &bin, const PackageBuildOptions &o, const QString &replaceSeqId) {
    auto pkg = packageFromProject(p, bin);
    if (pkg.audioMediaId.isEmpty() || pkg.shots.empty()) throw std::runtime_error("No encuentro la canción o las fotos del paquete en el proyecto");
    auto a = analyseSong(pkg.audio);
    auto old = replaceSeqId.isEmpty() ? nullptr : p.sequenceById(replaceSeqId);
    PackageBuildOptions opts = o;
    if (old) opts.name = old->name;
    auto s = buildFromPackage(p, pkg, a, opts);
    s->extra["package"] = bin;
    s->extra["package_options"] = optionsToJson(o);
    if (old) {
        // Same identity as before, so nested uses and the open timeline keep pointing at it.
        p.sequences.erase(std::remove(p.sequences.begin(), p.sequences.end(), s), p.sequences.end());
        auto it = std::find(p.sequences.begin(), p.sequences.end(), old);
        s->id = old->id;
        s->name = old->name;
        *it = s;
    }
    p.activeSequence = s->id;
    return s;
}

}  // namespace mj
