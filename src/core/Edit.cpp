#include <set>
#include "Edit.h"
#include "Schema.h"

#include <QSet>
#include <algorithm>
#include <cmath>
#include <map>

namespace mj::edit {

using std::max;
using std::min;

static long long rnd(double x) { return std::llround(x); }

long long mediaLengthFrames(const Project &p, const Sequence &s, const MediaItem *m) {
    if (!m || m->kind == "image") return UNLIMITED;
    if (m->kind == "sequence") {
        auto nested = p.sequenceById(m->sequenceId);
        if (!nested) return 0;
        return (long long)std::ceil(double(nested->duration()) / nested->fps() * s.fps());
    }
    return (long long)std::floor(m->duration * s.fps() + 1e-6);
}

std::pair<long long, long long> sourceRoom(const Project &p, const Sequence &s, const Clip &c) {
    long long length = mediaLengthFrames(p, s, p.mediaById(c.mediaId).get());
    if (c.mediaId.isEmpty() && c.generator) length = UNLIMITED;
    if (length >= UNLIMITED) return {UNLIMITED, UNLIMITED};
    double before = double(c.sourceIn);
    double after = double(length) - c.sourceIn - c.duration * c.speed;
    long long bf = max(0LL, (long long)std::floor(before / c.speed + 1e-6));
    long long af = max(0LL, (long long)std::floor(after / c.speed + 1e-6));
    return c.reverse ? std::make_pair(af, bf) : std::make_pair(bf, af);
}

static void shiftKeys(Clip &c, double delta) {
    for (auto &e : c.allEffects())
        for (auto &[k, p] : e->params) p.shifted(delta);
}

static void trimHead(Clip &c, long long d) {
    if (!c.remap.empty() && !c.reverse) {
        if (d >= 0) {
            c.sourceIn = rnd(c.sourceFrame(double(d)));
            c.remap = c.cutRamp(double(d));
        } else {
            c.sourceIn = rnd(c.sourceIn + d * c.speedAt(0));
            for (auto &k : c.remap) k.first -= d;
        }
        c.start += d;
        c.duration -= d;
        shiftKeys(c, double(-d));
        return;
    }
    c.start += d;
    c.duration -= d;
    if (!c.reverse) c.sourceIn += rnd(d * c.speed);
    shiftKeys(c, double(-d));
}

static void trimTail(Clip &c, long long d) {
    c.duration -= d;
    if (c.reverse) c.sourceIn += rnd(d * c.speed);
}

static ClipP copyClip(const Clip &c) {
    auto n = c.clone();
    n->id = newId();
    for (auto &e : n->allEffects()) e->id = newId();
    return n;
}

static long long gapBefore(const Track &t, const Clip &c) {
    long long best = 0;
    bool any = false;
    for (auto &x : t.clips)
        if (x.get() != &c && x->end() <= c.start) {
            best = any ? max(best, x->end()) : x->end();
            any = true;
        }
    return c.start - (any ? best : 0);
}

static long long gapAfter(const Track &t, const Clip &c) {
    long long best = UNLIMITED;
    bool any = false;
    for (auto &x : t.clips)
        if (x.get() != &c && x->start >= c.end()) {
            best = any ? min(best, x->start) : x->start;
            any = true;
        }
    return any ? best - c.end() : UNLIMITED;
}

static std::vector<TrackP> unlocked(const Sequence &s, const std::vector<TrackP> *tracks) {
    std::vector<TrackP> out;
    for (auto &t : tracks ? *tracks : s.tracks())
        if (!t->locked) out.push_back(t);
    return out;
}

static bool contains(const std::vector<TrackP> &v, const TrackP &t) { return std::find(v.begin(), v.end(), t) != v.end(); }

static std::vector<TrackP> rippleTracks(const Sequence &s, const std::vector<TrackP> &also = {}) {
    std::vector<TrackP> out;
    for (auto &t : s.tracks())
        if (!t->locked && (t->sync || contains(also, t))) out.push_back(t);
    return out;
}

double fitScale(int mw, int mh, const Sequence &s) {
    if (!mw || !mh) return 100.0;
    return min(double(s.width) / mw, double(s.height) / mh) * 100.0;
}

static void removeClip(Track &t, const ClipP &c) { t.clips.erase(std::remove(t.clips.begin(), t.clips.end(), c), t.clips.end()); }

// ------------------------------------------------------------------ cutting
ClipP razor(Sequence &s, const QString &clipId, long long frame) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked || !(clip->start < frame && frame < clip->end())) return nullptr;
    long long rel = frame - clip->start;
    auto right = copyClip(*clip);
    // Bake the value at the cut so animation continues seamlessly across the edit.
    auto le = clip->allEffects(), re = right->allEffects();
    for (size_t i = 0; i < le.size() && i < re.size(); ++i) {
        for (auto &[name, lp] : le[i]->params) {
            if (lp.keys.empty()) continue;
            auto v = lp.at(double(rel));
            Param &rp = re[i]->params[name];
            rp.keys.clear();
            for (auto &k : lp.keys)
                if (k.frame >= rel) rp.keys.push_back(k);
            rp.shifted(double(-rel));
            if (rp.keys.empty() || rp.keys.front().frame != 0) rp.setKey(0, v);
            std::vector<Key> keep;
            for (auto &k : lp.keys)
                if (k.frame <= rel) keep.push_back(k);
            lp.keys = keep;
            if (lp.keys.empty() || lp.keys.back().frame != rel) lp.setKey(int(rel), v);
        }
    }
    long long leftDur = rel, rightDur = clip->duration - rel;
    if (!clip->remap.empty() && !clip->reverse) {
        right->sourceIn = rnd(clip->sourceFrame(double(rel)));
        right->remap = clip->cutRamp(double(rel));
    } else if (clip->reverse) {
        clip->sourceIn += rnd(rightDur * clip->speed);
    } else {
        right->sourceIn += rnd(rel * clip->speed);
    }
    clip->duration = leftDur;
    right->start = frame;
    right->duration = rightDur;
    track->clips.push_back(right);
    for (auto &tr : track->transitions)
        if (tr->clipA == clip->id) tr->clipA = right->id;
    s.normalize();
    return right;
}

std::vector<ClipP> razorLinked(Sequence &s, const QString &clipId, long long frame) {
    auto clip = s.find(clipId).second;
    if (!clip) return {};
    std::vector<ClipP> made;
    std::map<QString, QString> linkMap;
    for (auto &c : s.linked(clip)) {
        auto right = razor(s, c->id, frame);
        if (right) {
            made.push_back(right);
            if (!c->linkId.isEmpty()) {
                auto &l = linkMap[c->linkId];
                if (l.isEmpty()) l = newId();
                right->linkId = l;
            }
        }
    }
    return made;
}

int addEdit(Sequence &s, long long frame, const std::vector<TrackP> *tracks) {
    int n = 0;
    for (auto &t : unlocked(s, tracks)) {
        auto c = t->clipAt(frame);
        if (c && c->start < frame) {
            razor(s, c->id, frame);
            ++n;
        }
    }
    return n;
}

void clearRange(Sequence &s, Track &t, long long a, long long b) {
    if (t.locked || b <= a) return;
    auto clips = t.clips;
    for (auto &c : clips) {
        if (c->end() <= a || c->start >= b) continue;
        if (c->start >= a && c->end() <= b) {
            removeClip(t, c);
        } else if (c->start < a && c->end() > b) {
            razor(s, c->id, b);
            trimTail(*c, c->end() - a);
        } else if (c->start < a) {
            trimTail(*c, c->end() - a);
        } else {
            trimHead(*c, b - c->start);
        }
    }
    s.normalize();
}

static void shiftMarkers(Sequence &s, long long at, long long amount) {
    QJsonArray out;
    for (auto m : s.markers) {
        auto o = m.toObject();
        if (o.value("frame").toDouble() >= at) o["frame"] = o.value("frame").toDouble() + amount;
        out.append(o);
    }
    s.markers = out;
}

void insertSpace(Sequence &s, long long at, long long duration, const std::vector<TrackP> *tracks) {
    auto ts = tracks ? unlocked(s, tracks) : rippleTracks(s);
    for (auto &t : ts) {
        auto c = t->clipAt(at);
        if (c && c->start < at) razor(s, c->id, at);
        for (auto &x : t->clips)
            if (x->start >= at) x->start += duration;
    }
    shiftMarkers(s, at, duration);
    s.normalize();
}

// ------------------------------------------------------------------ placing media
std::pair<ClipP, ClipP> makeClipsForMedia(const Project &p, const Sequence &s, const MediaItem &m, long long at,
                                          long long srcIn, long long duration) {
    long long length = mediaLengthFrames(p, s, &m);
    if (duration < 0) {
        if (length >= UNLIMITED) duration = rnd(p.defaultStillSeconds * s.fps());
        else duration = max(1LL, length - srcIn);
    }
    QString link = newId();
    ClipP v, a;
    if (m.hasVideo || m.kind == "image") {
        v = Clip::make("video", m.id, at, duration, srcIn, m.name, link);
        double sc = fitScale(m.width, m.height, s);
        if (std::abs(sc - 100.0) > 0.001) v->fixed("motion").p("scale").value = std::round(sc * 1000) / 1000;
    }
    if (m.hasAudio) a = Clip::make("audio", m.id, at, duration, srcIn, m.name, link);
    if (!(v && a)) (v ? v : a)->linkId.clear();
    return {v, a};
}

std::vector<ClipP> placeMedia(Project &p, Sequence &s, const MediaItem &m, long long at, const QString &mode, int vIndex,
                              int aIndex, long long srcIn, long long srcOut) {
    if (srcIn < 0) srcIn = rnd(m.inPoint.value_or(0) * s.fps());
    if (srcOut < 0 && m.outPoint) srcOut = rnd(*m.outPoint * s.fps());
    long long duration = srcOut < 0 ? -1 : max(1LL, srcOut - srcIn);
    if (m.kind == "sequence" && m.sequenceId == s.id) throw EditError("Una secuencia no puede anidarse dentro de sí misma");
    auto [v, a] = makeClipsForMedia(p, s, m, at, srcIn, duration);
    if (!v && !a) throw EditError("El medio no tiene imagen ni sonido");
    std::vector<ClipP> made;
    if (vIndex < 0) vIndex = s.videoTarget;
    if (aIndex < 0) aIndex = s.audioTarget;
    long long dur = (v ? v : a)->duration;
    if (mode == "insert") insertSpace(s, at, dur);
    if (v) {
        while (vIndex >= int(s.videoTracks.size())) addTrack(s, "video");
        auto t = s.videoTracks[vIndex];
        if (t->locked) throw EditError(QString("La pista %1 está bloqueada").arg(t->name).toStdString());
        clearRange(s, *t, at, at + dur);
        t->clips.push_back(v);
        made.push_back(v);
    }
    if (a) {
        while (aIndex >= int(s.audioTracks.size())) addTrack(s, "audio");
        auto t = s.audioTracks[aIndex];
        if (t->locked) throw EditError(QString("La pista %1 está bloqueada").arg(t->name).toStdString());
        clearRange(s, *t, at, at + dur);
        t->clips.push_back(a);
        made.push_back(a);
    }
    s.normalize();
    return made;
}

ClipP addGenerator(Sequence &s, const QString &type, long long at, long long duration, int trackIndex, const QString &name) {
    auto gen = std::make_shared<Effect>(type);
    auto c = Clip::make("video", QString(), at, duration, 0, name.isEmpty() ? (gen->def() ? gen->def()->name : type) : name);
    c->generator = gen;
    int idx = trackIndex < 0 ? s.videoTarget : trackIndex;
    while (idx >= int(s.videoTracks.size())) addTrack(s, "video");
    auto t = s.videoTracks[idx];
    if (t->locked) throw EditError(QString("La pista %1 está bloqueada").arg(t->name).toStdString());
    clearRange(s, *t, at, at + duration);
    t->clips.push_back(c);
    s.normalize();
    return c;
}

// ------------------------------------------------------------------ removal
static long long maxLeftShift(const std::vector<TrackP> &tracks, long long at, long long wanted) {
    long long amount = wanted;
    for (auto &t : tracks) {
        ClipP first;
        for (auto &c : t->clips)
            if (c->start >= at && (!first || c->start < first->start)) first = c;
        if (first) amount = min(amount, gapBefore(*t, *first));
    }
    return max(0LL, amount);
}

static QJsonArray shiftTimed(const QJsonArray &items, long long at, long long amount) {
    QJsonArray out;
    for (auto v : items) {
        auto o = v.toObject();
        if (o.value("start").toDouble() >= at) {
            o["start"] = o.value("start").toDouble() - amount;
            o["end"] = o.value("end").toDouble() - amount;
        }
        out.append(o);
    }
    return out;
}

static void shiftLeft(Sequence &s, const std::vector<TrackP> &tracks, long long at, long long amount) {
    for (auto &t : tracks)
        for (auto &c : t->clips)
            if (c->start >= at) c->start -= amount;
    shiftMarkers(s, at, -amount);
    s.captions = shiftTimed(s.captions, at, amount);
    s.transcript = shiftTimed(s.transcript, at, amount);
}

static QJsonArray trimTimed(const QJsonArray &items, long long a, long long b, bool dropStartingInside) {
    QJsonArray keep;
    for (auto v : items) {
        auto it = v.toObject();
        double st = it.value("start").toDouble(), en = it.value("end").toDouble();
        if (dropStartingInside && a <= st && st < b) continue;
        if (en <= a || st >= b) keep.append(it);
        else if (st < a && en > b) {
            it["end"] = en - (b - a);
            keep.append(it);
        } else if (st < a) {
            it["end"] = double(a);
            keep.append(it);
        } else if (en > b) {
            it["start"] = double(b);
            keep.append(it);
        }
    }
    return keep;
}

static void cutTimed(Sequence &s, long long a, long long b) {
    s.captions = trimTimed(s.captions, a, b, false);
    s.transcript = trimTimed(s.transcript, a, b, true);
}

void deleteClips(Sequence &s, const QStringList &ids) {
    for (auto &cid : ids) {
        auto [t, c] = s.find(cid);
        if (c && !t->locked) removeClip(*t, c);
    }
    s.normalize();
}

long long rippleDelete(Sequence &s, const QStringList &ids) {
    std::vector<ClipP> clips;
    std::vector<TrackP> affected;
    for (auto &i : ids) {
        auto [t, c] = s.find(i);
        if (c && !t->locked) {
            clips.push_back(c);
            affected.push_back(t);
        }
    }
    if (clips.empty()) return 0;
    long long a = clips[0]->start, b = clips[0]->end();
    QStringList del;
    for (auto &c : clips) {
        a = min(a, c->start);
        b = max(b, c->end());
        del << c->id;
    }
    deleteClips(s, del);
    auto tracks = rippleTracks(s, affected);
    long long amount = maxLeftShift(tracks, b, b - a);
    shiftLeft(s, tracks, b, amount);
    s.normalize();
    return amount;
}

long long rippleDeleteGap(Sequence &s, const TrackP &track, long long frame) {
    if (track->clipAt(frame)) return 0;
    long long b = -1, a = 0;
    for (auto &c : track->clips) {
        if (c->start > frame && (b < 0 || c->start < b)) b = c->start;
        if (c->end() <= frame) a = max(a, c->end());
    }
    if (b < 0) return 0;
    auto tracks = rippleTracks(s, {track});
    long long amount = maxLeftShift(tracks, b, b - a);
    shiftLeft(s, tracks, b, amount);
    s.normalize();
    return amount;
}

void liftRange(Sequence &s, long long a, long long b, const std::vector<TrackP> *tracks) {
    for (auto &t : unlocked(s, tracks)) clearRange(s, *t, a, b);
    s.normalize();
}

long long extractRange(Sequence &s, long long a, long long b, const std::vector<TrackP> *tracks) {
    if (!tracks) cutTimed(s, a, b);
    liftRange(s, a, b, tracks);
    auto affected = rippleTracks(s, tracks ? *tracks : std::vector<TrackP>{});
    for (auto &t : affected) {
        auto c = t->clipAt(b);
        if (c && c->start < b) razor(s, c->id, b);
    }
    long long amount = maxLeftShift(affected, b, b - a);
    shiftLeft(s, affected, b, amount);
    s.normalize();
    return amount;
}

// ------------------------------------------------------------------ trim tools
long long trimEdge(const Project &p, Sequence &s, const QString &clipId, const QString &edge, long long delta) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return 0;
    auto [head, tail] = sourceRoom(p, s, *clip);
    if (edge == "head") {
        delta = max({delta, -head, -gapBefore(*track, *clip)});
        delta = min(delta, clip->duration - 1);
        trimHead(*clip, delta);
    } else {
        delta = min({delta, tail, gapAfter(*track, *clip)});
        delta = max(delta, 1 - clip->duration);
        trimTail(*clip, -delta);
    }
    s.normalize();
    return delta;
}

long long rippleTrim(const Project &p, Sequence &s, const QString &clipId, const QString &edge, long long delta) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return 0;
    std::vector<ClipP> group;
    std::vector<TrackP> groupTracks;
    for (auto &c : s.linked(clip)) {
        auto t = s.trackOf(c->id);
        if (!t->locked) {
            group.push_back(c);
            groupTracks.push_back(t);
        }
    }
    auto tracks = rippleTracks(s, groupTracks);
    long long at = clip->end();
    long long change = edge == "tail" ? delta : -delta;
    for (auto &c : group) {
        auto [head, tail] = sourceRoom(p, s, *c);
        long long room = edge == "tail" ? tail : head;
        change = max(min(change, room), 1 - c->duration);
    }
    if (change < 0) {
        std::vector<TrackP> others;
        for (auto &t : tracks)
            if (!contains(groupTracks, t)) others.push_back(t);
        change = -maxLeftShift(others, at, -change);
    }
    QSet<QString> ids;
    for (auto &c : group) ids.insert(c->id);
    for (auto &c : group) {
        if (edge == "tail") trimTail(*c, -change);
        else {
            long long old = c->start;
            trimHead(*c, -change);
            c->start = old;
        }
    }
    for (auto &t : tracks)
        for (auto &c : t->clips)
            if (!ids.contains(c->id) && c->start >= at) c->start += change;
    shiftMarkers(s, at, change);
    s.normalize();
    return change;
}

static ClipP neighbour(const Track &t, long long at, bool endsAt) {
    for (auto &c : t.clips)
        if ((endsAt ? c->end() : c->start) == at) return c;
    return nullptr;
}

long long rollTrim(const Project &p, Sequence &s, const QString &clipId, const QString &edge, long long delta) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return 0;
    ClipP a, b;
    if (edge == "tail") {
        a = clip;
        b = neighbour(*track, clip->end(), false);
    } else {
        a = neighbour(*track, clip->start, true);
        b = clip;
    }
    if (!a || !b) return trimEdge(p, s, clipId, edge, delta);
    long long aTail = sourceRoom(p, s, *a).second, bHead = sourceRoom(p, s, *b).first;
    delta = min({delta, aTail, b->duration - 1});
    delta = max({delta, -bHead, 1 - a->duration});
    trimTail(*a, -delta);
    trimHead(*b, delta);
    s.normalize();
    return delta;
}

long long slip(const Project &p, Sequence &s, const QString &clipId, long long delta) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return 0;
    long long length = mediaLengthFrames(p, s, p.mediaById(clip->mediaId).get());
    if (length >= UNLIMITED || clip->mediaId.isEmpty()) return 0;
    double used = clip->duration * clip->speed;
    long long newIn = (long long)max(0.0, min(double(length) - used, double(clip->sourceIn + delta)));
    delta = newIn - clip->sourceIn;
    clip->sourceIn = newIn;
    return delta;
}

long long slide(const Project &p, Sequence &s, const QString &clipId, long long delta) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return 0;
    auto prev = neighbour(*track, clip->start, true);
    auto nxt = neighbour(*track, clip->end(), false);
    if (prev) {
        delta = min(delta, sourceRoom(p, s, *prev).second);
        delta = max(delta, 1 - prev->duration);
    } else {
        delta = max(delta, -gapBefore(*track, *clip));
    }
    if (nxt) {
        delta = max(delta, -sourceRoom(p, s, *nxt).first);
        delta = min(delta, nxt->duration - 1);
    } else {
        delta = min(delta, gapAfter(*track, *clip));
    }
    if (prev) trimTail(*prev, -delta);
    if (nxt) trimHead(*nxt, delta);
    clip->start += delta;
    s.normalize();
    return delta;
}

long long rateStretch(const Project &, Sequence &s, const QString &clipId, const QString &edge, long long delta) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return 0;
    double used = clip->duration * clip->speed;
    long long newDur;
    if (edge == "tail") {
        delta = min(delta, gapAfter(*track, *clip));
        newDur = max(1LL, clip->duration + delta);
    } else {
        delta = max(delta, -gapBefore(*track, *clip));
        newDur = max(1LL, clip->duration - delta);
    }
    if (used / newDur > 100 || used / newDur < 0.01) return 0;
    if (edge != "tail") clip->start += clip->duration - newDur;
    double ratio = double(newDur) / clip->duration;
    for (auto &k : clip->remap) k.first *= ratio;
    for (auto &e : clip->allEffects())
        for (auto &[n, p] : e->params)
            for (auto &k : p.keys) k.frame = std::round(k.frame * ratio);
    clip->speed = used / newDur;
    clip->duration = newDur;
    s.normalize();
    return delta;
}

void setSpeed(const Project &p, Sequence &s, const QString &clipId, double speed, bool reverse, bool ripple, bool keepDuration) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return;
    speed = max(0.01, min(100.0, speed));
    double used = clip->rampDistance(double(clip->duration)) * clip->speed;
    clip->remap.clear();
    long long old = clip->duration;
    clip->reverse = reverse;
    if (keepDuration) {
        clip->speed = speed;
        long long length = mediaLengthFrames(p, s, p.mediaById(clip->mediaId).get());
        if (length < UNLIMITED && clip->sourceIn + clip->duration * speed > length)
            clip->duration = max(1LL, (long long)((length - clip->sourceIn) / speed));
    } else {
        long long nd = max(1LL, rnd(used / speed));
        clip->speed = speed;
        long long limit = gapAfter(*track, *clip) + old;
        if (!ripple && nd > limit) nd = limit;
        clip->duration = nd;
    }
    long long change = clip->duration - old;
    if (ripple && change) {
        long long at = clip->start + old;
        auto tracks = rippleTracks(s, {track});
        if (change < 0) {
            std::vector<TrackP> others;
            for (auto &t : tracks)
                if (t != track) others.push_back(t);
            change = -maxLeftShift(others, at, -change);
        }
        for (auto &t : tracks)
            for (auto &c : t->clips)
                if (c != clip && c->start >= at) c->start += change;
    }
    s.normalize();
}

const std::vector<std::pair<QString, std::vector<std::pair<double, double>>>> RAMP_PRESETS = {
    {QStringLiteral("Acelerar"), {{0.0, 100}, {1.0, 400}}},
    {QStringLiteral("Frenar"), {{0.0, 400}, {1.0, 100}}},
    {QStringLiteral("Cámara lenta en el centro"), {{0.0, 100}, {0.35, 100}, {0.45, 25}, {0.65, 25}, {0.75, 100}, {1.0, 100}}},
    {QStringLiteral("Acelerón en el centro"), {{0.0, 100}, {0.35, 100}, {0.45, 400}, {0.55, 400}, {0.65, 100}, {1.0, 100}}},
};

static std::vector<std::pair<double, double>> rampPoints(const std::vector<std::pair<double, double>> &pts, long long d) {
    double last = double(max(1LL, d - 1));
    std::vector<std::pair<double, double>> out;
    for (auto &[f, v] : pts) out.push_back({f * last, v});
    std::sort(out.begin(), out.end());
    return out;
}

long long setRamp(const Project &p, Sequence &s, const QString &clipId, const std::vector<std::pair<double, double>> &points, bool fit) {
    auto clip = s.find(clipId).second;
    if (!clip) return 0;
    if (clip->reverse) throw EditError("Las rampas de velocidad no funcionan en clips invertidos.");
    for (auto &[f, v] : points)
        if (v <= 0) throw EditError("La velocidad de la rampa tiene que ser mayor que cero.");
    std::vector<ClipP> clips;
    for (auto &c : s.linked(clip))
        if (!s.trackOf(c->id)->locked) clips.push_back(c);
    auto media = p.mediaById(clip->mediaId);
    long long length = media ? mediaLengthFrames(p, s, media.get()) : UNLIMITED;
    double room = double(length - clip->sourceIn);
    long long duration = clip->duration;
    auto needed = [&](long long d) {
        Clip probe;
        probe.duration = d;
        probe.speed = clip->speed;
        probe.remap = rampPoints(points, d);
        return probe.rampDistance(double(d)) * clip->speed;
    };
    if (length < UNLIMITED && needed(duration) > room + 0.5) {
        if (!fit)
            throw EditError(QString("A la rampa le faltan %1 s de material al final del clip.")
                                .arg((needed(duration) - room) / s.fps(), 0, 'f', 1)
                                .toStdString());
        long long lo = 1, hi = duration;
        while (lo < hi) {
            long long mid = (lo + hi + 1) / 2;
            if (needed(mid) <= room + 0.5) lo = mid;
            else hi = mid - 1;
        }
        duration = lo;
    }
    for (auto &c : clips) {
        c->duration = duration;
        c->remap = rampPoints(points, duration);
    }
    s.normalize();
    return duration;
}

void clearRamp(Sequence &s, const QString &clipId) {
    auto clip = s.find(clipId).second;
    if (clip)
        for (auto &c : s.linked(clip)) c->remap.clear();
}

long long rippleTrimToPlayhead(Sequence &s, long long frame, const QString &edge, const std::vector<TrackP> *tracks) {
    auto ts = unlocked(s, tracks);
    std::vector<ClipP> under;
    for (auto &t : ts)
        if (auto c = t->clipAt(frame)) under.push_back(c);
    if (under.empty()) return 0;
    long long a, b;
    if (edge == "head") {
        a = under[0]->start;
        for (auto &c : under) a = min(a, c->start);
        b = frame;
    } else {
        a = frame;
        b = under[0]->end();
        for (auto &c : under) b = max(b, c->end());
    }
    if (b <= a) return 0;
    for (auto &t : ts) clearRange(s, *t, a, b);
    auto ripple = rippleTracks(s, ts);
    long long amount = maxLeftShift(ripple, b, b - a);
    shiftLeft(s, ripple, b, amount);
    s.normalize();
    return amount;
}

long long linkedEdit(const SingleEdit &fn, const Project &p, Sequence &s, const QString &clipId, long long delta) {
    auto clip = s.find(clipId).second;
    if (!clip) return 0;
    QStringList ids;
    for (auto &c : s.linked(clip)) ids << c->id;
    for (auto &cid : ids) {
        auto trial = Sequence::fromJson(s.toJson());
        long long allowed = fn(p, *trial, cid, delta);
        if ((delta >= 0) == (allowed >= 0)) delta = std::abs(allowed) < std::abs(delta) ? allowed : delta;
        else delta = 0;
    }
    for (auto &cid : ids) fn(p, s, cid, delta);
    return delta;
}

// ------------------------------------------------------------------ moving
static int clampTrackDelta(const std::vector<TrackP> &lst, const std::vector<TrackP> &tracks, int d) {
    if (tracks.empty() || d == 0) return 0;
    std::vector<int> idx;
    for (auto &t : tracks) idx.push_back(int(std::find(lst.begin(), lst.end(), t) - lst.begin()));
    d = max(d, -*std::min_element(idx.begin(), idx.end()));
    d = min(d, int(lst.size()) - 1 - *std::max_element(idx.begin(), idx.end()));
    for (int i : idx)
        if (lst[i + d]->locked) return 0;
    return d;
}

QStringList moveClips(Sequence &s, const QStringList &ids, long long delta, int dv, int da, bool insert) {
    std::vector<std::pair<TrackP, ClipP>> entries;
    for (auto &cid : ids) {
        auto [t, c] = s.find(cid);
        if (c && !t->locked) entries.push_back({t, c});
    }
    if (entries.empty()) return {};
    long long minStart = entries[0].second->start;
    std::vector<TrackP> vts, ats;
    for (auto &[t, c] : entries) {
        minStart = min(minStart, c->start);
        (t->kind == "video" ? vts : ats).push_back(t);
    }
    delta = max(delta, -minStart);
    dv = clampTrackDelta(s.videoTracks, vts, dv);
    da = clampTrackDelta(s.audioTracks, ats, da);
    std::vector<std::pair<TrackP, ClipP>> placed;
    for (auto &[t, c] : entries) {
        removeClip(*t, c);
        auto &lst = s.listFor(t->kind);
        int idx = int(std::find(lst.begin(), lst.end(), t) - lst.begin()) + (t->kind == "video" ? dv : da);
        c->start += delta;
        placed.push_back({lst[idx], c});
    }
    if (insert) {
        long long a = placed[0].second->start, b = placed[0].second->end();
        for (auto &[t, c] : placed) {
            a = min(a, c->start);
            b = max(b, c->end());
        }
        insertSpace(s, a, b - a);
    }
    for (auto &[t, c] : placed)
        if (!t->locked) clearRange(s, *t, c->start, c->end());
    QStringList out;
    for (auto &[t, c] : placed) {
        t->clips.push_back(c);
        out << c->id;
    }
    s.normalize();
    return out;
}

QStringList duplicateClips(Sequence &s, const QStringList &ids, long long delta, int dv, int da) {
    if (delta == 0 && dv == 0 && da == 0) return {};
    std::map<QString, QString> linkMap;
    QStringList made;
    for (auto &cid : ids) {
        auto [t, c] = s.find(cid);
        if (!c) continue;
        auto d = copyClip(*c);
        if (!d->linkId.isEmpty()) {
            auto &l = linkMap[d->linkId];
            if (l.isEmpty()) l = newId();
            d->linkId = l;
        }
        t->clips.push_back(d);
        made << d->id;
    }
    s.normalize();
    return moveClips(s, made, delta, dv, da);
}

QString linkClips(Sequence &s, const QStringList &ids) {
    QString link = newId();
    for (auto &cid : ids)
        if (auto c = s.find(cid).second) c->linkId = link;
    return link;
}

void unlinkClips(Sequence &s, const QStringList &ids) {
    for (auto &cid : ids)
        if (auto c = s.find(cid).second)
            for (auto &o : s.linked(c)) o->linkId.clear();
}

QJsonObject copyPayload(const Sequence &s, const QStringList &ids) {
    QJsonArray items;
    long long origin = -1, end = 0;
    for (auto &cid : ids) {
        auto [t, c] = s.find(cid);
        if (!c) continue;
        items.append(QJsonObject{{"clip", c->toJson()}, {"track", s.indexOf(t)}});
        origin = origin < 0 ? c->start : min(origin, c->start);
        end = max(end, c->end());
    }
    if (origin < 0) origin = 0;
    return {{"items", items}, {"origin", double(origin)}, {"span", double(end - origin)}};
}

QStringList paste(Sequence &s, const QJsonObject &payload, long long at, bool insert) {
    auto items = payload.value("items").toArray();
    if (items.isEmpty()) return {};
    if (insert) insertSpace(s, at, (long long)payload.value("span").toDouble());
    QStringList made;
    std::map<QString, QString> linkMap;
    long long origin = (long long)payload.value("origin").toDouble();
    for (auto iv : items) {
        auto it = iv.toObject();
        auto c = Clip::fromJson(it.value("clip").toObject());
        c->id = newId();
        for (auto &e : c->allEffects()) e->id = newId();
        if (!c->linkId.isEmpty()) {
            auto &l = linkMap[c->linkId];
            if (l.isEmpty()) l = newId();
            c->linkId = l;
        }
        c->start = c->start - origin + at;
        int idx = it.value("track").toInt();
        while (idx >= int(s.listFor(c->kind).size())) addTrack(s, c->kind);
        auto t = s.listFor(c->kind)[idx];
        if (t->locked) continue;
        clearRange(s, *t, c->start, c->end());
        t->clips.push_back(c);
        made << c->id;
    }
    s.normalize();
    return made;
}

void pasteAttributes(Sequence &s, const Clip &source, const QStringList &ids, bool keyframes) {
    for (auto &cid : ids) {
        auto c = s.find(cid).second;
        if (!c || c->kind != source.kind) continue;
        std::vector<EffectP> fx;
        for (auto &e : source.effects) {
            auto copy = e->clone(true);
            if (!keyframes)
                for (auto &[n, p] : copy->params) p.keys.clear();
            fx.push_back(copy);
        }
        c->effects = fx;
    }
}

MediaP nest(Project &p, Sequence &s, const QStringList &idsList, const QString &name) {
    QSet<QString> ids(idsList.begin(), idsList.end());
    std::vector<std::pair<TrackP, ClipP>> entries;
    for (auto &t : s.tracks()) {
        if (t->locked) continue;
        for (auto &c : t->clips)
            if (ids.contains(c->id)) entries.push_back({t, c});
    }
    if (entries.empty()) return nullptr;
    long long a = entries[0].second->start, b = entries[0].second->end();
    for (auto &[t, c] : entries) {
        a = min(a, c->start);
        b = max(b, c->end());
    }
    auto inner = std::make_shared<Sequence>(false);
    inner->name = name.isEmpty() ? QString("Secuencia anidada %1").arg(p.sequences.size() + 1) : name;
    inner->width = s.width;
    inner->height = s.height;
    inner->fpsNum = s.fpsNum;
    inner->fpsDen = s.fpsDen;
    inner->sampleRate = s.sampleRate;
    for (auto &t : s.videoTracks) inner->videoTracks.push_back(std::make_shared<Track>("video", t->name));
    for (auto &t : s.audioTracks) inner->audioTracks.push_back(std::make_shared<Track>("audio", t->name));
    bool hasV = false, hasA = false;
    int tv = -1, ta = -1;
    for (auto &[t, c] : entries) {
        int idx = s.indexOf(t);
        inner->listFor(t->kind)[idx]->clips.push_back(c);
        removeClip(*t, c);
        c->start -= a;
        if (t->kind == "video") {
            hasV = true;
            tv = tv < 0 ? idx : min(tv, idx);
        } else {
            hasA = true;
            ta = ta < 0 ? idx : min(ta, idx);
        }
    }
    for (auto &t : s.tracks()) {
        std::vector<TransitionP> kept;
        for (auto &tr : t->transitions) {
            bool inside = (tr->clipA.isEmpty() || ids.contains(tr->clipA)) && (tr->clipB.isEmpty() || ids.contains(tr->clipB));
            if (inside) inner->listFor(t->kind)[s.indexOf(t)]->transitions.push_back(tr);
            else kept.push_back(tr);
        }
        t->transitions = kept;
    }
    inner->normalize();
    p.addSequence(inner);
    auto media = p.media.back();
    media->hasVideo = hasV;
    media->hasAudio = hasA;
    QString link = hasV && hasA ? newId() : QString();
    long long dur = b - a;
    if (hasV) {
        auto t = s.videoTracks[tv];
        clearRange(s, *t, a, b);
        t->clips.push_back(Clip::make("video", media->id, a, dur, 0, inner->name, link));
    }
    if (hasA) {
        auto t = s.audioTracks[ta];
        clearRange(s, *t, a, b);
        t->clips.push_back(Clip::make("audio", media->id, a, dur, 0, inner->name, link));
    }
    s.normalize();
    return media;
}

// ------------------------------------------------------------------ transitions
TransitionP addTransition(Sequence &s, const QString &clipId, const QString &edge, const QString &type, long long duration,
                          const Project *p) {
    auto [track, clip] = s.find(clipId);
    if (!clip || track->locked) return nullptr;
    ClipP a, b;
    if (edge == "tail") {
        a = clip;
        b = neighbour(*track, clip->end(), false);
    } else {
        a = neighbour(*track, clip->start, true);
        b = clip;
    }
    QString aid = a ? a->id : QString(), bid = b ? b->id : QString();
    track->transitions.erase(std::remove_if(track->transitions.begin(), track->transitions.end(),
                                            [&](const TransitionP &t) { return t->clipA == aid && t->clipB == bid; }),
                             track->transitions.end());
    duration = max(2LL, duration);
    if (a && b) {
        duration = min(duration, a->duration + b->duration);
        if (p) {
            long long tail = sourceRoom(*p, s, *a).second, head = sourceRoom(*p, s, *b).first;
            long long half = min({duration / 2, tail, head});
            if (half < 1) half = duration / 2;  // no handles: the renderer freezes the last/first frame
            duration = max(2LL, half * 2);
        }
    } else {
        duration = min(duration, clip->duration);
    }
    auto tr = std::make_shared<Transition>();
    tr->id = newId();
    tr->type = type;
    tr->clipA = aid;
    tr->clipB = bid;
    tr->duration = duration;
    track->transitions.push_back(tr);
    s.normalize();
    return tr;
}

void removeTransition(Sequence &s, const QString &tid) {
    for (auto &t : s.tracks())
        t->transitions.erase(std::remove_if(t->transitions.begin(), t->transitions.end(),
                                            [&](const TransitionP &x) { return x->id == tid; }),
                             t->transitions.end());
}

int addDefaultTransitions(const Project &p, Sequence &s, long long frame, const QString &kind, int trackIndex,
                          const QStringList &clipIds) {
    auto &tracks = s.listFor(kind);
    QString type = kind == "video" ? p.defaultVideoTransition : p.defaultAudioTransition;
    long long dur = p.defaultTransitionFrames;
    int done = 0;
    if (!clipIds.isEmpty()) {
        for (auto &cid : clipIds) {
            auto c = s.find(cid).second;
            if (!c || c->kind != kind) continue;
            for (auto edge : {"head", "tail"})
                if (addTransition(s, cid, edge, type, dur, &p)) ++done;
        }
        return done;
    }
    int idx = trackIndex >= 0 ? trackIndex : (kind == "video" ? s.videoTarget : s.audioTarget);
    if (idx >= int(tracks.size())) return 0;
    auto t = tracks[idx];
    long long best = -1;
    QString cid, edge;
    for (auto &c : t->clips) {
        for (auto [d, e] : {std::make_pair(std::abs(c->start - frame), QString("head")),
                            std::make_pair(std::abs(c->end() - frame), QString("tail"))})
            if (best < 0 || d < best) {
                best = d;
                cid = c->id;
                edge = e;
            }
    }
    if (best < 0) return 0;
    return addTransition(s, cid, edge, type, dur, &p) ? 1 : 0;
}

// ------------------------------------------------------------------ tracks and markers
TrackP addTrack(Sequence &s, const QString &kind, const QString &name) {
    auto &lst = s.listFor(kind);
    auto t = std::make_shared<Track>(kind, name.isEmpty() ? QString("%1%2").arg(kind == "video" ? "V" : "A").arg(lst.size() + 1) : name);
    lst.push_back(t);
    return t;
}

void deleteTrack(Sequence &s, const QString &trackId) {
    for (auto *lst : {&s.videoTracks, &s.audioTracks})
        for (size_t i = 0; i < lst->size(); ++i)
            if ((*lst)[i]->id == trackId) {
                if (lst->size() == 1) throw EditError("La secuencia necesita al menos una pista de cada tipo");
                lst->erase(lst->begin() + i);
                s.videoTarget = std::min(s.videoTarget, int(s.videoTracks.size()) - 1);
                s.audioTarget = std::min(s.audioTarget, int(s.audioTracks.size()) - 1);
                return;
            }
}

QJsonObject addMarker(Sequence &s, long long frame, const QString &name, const QString &comment, const QString &color,
                      long long duration) {
    for (auto m : s.markers)
        if ((long long)m.toObject().value("frame").toDouble() == frame) return m.toObject();
    QJsonObject m{{"id", newId()}, {"frame", double(frame)}, {"name", name}, {"comment", comment},
                  {"color", color}, {"duration", double(duration)}};
    std::vector<QJsonObject> v;
    for (auto x : s.markers) v.push_back(x.toObject());
    v.push_back(m);
    std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.value("frame").toDouble() < b.value("frame").toDouble(); });
    QJsonArray out;
    for (auto &x : v) out.append(x);
    s.markers = out;
    return m;
}

std::vector<long long> editPoints(const Sequence &s, const std::vector<TrackP> *tracks) {
    std::set<long long> pts;
    for (auto &t : tracks ? *tracks : s.tracks())
        for (auto &c : t->clips) {
            pts.insert(c->start);
            pts.insert(c->end());
        }
    return {pts.begin(), pts.end()};
}

std::vector<long long> snapPoints(const Sequence &s, const QSet<QString> &exclude, bool playhead) {
    std::set<long long> pts{0};
    for (auto &t : s.tracks())
        for (auto &c : t->clips)
            if (!exclude.contains(c->id)) {
                pts.insert(c->start);
                pts.insert(c->end());
            }
    for (auto m : s.markers) pts.insert((long long)m.toObject().value("frame").toDouble());
    if (playhead) pts.insert(s.playhead);
    if (s.inPoint) pts.insert(*s.inPoint);
    if (s.outPoint) pts.insert(*s.outPoint);
    return {pts.begin(), pts.end()};
}

}  // namespace mj::edit
