#include "Model.h"
#include "Schema.h"

#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mj {

QString newId() { return QUuid::createUuid().toString(QUuid::Id128).left(12); }
double smoothstep(double t) { return t * t * (3 - 2 * t); }

QString jsonToString(const QJsonObject &o, bool indented) {
    return QString::fromUtf8(QJsonDocument(o).toJson(indented ? QJsonDocument::Indented : QJsonDocument::Compact));
}
QJsonObject stringToJson(const QString &s) { return QJsonDocument::fromJson(s.toUtf8()).object(); }

static QJsonValue optInt(const std::optional<long long> &v) { return v ? QJsonValue(double(*v)) : QJsonValue(); }
static std::optional<long long> readOptInt(const QJsonValue &v) {
    if (v.isNull() || v.isUndefined()) return std::nullopt;
    return (long long)std::llround(v.toDouble());
}
static QJsonValue optD(const std::optional<double> &v) { return v ? QJsonValue(*v) : QJsonValue(); }
static std::optional<double> readOptD(const QJsonValue &v) {
    if (v.isNull() || v.isUndefined()) return std::nullopt;
    return v.toDouble();
}
static QString strOrEmpty(const QJsonValue &v) { return v.isString() ? v.toString() : QString(); }
static QJsonValue strOrNull(const QString &s) { return s.isEmpty() ? QJsonValue() : QJsonValue(s); }
static long long ll(const QJsonValue &v, long long def = 0) { return v.isDouble() ? std::llround(v.toDouble()) : def; }

// Removes known keys from a copy of the object, leaving what this version does not understand.
static QJsonObject leftover(QJsonObject o, std::initializer_list<const char *> known) {
    for (auto k : known) o.remove(QLatin1String(k));
    return o;
}
static void merge(QJsonObject &dst, const QJsonObject &extra) {
    for (auto it = extra.begin(); it != extra.end(); ++it)
        if (!dst.contains(it.key())) dst.insert(it.key(), it.value());
}

// ------------------------------------------------------------------ Param
QJsonValue Param::at(double frame) const {
    if (keys.empty()) return value;
    if (frame <= keys.front().frame) return keys.front().value;
    if (frame >= keys.back().frame) return keys.back().value;
    size_t i = 0;
    while (i + 1 < keys.size() && keys[i + 1].frame <= frame) ++i;
    const Key &a = keys[i], &b = keys[i + 1];
    if (a.interp == "hold" || !a.value.isDouble() || !b.value.isDouble()) return a.value;
    double t = (frame - a.frame) / std::max(1e-9, b.frame - a.frame);
    if (a.interp == "ease") t = smoothstep(t);
    return a.value.toDouble() + (b.value.toDouble() - a.value.toDouble()) * t;
}

void Param::setKey(int frame, const QJsonValue &v, const QString &interp) {
    for (auto &k : keys)
        if (k.frame == frame) {
            k.value = v;
            if (!interp.isEmpty()) k.interp = interp;
            return;
        }
    keys.push_back({double(frame), v, interp.isEmpty() ? QStringLiteral("linear") : interp});
    std::sort(keys.begin(), keys.end(), [](const Key &a, const Key &b) { return a.frame < b.frame; });
}

void Param::removeKey(int frame) {
    keys.erase(std::remove_if(keys.begin(), keys.end(), [&](const Key &k) { return k.frame == frame; }), keys.end());
}

void Param::set(int frame, const QJsonValue &v) {
    if (!keys.empty()) setKey(frame, v);
    else value = v;
}

void Param::shifted(double d) {
    for (auto &k : keys) k.frame += d;
}

QJsonObject Param::toJson() const {
    QJsonObject o{{"v", value}};
    if (!keys.empty()) {
        QJsonArray ks;
        for (auto &k : keys) {
            double f = k.frame;
            QJsonValue fv = (f == std::floor(f)) ? QJsonValue(double((long long)f)) : QJsonValue(f);
            ks.append(QJsonArray{fv, k.value, k.interp});
        }
        o["k"] = ks;
    }
    return o;
}

Param Param::fromJson(const QJsonObject &o) {
    Param p(o.value("v"));
    for (auto kv : o.value("k").toArray()) {
        auto a = kv.toArray();
        Key k;
        k.frame = a.at(0).toDouble();
        k.value = a.at(1);
        k.interp = a.size() > 2 ? a.at(2).toString("linear") : "linear";
        p.keys.push_back(k);
    }
    return p;
}

// ------------------------------------------------------------------ Effect
Effect::Effect(const QString &t, const QString &i) : id(i.isEmpty() ? newId() : i), type(t) {
    if (auto d = def())
        for (auto &pd : d->params) params.emplace(pd.name, Param(pd.def));
}
const EffectDef *Effect::def() const { return Schema::instance().effect(type); }
Param &Effect::p(const QString &name) {
    auto it = params.find(name);
    if (it == params.end()) it = params.emplace(name, Param(QJsonValue(0.0))).first;
    return it->second;
}
const Param *Effect::param(const QString &name) const {
    auto it = params.find(name);
    return it == params.end() ? nullptr : &it->second;
}
double Effect::num(const QString &name, double frame) const {
    auto q = param(name);
    if (!q) return 0;
    auto v = q->at(frame);
    return v.isBool() ? (v.toBool() ? 1.0 : 0.0) : v.toDouble();
}
QString Effect::str(const QString &name, double frame) const {
    auto q = param(name);
    return q ? q->at(frame).toString() : QString();
}
bool Effect::flag(const QString &name, double frame) const {
    auto q = param(name);
    if (!q) return false;
    auto v = q->at(frame);
    return v.isBool() ? v.toBool() : v.toDouble() > 0.5;
}
QJsonObject Effect::toJson() const {
    QJsonObject ps;
    for (auto &[k, v] : params) ps[k] = v.toJson();
    return {{"id", id}, {"type", type}, {"enabled", enabled}, {"params", ps}};
}
EffectP Effect::fromJson(const QJsonObject &o) {
    auto e = std::make_shared<Effect>();
    e->id = o.value("id").toString();
    if (e->id.isEmpty()) e->id = newId();
    e->type = o.value("type").toString();
    e->enabled = o.value("enabled").toBool(true);
    auto ps = o.value("params").toObject();
    for (auto it = ps.begin(); it != ps.end(); ++it) e->params[it.key()] = Param::fromJson(it.value().toObject());
    if (auto d = e->def())
        for (auto &pd : d->params)
            if (!e->params.count(pd.name)) e->params.emplace(pd.name, Param(pd.def));
    return e;
}
EffectP Effect::clone(bool newIds) const {
    auto e = fromJson(toJson());
    if (newIds) e->id = newId();
    return e;
}

// ------------------------------------------------------------------ Clip
Clip::Clip() : id(newId()) {}

ClipP Clip::make(const QString &kind, const QString &mediaId, long long start, long long duration, long long sourceIn,
                 const QString &name, const QString &linkId) {
    auto c = std::make_shared<Clip>();
    c->kind = kind;
    c->mediaId = mediaId;
    c->start = start;
    c->duration = duration;
    c->sourceIn = sourceIn;
    c->name = name;
    c->linkId = linkId;
    if (kind == "video") {
        c->effects.push_back(std::make_shared<Effect>("motion"));
        c->effects.push_back(std::make_shared<Effect>("opacity"));
    } else {
        c->effects.push_back(std::make_shared<Effect>("volume"));
        c->effects.push_back(std::make_shared<Effect>("pan"));
    }
    return c;
}

Effect &Clip::fixed(const QString &type) {
    for (auto &e : effects)
        if (e->type == type) return *e;
    // Old or hand-made projects may lack a fixed effect: add it rather than fail.
    effects.insert(effects.begin(), std::make_shared<Effect>(type));
    return *effects.front();
}
const Effect *Clip::fixedC(const QString &type) const {
    for (auto &e : effects)
        if (e->type == type) return e.get();
    return nullptr;
}
Effect *Clip::findEffect(const QString &eid) {
    for (auto &e : effects)
        if (e->id == eid) return e.get();
    if (generator && generator->id == eid) return generator.get();
    return nullptr;
}
std::vector<EffectP> Clip::allEffects() const {
    std::vector<EffectP> out;
    if (generator) out.push_back(generator);
    out.insert(out.end(), effects.begin(), effects.end());
    return out;
}

// Source frames travelled from the clip start to `rel` at 100 % = 1 per frame: the area under the speed curve.
double Clip::rampDistance(double rel) const {
    if (remap.empty()) return rel;
    const size_t n = remap.size();
    std::vector<double> t(n), v(n), c(n, 0.0), slope(n, 0.0);
    for (size_t i = 0; i < n; ++i) {
        t[i] = remap[i].first;
        v[i] = remap[i].second / 100.0;
    }
    for (size_t i = 1; i < n; ++i) c[i] = c[i - 1] + (v[i - 1] + v[i]) / 2 * (t[i] - t[i - 1]);
    for (size_t i = 0; i + 1 < n; ++i) slope[i] = (v[i + 1] - v[i]) / std::max(t[i + 1] - t[i], 1e-9);
    auto F = [&](double x) {
        if (x < t[0]) return v[0] * (x - t[0]);
        size_t i = std::upper_bound(t.begin(), t.end(), x) - t.begin();
        i = i == 0 ? 0 : i - 1;
        double dx = x - t[i];
        bool inside = i < n - 1;
        return c[i] + v[i] * dx + (inside ? 0.5 * slope[i] * dx * dx : 0.0);
    };
    return F(rel) - F(0.0);
}

double Clip::sourceFrame(double rel) const {
    if (reverse) return sourceIn + (rampDistance(double(duration - 1)) - rampDistance(rel)) * speed;
    return sourceIn + rampDistance(rel) * speed;
}

static double interp(double x, const std::vector<std::pair<double, double>> &pts) {
    if (pts.empty()) return 100;
    if (x <= pts.front().first) return pts.front().second;
    if (x >= pts.back().first) return pts.back().second;
    for (size_t i = 0; i + 1 < pts.size(); ++i)
        if (x <= pts[i + 1].first) {
            double t = (x - pts[i].first) / std::max(1e-9, pts[i + 1].first - pts[i].first);
            return pts[i].second + (pts[i + 1].second - pts[i].second) * t;
        }
    return pts.back().second;
}

double Clip::speedAt(double rel) const { return remap.empty() ? speed : speed * interp(rel, remap) / 100.0; }
long long Clip::sourceLengthUsed() const { return (long long)std::ceil(rampDistance(double(duration)) * speed); }

std::vector<std::pair<double, double>> Clip::cutRamp(double rel) const {
    if (remap.empty()) return {};
    std::vector<std::pair<double, double>> out{{0.0, interp(rel, remap)}};
    for (auto &k : remap)
        if (k.first > rel) out.push_back({k.first - rel, k.second});
    return out;
}

QJsonObject Clip::toJson() const {
    QJsonArray rm, fx;
    for (auto &k : remap) rm.append(QJsonArray{k.first, k.second});
    for (auto &e : effects) fx.append(e->toJson());
    QJsonObject o{{"id", id},
                  {"kind", kind},
                  {"media_id", strOrNull(mediaId)},
                  {"start", double(start)},
                  {"duration", double(duration)},
                  {"source_in", double(sourceIn)},
                  {"name", name},
                  {"speed", speed},
                  {"reverse", reverse},
                  {"enabled", enabled},
                  {"link_id", strOrNull(linkId)},
                  {"label", label},
                  {"markers", markers},
                  {"angle", angle ? QJsonValue(*angle) : QJsonValue()},
                  {"remap", rm},
                  {"effects", fx},
                  {"generator", generator ? QJsonValue(generator->toJson()) : QJsonValue()}};
    merge(o, extra);
    return o;
}

ClipP Clip::fromJson(const QJsonObject &o) {
    auto c = std::make_shared<Clip>();
    c->id = o.value("id").toString();
    if (c->id.isEmpty()) c->id = newId();
    c->kind = o.value("kind").toString("video");
    c->mediaId = strOrEmpty(o.value("media_id"));
    c->start = ll(o.value("start"));
    c->duration = ll(o.value("duration"), 1);
    c->sourceIn = ll(o.value("source_in"));
    c->name = o.value("name").toString();
    c->speed = o.value("speed").toDouble(1.0);
    c->reverse = o.value("reverse").toBool();
    c->enabled = o.value("enabled").toBool(true);
    c->linkId = strOrEmpty(o.value("link_id"));
    c->label = o.value("label");
    if (c->label.isUndefined()) c->label = QJsonValue();
    c->markers = o.value("markers").toArray();
    if (o.value("angle").isDouble()) c->angle = o.value("angle").toInt();
    for (auto k : o.value("remap").toArray()) {
        auto a = k.toArray();
        c->remap.push_back({a.at(0).toDouble(), a.at(1).toDouble()});
    }
    std::sort(c->remap.begin(), c->remap.end());
    if (o.contains("effects")) {
        for (auto e : o.value("effects").toArray()) c->effects.push_back(Effect::fromJson(e.toObject()));
    } else if (c->kind == "video") {
        c->effects = {std::make_shared<Effect>("motion"), std::make_shared<Effect>("opacity")};
    } else {
        c->effects = {std::make_shared<Effect>("volume"), std::make_shared<Effect>("pan")};
    }
    if (o.value("generator").isObject()) c->generator = Effect::fromJson(o.value("generator").toObject());
    c->extra = leftover(o, {"id", "kind", "media_id", "start", "duration", "source_in", "name", "speed", "reverse",
                            "enabled", "link_id", "label", "markers", "angle", "remap", "effects", "generator"});
    return c;
}

ClipP Clip::clone() const { return fromJson(toJson()); }

// ------------------------------------------------------------------ Transition
QJsonObject Transition::toJson() const {
    QJsonObject o{{"id", id},           {"type", type},       {"clip_a", strOrNull(clipA)}, {"clip_b", strOrNull(clipB)},
                  {"duration", double(duration)}, {"align", align}, {"direction", direction}};
    merge(o, extra);
    return o;
}
TransitionP Transition::fromJson(const QJsonObject &o) {
    auto t = std::make_shared<Transition>();
    t->id = o.value("id").toString(newId());
    t->type = o.value("type").toString("cross_dissolve");
    t->clipA = strOrEmpty(o.value("clip_a"));
    t->clipB = strOrEmpty(o.value("clip_b"));
    t->duration = ll(o.value("duration"), 25);
    t->align = o.value("align").toString("center");
    t->direction = o.value("direction").toString("left");
    t->extra = leftover(o, {"id", "type", "clip_a", "clip_b", "duration", "align", "direction"});
    return t;
}

// ------------------------------------------------------------------ Track
Track::Track() : id(newId()) {}
Track::Track(const QString &k, const QString &n) : id(newId()), kind(k), name(n) {}

void Track::sort() {
    std::stable_sort(clips.begin(), clips.end(), [](const ClipP &a, const ClipP &b) { return a->start < b->start; });
}
ClipP Track::clipAt(long long f) const {
    for (auto &c : clips)
        if (c->start <= f && f < c->end()) return c;
    return nullptr;
}
ClipP Track::clipById(const QString &cid) const {
    if (cid.isEmpty()) return nullptr;
    for (auto &c : clips)
        if (c->id == cid) return c;
    return nullptr;
}
std::optional<std::pair<long long, long long>> Track::transitionRange(const Transition &tr) const {
    auto a = clipById(tr.clipA), b = clipById(tr.clipB);
    if (!a && !b) return std::nullopt;
    long long s;
    if (a && b) {
        long long cut = a->end();
        if (tr.align == "start") s = cut;
        else if (tr.align == "end") s = cut - tr.duration;
        else s = cut - tr.duration / 2;
    } else if (a) {
        s = a->end() - tr.duration;
    } else {
        s = b->start;
    }
    return std::make_pair(s, s + tr.duration);
}
QJsonObject Track::toJson() const {
    QJsonArray cs, ts, fx;
    for (auto &c : clips) cs.append(c->toJson());
    for (auto &t : transitions) ts.append(t->toJson());
    for (auto &e : effects) fx.append(e->toJson());
    QJsonObject o{{"id", id},       {"kind", kind},         {"name", name},     {"muted", muted},
                  {"solo", solo},   {"locked", locked},     {"sync", sync},     {"volume", volume.toJson()},
                  {"pan", pan.toJson()}, {"effects", fx},   {"surround", surround}, {"clips", cs},
                  {"transitions", ts}};
    merge(o, extra);
    return o;
}
TrackP Track::fromJson(const QJsonObject &o) {
    auto t = std::make_shared<Track>();
    t->id = o.value("id").toString(newId());
    t->kind = o.value("kind").toString("video");
    t->name = o.value("name").toString();
    for (auto c : o.value("clips").toArray()) t->clips.push_back(Clip::fromJson(c.toObject()));
    for (auto c : o.value("transitions").toArray()) t->transitions.push_back(Transition::fromJson(c.toObject()));
    t->muted = o.value("muted").toBool();
    t->solo = o.value("solo").toBool();
    t->locked = o.value("locked").toBool();
    t->sync = o.value("sync").toBool(true);
    t->volume = o.contains("volume") ? Param::fromJson(o.value("volume").toObject()) : Param(QJsonValue(0.0));
    t->pan = o.contains("pan") ? Param::fromJson(o.value("pan").toObject()) : Param(QJsonValue(0.0));
    for (auto e : o.value("effects").toArray()) t->effects.push_back(Effect::fromJson(e.toObject()));
    t->surround = o.value("surround").toObject();
    t->extra = leftover(o, {"id", "kind", "name", "muted", "solo", "locked", "sync", "volume", "pan", "effects",
                            "surround", "clips", "transitions"});
    return t;
}

// ------------------------------------------------------------------ Sequence
static QJsonObject defaultCaptionStyle() {
    return {{"show", true},   {"size", 4.5},     {"position", 88.0}, {"color", "#ffffff"},
            {"background", true}, {"font", "Arial"}, {"bold", true}};
}

Sequence::Sequence(bool defaultTracks) : id(newId()), captionStyle(defaultCaptionStyle()) {
    if (defaultTracks)
        for (int i = 1; i <= 3; ++i) {
            videoTracks.push_back(std::make_shared<Track>("video", QString("V%1").arg(i)));
            audioTracks.push_back(std::make_shared<Track>("audio", QString("A%1").arg(i)));
        }
}
std::vector<TrackP> Sequence::tracks() const {
    auto v = videoTracks;
    v.insert(v.end(), audioTracks.begin(), audioTracks.end());
    return v;
}
long long Sequence::duration() const {
    long long d = 0;
    for (auto &t : tracks())
        for (auto &c : t->clips) d = std::max(d, c->end());
    return d;
}
std::vector<ClipP> Sequence::allClips() const {
    std::vector<ClipP> v;
    for (auto &t : tracks()) v.insert(v.end(), t->clips.begin(), t->clips.end());
    return v;
}
std::pair<TrackP, ClipP> Sequence::find(const QString &cid) const {
    for (auto &t : tracks())
        if (auto c = t->clipById(cid)) return {t, c};
    return {nullptr, nullptr};
}
TrackP Sequence::trackById(const QString &tid) const {
    for (auto &t : tracks())
        if (t->id == tid) return t;
    return nullptr;
}
std::vector<ClipP> Sequence::linked(const ClipP &c) const {
    if (!c) return {};
    if (c->linkId.isEmpty()) return {c};
    std::vector<ClipP> out;
    for (auto &x : allClips())
        if (x->linkId == c->linkId) out.push_back(x);
    return out;
}
int Sequence::indexOf(const TrackP &t) const {
    const auto &lst = t->kind == "video" ? videoTracks : audioTracks;
    for (size_t i = 0; i < lst.size(); ++i)
        if (lst[i] == t) return int(i);
    return -1;
}

static QJsonArray sortedTimed(const QJsonArray &items, bool strict) {
    std::vector<QJsonObject> v;
    for (auto it : items) {
        auto o = it.toObject();
        double s = o.value("start").toDouble(), e = o.value("end").toDouble();
        if (strict ? e > s : e >= s) v.push_back(o);
    }
    std::stable_sort(v.begin(), v.end(), [](const QJsonObject &a, const QJsonObject &b) {
        double as = a.value("start").toDouble(), bs = b.value("start").toDouble();
        return as != bs ? as < bs : a.value("end").toDouble() < b.value("end").toDouble();
    });
    QJsonArray out;
    for (auto &o : v) out.append(o);
    return out;
}

void Sequence::normalize() {
    for (auto &t : tracks()) {
        t->sort();
        std::vector<TransitionP> keep;
        for (auto &tr : t->transitions) {
            auto a = t->clipById(tr->clipA), b = t->clipById(tr->clipB);
            if (!tr->clipA.isEmpty() && !a) continue;
            if (!tr->clipB.isEmpty() && !b) continue;
            if (!a && !b) continue;
            if (a && b && a->end() != b->start) continue;
            keep.push_back(tr);
        }
        t->transitions = keep;
    }
    captions = sortedTimed(captions, true);
    transcript = sortedTimed(transcript, false);
    for (size_t i = 0; i < videoTracks.size(); ++i)
        if (videoTracks[i]->name.isEmpty()) videoTracks[i]->name = QString("V%1").arg(i + 1);
    for (size_t i = 0; i < audioTracks.size(); ++i)
        if (audioTracks[i]->name.isEmpty()) audioTracks[i]->name = QString("A%1").arg(i + 1);
}

QJsonObject Sequence::toJson() const {
    QJsonArray vt, at, me;
    for (auto &t : videoTracks) vt.append(t->toJson());
    for (auto &t : audioTracks) at.append(t->toJson());
    for (auto &e : masterEffects) me.append(e->toJson());
    QJsonObject o{{"id", id},
                  {"name", name},
                  {"width", width},
                  {"height", height},
                  {"fps_num", fpsNum},
                  {"fps_den", fpsDen},
                  {"sample_rate", sampleRate},
                  {"video_tracks", vt},
                  {"audio_tracks", at},
                  {"markers", markers},
                  {"in_point", optInt(inPoint)},
                  {"out_point", optInt(outPoint)},
                  {"playhead", double(playhead)},
                  {"master_db", masterDb.toJson()},
                  {"master_effects", me},
                  {"start_tc", double(startTc)},
                  {"video_target", videoTarget},
                  {"audio_target", audioTarget},
                  {"captions", captions},
                  {"caption_style", captionStyle},
                  {"transcript", transcript},
                  {"audio_layout", audioLayout}};
    merge(o, extra);
    return o;
}
SequenceP Sequence::fromJson(const QJsonObject &o) {
    auto s = std::make_shared<Sequence>(false);
    s->id = o.value("id").toString(newId());
    s->name = o.value("name").toString("Secuencia 1");
    s->width = o.value("width").toInt(1920);
    s->height = o.value("height").toInt(1080);
    s->fpsNum = o.value("fps_num").toInt(25);
    s->fpsDen = std::max(1, o.value("fps_den").toInt(1));
    s->sampleRate = o.value("sample_rate").toInt(48000);
    for (auto t : o.value("video_tracks").toArray()) s->videoTracks.push_back(Track::fromJson(t.toObject()));
    for (auto t : o.value("audio_tracks").toArray()) s->audioTracks.push_back(Track::fromJson(t.toObject()));
    if (!o.contains("video_tracks"))
        for (int i = 1; i <= 3; ++i) s->videoTracks.push_back(std::make_shared<Track>("video", QString("V%1").arg(i)));
    if (!o.contains("audio_tracks"))
        for (int i = 1; i <= 3; ++i) s->audioTracks.push_back(std::make_shared<Track>("audio", QString("A%1").arg(i)));
    s->markers = o.value("markers").toArray();
    s->inPoint = readOptInt(o.value("in_point"));
    s->outPoint = readOptInt(o.value("out_point"));
    s->playhead = ll(o.value("playhead"));
    s->masterDb = o.contains("master_db") ? Param::fromJson(o.value("master_db").toObject()) : Param(QJsonValue(0.0));
    for (auto e : o.value("master_effects").toArray()) s->masterEffects.push_back(Effect::fromJson(e.toObject()));
    s->startTc = ll(o.value("start_tc"));
    s->videoTarget = o.value("video_target").toInt();
    s->audioTarget = o.value("audio_target").toInt();
    s->captions = o.value("captions").toArray();
    auto st = defaultCaptionStyle();
    auto given = o.value("caption_style").toObject();
    for (auto it = given.begin(); it != given.end(); ++it) st[it.key()] = it.value();
    s->captionStyle = st;
    s->transcript = o.value("transcript").toArray();
    auto lay = o.value("audio_layout").toString("stereo");
    s->audioLayout = (lay == "5.1") ? lay : "stereo";
    s->extra = leftover(o, {"id", "name", "width", "height", "fps_num", "fps_den", "sample_rate", "video_tracks",
                            "audio_tracks", "markers", "in_point", "out_point", "playhead", "master_db",
                            "master_effects", "start_tc", "video_target", "audio_target", "captions",
                            "caption_style", "transcript", "audio_layout"});
    return s;
}

// ------------------------------------------------------------------ MediaItem
MediaItem::MediaItem() : id(newId()) {}
QJsonObject MediaItem::toJson() const {
    QJsonObject o{{"id", id},
                  {"kind", kind},
                  {"path", path},
                  {"name", name},
                  {"width", width},
                  {"height", height},
                  {"fps", fps},
                  {"duration", duration},
                  {"has_video", hasVideo},
                  {"has_audio", hasAudio},
                  {"channels", channels},
                  {"sample_rate", sampleRate},
                  {"sequence_id", strOrNull(sequenceId)},
                  {"bin", bin},
                  {"in_point", optD(inPoint)},
                  {"out_point", optD(outPoint)},
                  {"codec", codec},
                  {"label", label},
                  {"ai_generated", aiGenerated}};
    merge(o, extra);
    return o;
}
MediaP MediaItem::fromJson(const QJsonObject &o) {
    auto m = std::make_shared<MediaItem>();
    m->id = o.value("id").toString(newId());
    m->kind = o.value("kind").toString("video");
    m->path = o.value("path").toString();
    m->name = o.value("name").toString();
    m->width = o.value("width").toInt();
    m->height = o.value("height").toInt();
    m->fps = o.value("fps").toDouble();
    m->duration = o.value("duration").toDouble();
    m->hasVideo = o.value("has_video").toBool();
    m->hasAudio = o.value("has_audio").toBool();
    m->channels = o.value("channels").toInt();
    m->sampleRate = o.value("sample_rate").toInt();
    m->sequenceId = strOrEmpty(o.value("sequence_id"));
    m->bin = o.value("bin").toString();
    m->inPoint = readOptD(o.value("in_point"));
    m->outPoint = readOptD(o.value("out_point"));
    m->codec = o.value("codec").toString();
    m->label = o.value("label");
    if (m->label.isUndefined()) m->label = QJsonValue();
    m->aiGenerated = o.value("ai_generated").toBool();
    m->extra = leftover(o, {"id", "kind", "path", "name", "width", "height", "fps", "duration", "has_video",
                            "has_audio", "channels", "sample_rate", "sequence_id", "bin", "in_point", "out_point",
                            "codec", "label", "ai_generated"});
    return m;
}

// ------------------------------------------------------------------ Project
Project::Project() : id(newId()) {}
SequenceP Project::sequence() const {
    for (auto &s : sequences)
        if (s->id == activeSequence) return s;
    return sequences.empty() ? nullptr : sequences.front();
}
MediaP Project::mediaById(const QString &mid) const {
    if (mid.isEmpty()) return nullptr;
    for (auto &m : media)
        if (m->id == mid) return m;
    return nullptr;
}
SequenceP Project::sequenceById(const QString &sid) const {
    for (auto &s : sequences)
        if (s->id == sid) return s;
    return nullptr;
}
SequenceP Project::addSequence(SequenceP seq) {
    sequences.push_back(seq);
    auto m = std::make_shared<MediaItem>();
    m->kind = "sequence";
    m->name = seq->name;
    m->sequenceId = seq->id;
    m->width = seq->width;
    m->height = seq->height;
    m->fps = seq->fps();
    m->hasVideo = m->hasAudio = true;
    media.push_back(m);
    if (activeSequence.isEmpty()) activeSequence = seq->id;
    return seq;
}
QJsonObject Project::toJson() const {
    QJsonArray ms, ss;
    for (auto &m : media) ms.append(m->toJson());
    for (auto &s : sequences) ss.append(s->toJson());
    QJsonObject o{{"format", "montaje-project"},
                  {"version", FORMAT_VERSION},
                  {"id", id},
                  {"name", name},
                  {"media", ms},
                  {"sequences", ss},
                  {"active_sequence", strOrNull(activeSequence)},
                  {"bins", QJsonArray::fromStringList(bins)},
                  {"default_video_transition", defaultVideoTransition},
                  {"default_audio_transition", defaultAudioTransition},
                  {"default_transition_frames", defaultTransitionFrames},
                  {"default_still_seconds", defaultStillSeconds},
                  {"ai_script", aiScript}};
    merge(o, extra);
    return o;
}
ProjectP Project::fromJson(const QJsonObject &o) {
    if (o.value("format").toString("montaje-project") != "montaje-project")
        throw std::runtime_error("No es un proyecto de Montaje");
    if (o.value("version").toInt(1) > FORMAT_VERSION)
        throw std::runtime_error("El proyecto se creó con una versión más reciente");
    auto p = std::make_shared<Project>();
    p->id = o.value("id").toString(newId());
    p->name = o.value("name").toString(QStringLiteral("Sin título"));
    for (auto m : o.value("media").toArray()) p->media.push_back(MediaItem::fromJson(m.toObject()));
    for (auto s : o.value("sequences").toArray()) p->sequences.push_back(Sequence::fromJson(s.toObject()));
    p->activeSequence = strOrEmpty(o.value("active_sequence"));
    for (auto b : o.value("bins").toArray()) p->bins << b.toString();
    p->defaultVideoTransition = o.value("default_video_transition").toString("cross_dissolve");
    p->defaultAudioTransition = o.value("default_audio_transition").toString("constant_power");
    p->defaultTransitionFrames = o.value("default_transition_frames").toInt(25);
    p->defaultStillSeconds = o.value("default_still_seconds").toDouble(5.0);
    p->aiScript = o.value("ai_script");
    if (p->aiScript.isUndefined()) p->aiScript = QJsonValue();
    p->extra = leftover(o, {"format", "version", "id", "name", "media", "sequences", "active_sequence", "bins",
                            "default_video_transition", "default_audio_transition", "default_transition_frames",
                            "default_still_seconds", "ai_script"});
    return p;
}
void Project::save(const QString &path) const {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) throw std::runtime_error(("No se pudo guardar: " + path).toStdString());
    f.write(QJsonDocument(toJson()).toJson(QJsonDocument::Indented));
    if (!f.commit()) throw std::runtime_error(("No se pudo guardar: " + path).toStdString());
}
ProjectP Project::load(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(("No se pudo abrir: " + path).toStdString());
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError) throw std::runtime_error("El archivo del proyecto está dañado");
    return fromJson(doc.object());
}
ProjectP Project::clone() const { return fromJson(toJson()); }

}  // namespace mj
