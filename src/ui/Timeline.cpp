#include "Timeline.h"
#include "MediaCache.h"
#include "Player.h"
#include "Theme.h"
#include "core/Edit.h"
#include "core/Schema.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace mj {

using namespace edit;

static QColor labelColor(const QJsonValue &label, const QColor &fallback) {
    static const std::map<QString, QColor> colors{
        {"violeta", QColor(0x8e, 0x6b, 0xd8)}, {"iris", QColor(0x6a, 0x63, 0xc9)}, {"caribe", QColor(0x2f, 0xa8, 0x9a)},
        {"lavanda", QColor(0xb0, 0x90, 0xe0)}, {"cerúleo", QColor(0x3d, 0x8f, 0xd6)}, {"bosque", QColor(0x3b, 0x9e, 0x5a)},
        {"rosa", QColor(0xd6, 0x6b, 0xa4)}, {"mango", QColor(0xe0, 0x95, 0x3a)}, {"rojo", QColor(0xd0, 0x4b, 0x4b)},
        {"amarillo", QColor(0xd8, 0xc0, 0x3a)}, {"azul", QColor(0x3d, 0x6f, 0xd6)}, {"verde", QColor(0x5a, 0xb0, 0x4a)}};
    if (label.isString()) {
        QString s = label.toString().toLower();
        if (colors.count(s)) return colors.at(s);
        QColor c(label.toString());
        if (c.isValid()) return c;
    }
    return fallback;
}

TimelineCanvas::TimelineCanvas(Doc *doc, QWidget *parent) : QWidget(parent), doc_(doc) {
    setAcceptDrops(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(120);
    connect(doc_, &Doc::changed, this, [this] { update(); });
    connect(doc_, &Doc::selectionChanged, this, [this] { update(); });
    connect(doc_, &Doc::playheadMoved, this, [this] { update(); });
    connect(&MediaCache::instance(), &MediaCache::ready, this, [this] { update(); });
}

void TimelineCanvas::setTool(Tool t) {
    tool_ = t;
    setCursorFor(mapFromGlobal(QCursor::pos()), QApplication::keyboardModifiers());
}

std::vector<TimelineCanvas::Row> TimelineCanvas::rows() const {
    std::vector<Row> out;
    auto s = doc_->seq();
    if (!s) return out;
    int y = rulerH_ - y0_;
    for (int i = int(s->videoTracks.size()) - 1; i >= 0; --i) {
        out.push_back({s->videoTracks[size_t(i)], true, y, trackH_, i});
        y += trackH_;
    }
    y += gapH_;
    for (int i = 0; i < int(s->audioTracks.size()); ++i) {
        out.push_back({s->audioTracks[size_t(i)], false, y, trackH_, i});
        y += trackH_;
    }
    return out;
}

int TimelineCanvas::contentHeight() const {
    auto s = doc_->seq();
    if (!s) return 0;
    return int(s->videoTracks.size() + s->audioTracks.size()) * trackH_ + gapH_ + 40;
}

void TimelineCanvas::setTrackHeight(int h) {
    trackH_ = std::clamp(h, 26, 160);
    update();
    emit scrolled();
}

const TimelineCanvas::Row *TimelineCanvas::rowAt(int y) const {
    static thread_local std::vector<Row> cache;
    cache = rows();
    for (auto &r : cache)
        if (y >= r.y && y < r.y + r.h) return &r;
    return nullptr;
}

TrackP TimelineCanvas::trackAtY(int y, bool *isVideo) const {
    auto r = rowAt(y);
    if (!r) return nullptr;
    if (isVideo) *isVideo = r->video;
    return r->track;
}

ClipP TimelineCanvas::clipAt(const QPoint &p, const Row **row) const {
    if (p.x() < headerW_ || p.y() < rulerH_) return nullptr;
    auto r = rowAt(p.y());
    if (row) *row = r;
    if (!r) return nullptr;
    double f = frameAtX(p.x());
    for (auto &c : r->track->clips)
        if (f >= c->start && f < c->end()) return c;
    return nullptr;
}

QString TimelineCanvas::edgeAt(const QPoint &p, ClipP &clip) const {
    if (p.x() < headerW_ || p.y() < rulerH_) return {};
    auto r = rowAt(p.y());
    if (!r) return {};
    const double tol = 6;
    ClipP best;
    QString edge;
    double bestD = tol + 1;
    for (auto &c : r->track->clips) {
        double xa = xAt(double(c->start)), xb = xAt(double(c->end()));
        if (xb - xa < 14) continue;  // too small to grab an edge: the whole clip moves
        double da = std::abs(p.x() - xa), db = std::abs(p.x() - xb);
        if (da <= tol && da < bestD && p.x() >= xa - 1) bestD = da, best = c, edge = "head";
        if (db <= tol && db < bestD && p.x() <= xb + 1) bestD = db, best = c, edge = "tail";
    }
    clip = best;
    return edge;
}

TransitionP TimelineCanvas::transitionAt(const QPoint &p) const {
    auto r = rowAt(p.y());
    if (!r || p.y() > r->y + r->h * 0.45) return nullptr;
    double f = frameAtX(p.x());
    for (auto &tr : r->track->transitions)
        if (auto rg = r->track->transitionRange(*tr); rg && f >= rg->first && f < rg->second) return tr;
    return nullptr;
}

long long TimelineCanvas::snapped(long long f, const QSet<QString> &exclude, bool *hit) const {
    if (hit) *hit = false;
    if (!snap_ || QApplication::keyboardModifiers() & Qt::AltModifier) return f;
    auto s = doc_->seq();
    if (!s) return f;
    auto pts = snapPoints(*s, exclude, true);
    pts.push_back(doc_->playhead());
    double tolFrames = 8.0 / ppf_;
    long long best = f;
    double bd = tolFrames + 1;
    for (auto pt : pts)
        if (std::abs(double(pt - f)) <= tolFrames && std::abs(double(pt - f)) < bd) bd = std::abs(double(pt - f)), best = pt;
    if (hit) *hit = best != f || bd == 0;
    return best;
}

void TimelineCanvas::setZoom(double ppf, double anchor) {
    double oldPpf = ppf_;
    ppf_ = std::clamp(ppf, 0.005, 60.0);
    if (anchor >= 0) {
        double ax = xAt(anchor);
        (void)oldPpf;
        x0_ = std::max(0.0, anchor - (ax - headerW_) / ppf_);
    }
    update();
    emit scrolled();
}

void TimelineCanvas::zoomBy(double factor) {
    double anchor = double(doc_->playhead());
    double px = xAt(anchor);
    if (px < headerW_ || px > width()) anchor = frameAtX(headerW_ + (width() - headerW_) / 2.0);
    double old = ppf_;
    ppf_ = std::clamp(ppf_ * factor, 0.005, 60.0);
    double ax = headerW_ + (anchor - x0_) * old;
    x0_ = std::max(0.0, anchor - (ax - headerW_) / ppf_);
    update();
    emit scrolled();
}

void TimelineCanvas::zoomToFit() {
    auto s = doc_->seq();
    long long d = s ? std::max(1LL, s->duration()) : 250;
    ppf_ = std::clamp((width() - headerW_ - 40.0) / double(d), 0.005, 60.0);
    x0_ = 0;
    update();
    emit scrolled();
}

void TimelineCanvas::setScrollFrame(double f) {
    x0_ = std::max(0.0, f);
    update();
}

void TimelineCanvas::setScrollY(int y) {
    y0_ = std::max(0, y);
    update();
}

void TimelineCanvas::ensurePlayheadVisible(bool page) {
    double x = xAt(double(doc_->playhead()));
    double w = width() - headerW_;
    if (x < headerW_ || x > width() - 10) {
        x0_ = page ? double(doc_->playhead()) - 0.05 * w / ppf_ : double(doc_->playhead()) - w / ppf_ / 2;
        x0_ = std::max(0.0, x0_);
        update();
        emit scrolled();
    }
}

QStringList TimelineCanvas::selectedIds() const { return QStringList(doc_->selection().begin(), doc_->selection().end()); }

QStringList TimelineCanvas::withLinked(const QStringList &ids) const {
    auto s = doc_->seq();
    if (!linked_ || !s || (QApplication::keyboardModifiers() & Qt::AltModifier && drag_ == Drag::None)) return ids;
    QSet<QString> out(ids.begin(), ids.end());
    for (auto &id : ids)
        if (auto c = s->find(id).second)
            for (auto &l : s->linked(c)) out.insert(l->id);
    return QStringList(out.begin(), out.end());
}

// ------------------------------------------------------------------ painting
void TimelineCanvas::paintRuler(QPainter &p) {
    auto s = doc_->seq();
    QRect r(headerW_, 0, width() - headerW_, rulerH_);
    p.fillRect(r, QColor(0x20, 0x20, 0x23));
    p.fillRect(QRect(0, 0, headerW_, rulerH_), QColor(0x1d, 0x1d, 0x20));
    if (!s) return;
    double fps = s->fps();
    // Tick spacing: the smallest "nice" step at least 70 px apart.
    static const double steps[] = {1, 2, 5, 10, 25, 50, 125, 250, 500, 1500, 3000, 7500, 15000, 45000, 90000};
    double base = std::max(1.0, std::round(fps));
    double step = steps[0];
    for (double st : steps) {
        double frames = st <= 10 ? st : st / 25.0 * base;
        step = frames;
        if (frames * ppf_ >= 80) break;
    }
    p.setFont(QFont(font().family(), 8));
    long long first = (long long)std::floor(x0_ / step) * (long long)step;
    for (double f = double(first); xAt(f) < width(); f += step) {
        double x = xAt(f);
        if (x < headerW_) continue;
        p.setPen(QColor(0x5a, 0x5a, 0x64));
        p.drawLine(QPointF(x, rulerH_ - 12), QPointF(x, rulerH_));
        p.setPen(theme::dim);
        p.drawText(QPointF(x + 3, 12), timecode((long long)f, fps));
        for (int k = 1; k < 5; ++k) {
            double xx = xAt(f + step * k / 5);
            p.setPen(QColor(0x3a, 0x3a, 0x40));
            p.drawLine(QPointF(xx, rulerH_ - 5), QPointF(xx, rulerH_));
        }
    }
    // In/out work area.
    if (s->inPoint || s->outPoint) {
        double a = xAt(double(s->inPoint.value_or(0))), b = xAt(double(s->outPoint.value_or(s->duration())));
        p.fillRect(QRectF(std::max<double>(a, headerW_), rulerH_ - 9, b - std::max<double>(a, headerW_), 6), QColor(0x3d, 0x9b, 0xff, 90));
    }
    // Render bar: frames cached in the player are green.
    if (player_) {
        double lastX = -1;
        for (auto f : cached_) {
            double x = xAt(double(f));
            if (x < headerW_ || x > width()) continue;
            if (std::abs(x - lastX) < 0.5) continue;
            p.fillRect(QRectF(x, rulerH_ - 3, std::max(1.0, ppf_), 3), theme::rendered);
            lastX = x;
        }
    }
    // Sequence markers.
    for (const auto &mv : s->markers) {
        QJsonObject m = mv.toObject();
        double x = xAt(m.value("frame").toDouble());
        if (x < headerW_ || x > width()) continue;
        QColor c = labelColor(m.value("color"), QColor(0x5a, 0xc8, 0x6a));
        QPainterPath path;
        path.moveTo(x - 5, 14);
        path.lineTo(x + 5, 14);
        path.lineTo(x + 5, 20);
        path.lineTo(x, 25);
        path.lineTo(x - 5, 20);
        path.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(path);
        double dur = m.value("duration").toDouble();
        if (dur > 0) p.fillRect(QRectF(x, 14, dur * ppf_, 4), c);
        if (!m.value("name").toString().isEmpty() && ppf_ * 30 > 40) {
            p.setPen(c.lighter(140));
            p.drawText(QPointF(x + 7, 22), m.value("name").toString());
        }
    }
}

void TimelineCanvas::paintHeader(QPainter &p, const Row &r) {
    QRect hr(0, r.y, headerW_, r.h);
    auto s = doc_->seq();
    bool target = r.video ? s->videoTarget == r.index : s->audioTarget == r.index;
    p.fillRect(hr.adjusted(0, 0, 0, -1), QColor(0x26, 0x26, 0x2a));
    // Source patch / target.
    QRect tgt(4, r.y + 4, 26, 18);
    p.setPen(Qt::NoPen);
    p.setBrush(target ? theme::accent : QColor(0x33, 0x33, 0x3a));
    p.drawRoundedRect(tgt, 3, 3);
    p.setPen(target ? Qt::white : theme::dim);
    p.setFont(QFont(font().family(), 8, QFont::DemiBold));
    p.drawText(tgt, Qt::AlignCenter, QString("%1%2").arg(r.video ? "V" : "A").arg(r.index + 1));
    // Toggles.
    int x = 36;
    auto toggle = [&](const QString &icon, bool on, const QColor &onColor) {
        QRect b(x, r.y + 4, 20, 18);
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(onColor);
            p.drawRoundedRect(b, 3, 3);
        }
        theme::icon(icon, on ? QColor(Qt::white) : theme::dim, 16).paint(&p, b.adjusted(2, 1, -2, -1));
        x += 22;
    };
    toggle(r.track->locked ? "lock" : "unlock", r.track->locked, QColor(0x8a, 0x5a, 0x2a));
    if (r.video) {
        toggle(r.track->muted ? "eye_off" : "eye", r.track->muted, QColor(0x55, 0x55, 0x5e));
    } else {
        QRect m(x, r.y + 4, 20, 18);
        p.setPen(Qt::NoPen);
        p.setBrush(r.track->muted ? QColor(0x3d, 0xa0, 0x5a) : QColor(0x33, 0x33, 0x3a));
        p.drawRoundedRect(m, 3, 3);
        p.setPen(r.track->muted ? Qt::white : theme::dim);
        p.drawText(m, Qt::AlignCenter, "M");
        x += 22;
        QRect so(x, r.y + 4, 20, 18);
        p.setPen(Qt::NoPen);
        p.setBrush(r.track->solo ? QColor(0xd8, 0xb0, 0x3a) : QColor(0x33, 0x33, 0x3a));
        p.drawRoundedRect(so, 3, 3);
        p.setPen(r.track->solo ? Qt::black : theme::dim);
        p.drawText(so, Qt::AlignCenter, "S");
        x += 22;
    }
    p.setPen(theme::text);
    p.setFont(QFont(font().family(), 8));
    QString name = r.track->name.isEmpty() ? QString("%1%2").arg(r.video ? "Vídeo " : "Audio ").arg(r.index + 1) : r.track->name;
    if (r.h >= 40) p.drawText(QRect(8, r.y + 24, headerW_ - 12, r.h - 26), Qt::AlignLeft | Qt::AlignTop, p.fontMetrics().elidedText(name, Qt::ElideRight, headerW_ - 14));
    else p.drawText(QRect(x + 4, r.y + 4, headerW_ - x - 8, 18), Qt::AlignVCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, headerW_ - x - 10));
    p.setPen(QColor(0x18, 0x18, 0x1a));
    p.drawLine(0, r.y + r.h - 1, width(), r.y + r.h - 1);
    p.drawLine(headerW_ - 1, r.y, headerW_ - 1, r.y + r.h);
}

void TimelineCanvas::paintClip(QPainter &p, const Row &r, const Clip &c) {
    double xa = xAt(double(c.start)), xb = xAt(double(c.end()));
    if (xb < headerW_ || xa > width()) return;
    QRectF rc(xa, r.y + 1, std::max(1.0, xb - xa), r.h - 3);
    auto proj = doc_->project();
    auto media = proj->mediaById(c.mediaId);
    QColor base = c.generator ? theme::genClip : (media && media->kind == "sequence") ? theme::seqClip
                                                  : r.video ? theme::videoClip : theme::audioClip;
    base = labelColor(c.label, base);
    if (!c.enabled) base = QColor(0x48, 0x48, 0x50);
    bool sel = doc_->selection().contains(c.id);
    p.save();
    p.setClipRect(QRectF(headerW_, r.y, width() - headerW_, r.h));
    QPainterPath shape;
    shape.addRoundedRect(rc, 3, 3);
    QLinearGradient g(rc.topLeft(), rc.bottomLeft());
    g.setColorAt(0, base.lighter(sel ? 135 : 112));
    g.setColorAt(1, base.darker(sel ? 105 : 125));
    p.fillPath(shape, g);
    // Thumbnail at the head of video clips.
    if (r.video && media && media->kind != "sequence" && !c.generator && rc.width() > 30 && r.h > 30) {
        double secs = double(c.sourceIn) / std::max(1.0, doc_->seq()->fps());
        QImage th = MediaCache::instance().thumb(media->path, media->kind == "image" ? 0.0 : std::floor(secs));
        if (!th.isNull() && th.width() > 1) {
            double h = rc.height() - 16;
            double w = h * th.width() / th.height();
            QRectF tr(rc.left() + 1, rc.top() + 15, std::min(w, rc.width() - 2), h);
            p.setOpacity(c.enabled ? 0.95 : 0.4);
            p.drawImage(tr, th, QRectF(0, 0, th.width() * tr.width() / w, th.height()));
            p.setOpacity(1);
        }
    }
    // Waveform on audio clips.
    if (!r.video && media && media->hasAudio && rc.width() > 4) {
        if (auto *pk = MediaCache::instance().peaks(media->path); pk && !pk->empty()) {
            double fps = doc_->seq()->fps();
            double mid = rc.top() + 14 + (rc.height() - 14) / 2, half = (rc.height() - 18) / 2;
            p.setPen(QColor(0xc8, 0xf0, 0xdc, 200));
            double gain = 1.0;
            if (auto *v = c.fixedC("volume"); v && v->enabled) gain = std::pow(10.0, v->num("level", 0) / 20.0);
            int x1 = int(std::max<double>(rc.left(), headerW_)), x2 = int(std::min<double>(rc.right(), width()));
            for (int x = x1; x < x2; ++x) {
                double rel = frameAtX(x) - c.start;
                double src = c.sourceFrame(rel) / fps * MediaCache::PEAKS_PER_SEC;
                size_t i = size_t(std::max(0.0, src));
                if (i >= pk->size()) continue;
                double span = std::max(1.0, c.speed / fps * MediaCache::PEAKS_PER_SEC / ppf_);
                float v = 0;
                for (size_t k = i; k < std::min(pk->size(), i + size_t(span) + 1); ++k) v = std::max(v, (*pk)[k]);
                double h = std::min(1.0, v * gain) * half;
                p.drawLine(QPointF(x + 0.5, mid - h), QPointF(x + 0.5, mid + h));
            }
        }
        // Volume rubber band.
        if (auto *v = c.fixedC("volume"); v && rc.width() > 10) {
            auto lv = [&](double rel) {
                double db = v->num("level", rel);
                double t = std::clamp((db + 40.0) / 46.0, 0.0, 1.0);  // -40 dB … +6 dB
                return rc.bottom() - 3 - t * (rc.height() - 18);
            };
            p.setPen(QPen(QColor(0xff, 0xff, 0xff, 170), 1.2));
            QPainterPath line;
            int x1 = int(std::max<double>(rc.left(), headerW_)), x2 = int(std::min<double>(rc.right(), width()));
            for (int x = x1; x <= x2; x += 2) {
                double y = lv(frameAtX(x) - c.start);
                if (x == x1) line.moveTo(x, y);
                else line.lineTo(x, y);
            }
            p.drawPath(line);
            if (auto *prm = v->param("level"))
                for (auto &k : prm->keys) {
                    double kx = xAt(c.start + k.frame);
                    p.setBrush(theme::warn);
                    p.setPen(Qt::NoPen);
                    p.drawEllipse(QPointF(kx, lv(k.frame)), 3, 3);
                }
        }
    }
    // Opacity keyframes / title band.
    p.setPen(sel ? QPen(Qt::white, 1.5) : QPen(base.darker(160), 1));
    p.setBrush(Qt::NoBrush);
    p.drawPath(shape);
    // Name and badges.
    QRectF nameR(rc.left() + 5, rc.top() + 1, rc.width() - 8, 14);
    p.setPen(Qt::white);
    p.setFont(QFont(font().family(), 8));
    QString name = c.name;
    if (std::abs(c.speed - 1.0) > 1e-6 || c.reverse) name += QString(" [%1%]").arg(int(std::lround(c.speed * 100 * (c.reverse ? -1 : 1))));
    if (!c.remap.empty()) name += " [rampa]";
    bool hasFx = std::any_of(c.effects.begin(), c.effects.end(), [](const EffectP &e) { auto d = e->def(); return !d || !d->fixed; });
    if (hasFx) {
        QRectF fx(rc.left() + 3, rc.top() + 2, 14, 11);
        p.fillRect(fx, QColor(0xe0, 0xb0, 0x3a));
        p.setPen(Qt::black);
        p.drawText(fx, Qt::AlignCenter, "fx");
        nameR.setLeft(nameR.left() + 14);
        p.setPen(Qt::white);
    }
    if (nameR.width() > 12) p.drawText(nameR, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, int(nameR.width())));
    if (!c.linkId.isEmpty() && rc.width() > 40 && r.h > 30) {
        // linked clips show no extra decoration in Premiere either; a tiny dot keeps it discoverable
        p.setBrush(QColor(255, 255, 255, 90));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(rc.right() - 6, rc.top() + 7), 2, 2);
    }
    // Clip markers.
    for (const auto &mv : c.markers) {
        double x = xAt(c.start + mv.toObject().value("frame").toDouble());
        p.fillRect(QRectF(x - 1, rc.bottom() - 6, 3, 5), QColor(0x5a, 0xc8, 0x6a));
    }
    p.restore();
}

void TimelineCanvas::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor(0x1c, 0x1c, 0x1f));
    auto s = doc_->seq();
    if (!s) return;
    if (player_) cached_ = player_->cachedFrames();
    auto rs = rows();
    // Track backgrounds.
    for (auto &r : rs) {
        if (r.y + r.h < rulerH_ || r.y > height()) continue;
        p.fillRect(QRect(headerW_, r.y, width() - headerW_, r.h - 1), r.index % 2 ? QColor(0x21, 0x21, 0x24) : QColor(0x1f, 0x1f, 0x22));
        if (r.track->locked) {
            p.save();
            p.setClipRect(QRect(headerW_, r.y, width() - headerW_, r.h));
            p.setPen(QColor(255, 255, 255, 12));
            for (int x = headerW_ - r.h; x < width(); x += 10) p.drawLine(x, r.y + r.h, x + r.h, r.y);
            p.restore();
        }
    }
    // In/out shading over the tracks.
    if (s->inPoint || s->outPoint) {
        double a = xAt(double(s->inPoint.value_or(0))), b = xAt(double(s->outPoint.value_or(s->duration())));
        p.fillRect(QRectF(std::max<double>(a, headerW_), rulerH_, b - std::max<double>(a, headerW_), height()), QColor(0x3d, 0x9b, 0xff, 18));
    }
    // Clips.
    for (auto &r : rs) {
        if (r.y + r.h < rulerH_ || r.y > height()) continue;
        p.save();
        p.setClipRect(QRect(headerW_, std::max(rulerH_, r.y), width() - headerW_, r.h));
        for (auto &c : r.track->clips) paintClip(p, r, *c);
        // Transitions.
        for (auto &tr : r.track->transitions) {
            auto rg = r.track->transitionRange(*tr);
            if (!rg) continue;
            QRectF tr_(xAt(double(rg->first)), r.y + 2, (rg->second - rg->first) * ppf_, std::min(18, r.h / 2));
            bool sel = doc_->selectedTransition() == tr->id;
            QLinearGradient g(tr_.topLeft(), tr_.topRight());
            g.setColorAt(0, QColor(0x2a, 0x2a, 0x32, 230));
            g.setColorAt(1, QColor(0x6a, 0x6a, 0x78, 230));
            p.setPen(sel ? QPen(theme::accent, 1.5) : QPen(QColor(0x10, 0x10, 0x12), 1));
            p.setBrush(g);
            p.drawRoundedRect(tr_, 2, 2);
            p.setPen(Qt::white);
            p.setFont(QFont(font().family(), 7));
            const TransitionDef *d = r.video ? Schema::instance().videoTransition(tr->type) : Schema::instance().audioTransition(tr->type);
            if (tr_.width() > 30) p.drawText(tr_.adjusted(3, 0, -2, 0), Qt::AlignVCenter, p.fontMetrics().elidedText(d ? d->name : tr->type, Qt::ElideRight, int(tr_.width() - 5)));
        }
        p.restore();
    }
    // Drag ghost for drops.
    if (!dropIds_.isEmpty()) {
        auto r = rowAt(dropPos_.y());
        if (r) {
            long long f = snapped(std::max(0LL, (long long)std::llround(frameAtX(dropPos_.x()))), {});
            long long total = 0;
            for (auto &id : dropIds_)
                if (auto m = doc_->project()->mediaById(id)) {
                    long long len = mediaLengthFrames(*doc_->project(), *s, m.get());
                    total += len >= UNLIMITED ? std::llround(doc_->project()->defaultStillSeconds * s->fps()) : len;
                }
            QRectF g(xAt(double(f)), r->y + 1, total * ppf_, r->h - 3);
            p.setPen(QPen(Qt::white, 1, Qt::DashLine));
            p.setBrush(QColor(255, 255, 255, 40));
            p.drawRect(g);
            if (dropInsert_) {
                p.setPen(QPen(theme::warn, 2));
                p.drawLine(QPointF(g.left(), rulerH_), QPointF(g.left(), height()));
            }
        }
    }
    // Headers (drawn over clips scrolled under them).
    for (auto &r : rs)
        if (r.y + r.h >= rulerH_ && r.y <= height()) paintHeader(p, r);
    // Divider between video and audio.
    if (!s->videoTracks.empty()) {
        int y = rulerH_ - y0_ + int(s->videoTracks.size()) * trackH_;
        p.fillRect(QRect(0, y, width(), gapH_), QColor(0x15, 0x15, 0x17));
    }
    paintRuler(p);
    if (drag_ == Drag::Marquee) {
        p.setPen(QPen(theme::accent, 1));
        p.setBrush(QColor(0x3d, 0x9b, 0xff, 40));
        p.drawRect(marquee_);
    }
    if (snapLine_ >= 0) {
        double x = xAt(double(snapLine_));
        p.setPen(QPen(QColor(0xff, 0xff, 0xff, 200), 1, Qt::DashLine));
        p.drawLine(QPointF(x, rulerH_), QPointF(x, height()));
    }
    // Playhead.
    double px = xAt(double(doc_->playhead()));
    if (px >= headerW_) {
        p.setPen(QPen(theme::playhead, 1));
        p.drawLine(QPointF(px, rulerH_ - 8), QPointF(px, height()));
        QPainterPath head;
        head.moveTo(px - 6, 2);
        head.lineTo(px + 6, 2);
        head.lineTo(px + 6, rulerH_ - 14);
        head.lineTo(px, rulerH_ - 8);
        head.lineTo(px - 6, rulerH_ - 14);
        head.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(theme::playhead);
        p.drawPath(head);
    }
    if (hoverFrame_ >= 0 && tool_ == Tool::Razor) {
        double x = xAt(double(hoverFrame_));
        p.setPen(QPen(QColor(0xff, 0x60, 0x60), 1));
        p.drawLine(QPointF(x, rulerH_), QPointF(x, height()));
    }
}

// ------------------------------------------------------------------ interaction
void TimelineCanvas::setCursorFor(const QPoint &pos, Qt::KeyboardModifiers) {
    if (pos.x() < headerW_ || pos.y() < rulerH_) {
        setCursor(Qt::ArrowCursor);
        return;
    }
    switch (tool_) {
    case Tool::Razor: setCursor(Qt::IBeamCursor); return;
    case Tool::Hand: setCursor(Qt::OpenHandCursor); return;
    case Tool::Zoom: setCursor(Qt::CrossCursor); return;
    case Tool::Slip:
    case Tool::Slide: setCursor(Qt::SizeHorCursor); return;
    case Tool::Pen:
    case Tool::Type: setCursor(Qt::CrossCursor); return;
    default: break;
    }
    ClipP c;
    QString e = edgeAt(pos, c);
    if (!e.isEmpty()) {
        setCursor(tool_ == Tool::Roll ? Qt::SplitHCursor : tool_ == Tool::Ripple ? Qt::SizeHorCursor : Qt::SizeHorCursor);
        return;
    }
    const Row *r = nullptr;
    auto clip = clipAt(pos, &r);
    if (clip && r && !r->video) {
        if (auto *v = clip->fixedC("volume")) {
            double db = v->num("level", frameAtX(pos.x()) - clip->start);
            double y = r->y + r->h - 4 - std::clamp((db + 40.0) / 46.0, 0.0, 1.0) * (r->h - 19);
            if (std::abs(pos.y() - y) < 4) {
                setCursor(Qt::SizeVerCursor);
                return;
            }
        }
    }
    setCursor(Qt::ArrowCursor);
}

void TimelineCanvas::headerClick(const Row &r, const QPoint &pos, QMouseEvent *e) {
    auto s = doc_->seq();
    QString tid = r.track->id;
    bool video = r.video;
    int idx = r.index;
    int x = pos.x();
    auto mod = [&](const QString &name, const std::function<void(Track &)> &fn) {
        doc_->edit(name, [&] {
            if (auto t = doc_->seq()->trackById(tid)) fn(*t);
        });
    };
    if (x < 32) {
        doc_->edit("Pista de destino", [&] {
            if (video) doc_->seq()->videoTarget = idx;
            else doc_->seq()->audioTarget = idx;
        });
    } else if (x < 58) {
        mod("Bloquear pista", [](Track &t) { t.locked = !t.locked; });
    } else if (x < 80) {
        mod(video ? "Ocultar pista" : "Silenciar pista", [](Track &t) { t.muted = !t.muted; });
    } else if (!video && x < 102) {
        mod("Solo", [](Track &t) { t.solo = !t.solo; });
    } else if (e->type() == QEvent::MouseButtonDblClick) {
        bool ok = false;
        QString n = QInputDialog::getText(this, "Nombre de la pista", "Nombre:", QLineEdit::Normal, r.track->name, &ok);
        if (ok) mod("Renombrar pista", [&](Track &t) { t.name = n; });
    }
    (void)s;
}

void TimelineCanvas::mousePressEvent(QMouseEvent *e) {
    setFocus();
    pressPos_ = lastPos_ = e->pos();
    pressFrame_ = frameAtX(e->position().x());
    pressX0_ = x0_;
    pressY0_ = y0_;
    dragStarted_ = false;
    snapLine_ = -1;
    dragMin_ = -1;
    auto s = doc_->seq();
    if (!s) return;
    if (e->button() == Qt::MiddleButton || tool_ == Tool::Hand) {
        drag_ = Drag::Hand;
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    if (e->pos().y() < rulerH_ && e->pos().x() >= headerW_) {
        drag_ = Drag::Playhead;
        if (player_ && player_->playing()) player_->stop();
        doc_->setPlayhead(std::max(0LL, (long long)std::llround(pressFrame_)));
        return;
    }
    if (e->pos().x() < headerW_) {
        if (auto r = rowAt(e->pos().y())) headerClick(*r, e->pos(), e);
        return;
    }
    long long f = std::max(0LL, (long long)std::floor(pressFrame_));
    const Row *row = nullptr;
    ClipP clip = clipAt(e->pos(), &row);
    switch (tool_) {
    case Tool::Zoom:
        zoomBy(e->modifiers() & Qt::AltModifier ? 0.5 : 2.0);
        return;
    case Tool::Razor: {
        if (!clip) return;
        long long cut = snapped(std::llround(pressFrame_), {});
        try {
            doc_->edit("Cortar", [&] {
                auto sq = doc_->seq();
                if (e->modifiers() & Qt::ShiftModifier) addEdit(*sq, cut);
                else if (linked_) razorLinked(*sq, clip->id, cut);
                else razor(*sq, clip->id, cut);
            });
        } catch (const std::exception &ex) {
            emit status(QString::fromUtf8(ex.what()));
        }
        return;
    }
    case Tool::TrackSelect: {
        QSet<QString> sel;
        bool all = e->modifiers() & Qt::ShiftModifier;
        for (auto &r : rows())
            if (all || (row && r.track == row->track))
                for (auto &c : r.track->clips)
                    if (c->end() > f) sel.insert(c->id);
        doc_->setSelection(sel);
        dragIds_ = QStringList(sel.begin(), sel.end());
        drag_ = Drag::Move;
        doc_->beginGesture("Mover clips");
        return;
    }
    case Tool::Type: {
        bool isV = false;
        auto t = trackAtY(e->pos().y(), &isV);
        int idx = 0;
        if (t && isV) idx = s->indexOf(t);
        try {
            doc_->edit("Nuevo título", [&] {
                auto c = addGenerator(*doc_->seq(), "text", f, std::llround(5 * doc_->seq()->fps()), idx);
                if (c) doc_->setSelection({c->id});
            });
        } catch (const std::exception &ex) {
            emit status(QString::fromUtf8(ex.what()));
        }
        setTool(Tool::Select);
        emit request("tool_changed");
        return;
    }
    default: break;
    }
    // Transition selection.
    if (auto tr = transitionAt(e->pos()); tr && tool_ == Tool::Select) {
        doc_->setSelectedTransition(tr->id);
        return;
    }
    // Volume rubber band / pen.
    if (clip && row && !row->video) {
        auto *v = clip->fixedC("volume");
        double rel = frameAtX(e->position().x()) - clip->start;
        double db = v ? v->num("level", rel) : 0;
        double y = row->y + row->h - 4 - std::clamp((db + 40.0) / 46.0, 0.0, 1.0) * (row->h - 19);
        bool onLine = std::abs(e->pos().y() - y) < 4;
        if (tool_ == Tool::Pen || (onLine && (e->modifiers() & Qt::ControlModifier))) {
            QString cid = clip->id;
            int kf = int(std::llround(rel));
            doc_->edit("Fotograma clave de volumen", [&] {
                auto c = doc_->seq()->find(cid).second;
                auto &prm = c->fixed("volume").p("level");
                prm.setKey(kf, prm.num(kf));
            });
            return;
        }
        if (onLine) {
            pressClip_ = clip;
            drag_ = Drag::Volume;
            doc_->beginGesture("Volumen");
            return;
        }
    }
    // Edges: trims.
    ClipP edgeClip;
    QString edge = edgeAt(e->pos(), edgeClip);
    if (!edge.isEmpty() && (tool_ == Tool::Select || tool_ == Tool::Ripple || tool_ == Tool::Roll || tool_ == Tool::Rate)) {
        pressClip_ = edgeClip;
        pressEdge_ = edge;
        drag_ = Drag::Trim;
        doc_->setSelection({edgeClip->id});
        doc_->beginGesture(tool_ == Tool::Ripple ? "Edición de rizo" : tool_ == Tool::Roll ? "Edición de desplazamiento"
                           : tool_ == Tool::Rate ? "Ajustar velocidad" : "Recortar");
        return;
    }
    if (clip) {
        if (tool_ == Tool::Slip || tool_ == Tool::Slide) {
            pressClip_ = clip;
            drag_ = tool_ == Tool::Slip ? Drag::Slip : Drag::Slide;
            doc_->setSelection({clip->id});
            doc_->beginGesture(tool_ == Tool::Slip ? "Desplazar contenido" : "Deslizar");
            return;
        }
        QSet<QString> sel = doc_->selection();
        QStringList ids = withLinked({clip->id});
        if (e->modifiers() & Qt::ShiftModifier) {
            bool on = sel.contains(clip->id);
            for (auto &id : ids) {
                if (on) sel.remove(id);
                else sel.insert(id);
            }
        } else if (!sel.contains(clip->id)) {
            sel = QSet<QString>(ids.begin(), ids.end());
        }
        doc_->setSelection(sel);
        dragIds_ = QStringList(sel.begin(), sel.end());
        pressClip_ = clip;
        drag_ = Drag::Move;
        dragCopy_ = e->modifiers() & Qt::AltModifier;
        dragInsert_ = e->modifiers() & Qt::ControlModifier;
        doc_->beginGesture(dragCopy_ ? "Duplicar clips" : dragInsert_ ? "Insertar clips" : "Mover clips");
        return;
    }
    // Empty space: marquee.
    if (!(e->modifiers() & Qt::ShiftModifier)) doc_->setSelection({});
    drag_ = Drag::Marquee;
    marquee_ = QRect(e->pos(), QSize());
}

void TimelineCanvas::applyDrag(const QPoint &pos, Qt::KeyboardModifiers mods) {
    auto s = doc_->seq();
    double df = frameAtX(pos.x()) - pressFrame_;
    long long delta = std::llround(df);
    snapLine_ = -1;
    try {
        switch (drag_) {
        case Drag::Move: {
            if (dragIds_.isEmpty()) return;
            // Snap the moving block's head and tail.
            if (dragMin_ < 0) {  // first move: the sequence is still as it was at the press
                long long mn = LLONG_MAX, mx = 0;
                for (auto &id : dragIds_)
                    if (auto c = s->find(id).second) mn = std::min(mn, c->start), mx = std::max(mx, c->end());
                if (mn == LLONG_MAX) return;
                dragMin_ = mn, dragMax_ = mx;
            }
            long long minStart = dragMin_, maxEnd = dragMax_;
            // The state at gesture start: the doc restores it on each update, so positions are the original ones.
            QSet<QString> ex(dragIds_.begin(), dragIds_.end());
            bool hit = false;
            long long a = snapped(minStart + delta, ex, &hit);
            if (hit) delta = a - minStart, snapLine_ = a;
            else {
                long long b = snapped(maxEnd + delta, ex, &hit);
                if (hit) delta = b - maxEnd, snapLine_ = b;
            }
            delta = std::max(delta, -minStart);
            // Vertical: tracks moved.
            const Row *r0 = rowAt(pressPos_.y());
            const Row *r1 = rowAt(pos.y());
            int dv = 0, da = 0;
            if (r0 && r1 && r0->video == r1->video) {
                int d = r1->index - r0->index;
                if (r0->video) dv = d;
                else da = d;
            }
            bool insert = mods & Qt::ControlModifier;
            bool copy = mods & Qt::AltModifier;
            QStringList ids = dragIds_;
            doc_->updateGesture([&] {
                auto sq = doc_->seq();
                if (copy) {
                    auto made = duplicateClips(*sq, ids, delta, dv, da);
                    doc_->setSelection(QSet<QString>(made.begin(), made.end()));
                } else {
                    moveClips(*sq, ids, delta, dv, da, insert);
                }
            });
            emit status(QString("%1%2").arg(delta >= 0 ? "+" : "").arg(timecode(delta, s->fps())));
            break;
        }
        case Drag::Trim: {
            QString id = pressClip_->id, edge = pressEdge_;
            long long pointF = edge == "head" ? pressClip_->start : pressClip_->end();
            bool hit = false;
            long long sp = snapped(pointF + delta, {id}, &hit);
            if (hit) delta = sp - pointF, snapLine_ = sp;
            bool alone = mods & Qt::AltModifier;
            Tool t = tool_;
            long long applied = 0;
            doc_->updateGesture([&] {
                auto sq = doc_->seq();
                auto pr = doc_->project();
                SingleEdit fn;
                if (t == Tool::Ripple) fn = [edge](const Project &p, Sequence &s2, const QString &c, long long d) { return rippleTrim(p, s2, c, edge, d); };
                else if (t == Tool::Roll) fn = [edge](const Project &p, Sequence &s2, const QString &c, long long d) { return rollTrim(p, s2, c, edge, d); };
                else if (t == Tool::Rate) fn = [edge](const Project &p, Sequence &s2, const QString &c, long long d) { return rateStretch(p, s2, c, edge, d); };
                else fn = [edge](const Project &p, Sequence &s2, const QString &c, long long d) { return trimEdge(p, s2, c, edge, d); };
                applied = (linked_ && !alone) ? linkedEdit(fn, *pr, *sq, id, delta) : fn(*pr, *sq, id, delta);
            });
            emit status(QString("Recorte %1%2").arg(applied >= 0 ? "+" : "").arg(timecode(applied, s->fps())));
            break;
        }
        case Drag::Slip:
        case Drag::Slide: {
            QString id = pressClip_->id;
            bool slipMode = drag_ == Drag::Slip;
            long long d = slipMode ? -delta : delta;  // slip: drag right shows earlier material, like Premiere
            doc_->updateGesture([&] {
                auto sq = doc_->seq();
                auto pr = doc_->project();
                SingleEdit fn = slipMode ? SingleEdit(slip) : SingleEdit(slide);
                linked_ ? linkedEdit(fn, *pr, *sq, id, d) : fn(*pr, *sq, id, d);
            });
            break;
        }
        case Drag::Volume: {
            QString id = pressClip_->id;
            auto r = rowAt(pressPos_.y());
            if (!r) return;
            double dy = pos.y() - pressPos_.y();
            double ddb = -dy / std::max(1.0, double(r->h - 19)) * 46.0;
            double rel = pressFrame_ - pressClip_->start;
            doc_->updateGesture([&] {
                auto c = doc_->seq()->find(id).second;
                auto &prm = c->fixed("volume").p("level");
                if (prm.animated()) {
                    // Move the keyframe nearest to the click.
                    auto it = std::min_element(prm.keys.begin(), prm.keys.end(),
                                               [&](const Key &a, const Key &b) { return std::abs(a.frame - rel) < std::abs(b.frame - rel); });
                    it->value = std::clamp(it->value.toDouble() + ddb, -96.0, 15.0);
                } else {
                    prm.value = std::clamp(prm.value.toDouble() + ddb, -96.0, 15.0);
                }
            });
            emit status(QString("Volumen %1 dB").arg(ddb >= 0 ? "+" + QString::number(ddb, 'f', 1) : QString::number(ddb, 'f', 1)));
            break;
        }
        default: break;
        }
    } catch (const std::exception &ex) {
        emit status(QString::fromUtf8(ex.what()));
    }
}

void TimelineCanvas::mouseMoveEvent(QMouseEvent *e) {
    hoverFrame_ = e->pos().x() >= headerW_ ? snapped(std::llround(frameAtX(e->position().x())), {}) : -1;
    if (drag_ == Drag::None) {
        setCursorFor(e->pos(), e->modifiers());
        if (tool_ == Tool::Razor) update();
        return;
    }
    if (!dragStarted_ && (e->pos() - pressPos_).manhattanLength() < 3 && drag_ != Drag::Playhead && drag_ != Drag::Hand) return;
    dragStarted_ = true;
    lastPos_ = e->pos();
    switch (drag_) {
    case Drag::Playhead: {
        long long f = std::max(0LL, (long long)std::llround(frameAtX(e->position().x())));
        if (e->modifiers() & Qt::ShiftModifier) f = snapped(f, {});
        doc_->setPlayhead(f);
        break;
    }
    case Drag::Hand:
        x0_ = std::max(0.0, pressX0_ - (e->pos().x() - pressPos_.x()) / ppf_);
        y0_ = std::max(0, pressY0_ - (e->pos().y() - pressPos_.y()));
        update();
        emit scrolled();
        break;
    case Drag::Marquee: {
        marquee_ = QRect(pressPos_, e->pos()).normalized();
        QSet<QString> sel = e->modifiers() & Qt::ShiftModifier ? doc_->selection() : QSet<QString>{};
        double fa = frameAtX(marquee_.left()), fb = frameAtX(marquee_.right());
        for (auto &r : rows())
            if (r.y + r.h > marquee_.top() && r.y < marquee_.bottom())
                for (auto &c : r.track->clips)
                    if (c->end() > fa && c->start < fb) sel.insert(c->id);
        doc_->setSelection(sel);
        update();
        break;
    }
    default:
        applyDrag(e->pos(), e->modifiers());
        // Auto-scroll at the edges.
        if (e->pos().x() > width() - 20) x0_ += 10 / ppf_;
        else if (e->pos().x() < headerW_ + 20 && x0_ > 0) x0_ = std::max(0.0, x0_ - 10 / ppf_);
        update();
    }
}

void TimelineCanvas::mouseReleaseEvent(QMouseEvent *) {
    if (doc_->gestureActive()) {
        if (dragStarted_) doc_->endGesture();
        else doc_->cancelGesture();
    }
    drag_ = Drag::None;
    snapLine_ = -1;
    pressClip_.reset();
    dragIds_.clear();
    marquee_ = {};
    setCursorFor(mapFromGlobal(QCursor::pos()), QApplication::keyboardModifiers());
    update();
}

void TimelineCanvas::mouseDoubleClickEvent(QMouseEvent *e) {
    if (e->pos().x() < headerW_) {
        if (auto r = rowAt(e->pos().y())) headerClick(*r, e->pos(), e);
        return;
    }
    if (auto clip = clipAt(e->pos())) {
        auto m = doc_->project()->mediaById(clip->mediaId);
        if (m && m->kind == "sequence") emit openSequence(m->sequenceId);
        else if (m) emit openInSource(m->id);
        else if (clip->generator) emit request("effect_controls");
    }
}

void TimelineCanvas::wheelEvent(QWheelEvent *e) {
    double d = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
    if (e->modifiers() & (Qt::AltModifier | Qt::ControlModifier)) {
        double anchor = frameAtX(e->position().x());
        double old = ppf_;
        ppf_ = std::clamp(ppf_ * std::pow(1.0015, d), 0.005, 60.0);
        x0_ = std::max(0.0, anchor - (e->position().x() - headerW_) / ppf_);
        (void)old;
        emit scrolled();
        update();
    } else if (e->modifiers() & Qt::ShiftModifier || e->angleDelta().x() != 0) {
        x0_ = std::max(0.0, x0_ - d / ppf_ * 0.6);
        emit scrolled();
        update();
    } else {
        y0_ = std::clamp(y0_ - int(d / 2), 0, std::max(0, contentHeight() - height() + rulerH_));
        emit scrolled();
        update();
    }
}

void TimelineCanvas::leaveEvent(QEvent *) {
    hoverFrame_ = -1;
    update();
}

void TimelineCanvas::contextMenuEvent(QContextMenuEvent *e) {
    auto s = doc_->seq();
    if (!s) return;
    QMenu m(this);
    if (e->pos().x() < headerW_) {
        auto r = rowAt(e->pos().y());
        if (!r) return;
        QString tid = r->track->id;
        bool video = r->video;
        m.addAction("Añadir pista de " + QString(video ? "vídeo" : "audio"), [this, video] {
            doc_->edit("Añadir pista", [&] { addTrack(*doc_->seq(), video ? "video" : "audio"); });
        });
        m.addAction("Eliminar pista", [this, tid] {
            try {
                doc_->edit("Eliminar pista", [&] { deleteTrack(*doc_->seq(), tid); });
            } catch (const std::exception &ex) {
                emit status(QString::fromUtf8(ex.what()));
            }
        });
        m.addAction("Cambiar nombre…", [this, tid] {
            auto t = doc_->seq()->trackById(tid);
            bool ok = false;
            QString n = QInputDialog::getText(this, "Nombre de la pista", "Nombre:", QLineEdit::Normal, t ? t->name : "", &ok);
            if (ok) doc_->edit("Renombrar pista", [&] { if (auto t2 = doc_->seq()->trackById(tid)) t2->name = n; });
        });
        m.exec(e->globalPos());
        return;
    }
    if (auto tr = transitionAt(e->pos())) {
        QString id = tr->id;
        doc_->setSelectedTransition(id);
        m.addAction("Eliminar transición", [this, id] { doc_->edit("Eliminar transición", [&] { removeTransition(*doc_->seq(), id); }); });
        m.addAction("Duración de la transición…", [this] { emit request("transition_duration"); });
        m.exec(e->globalPos());
        return;
    }
    const Row *row = nullptr;
    auto clip = clipAt(e->pos(), &row);
    if (!clip) {
        long long f = std::llround(frameAtX(e->pos().x()));
        if (row) {
            QString tid = row->track->id;
            m.addAction("Borrado de rizo", [this, tid, f] {
                try {
                    doc_->edit("Borrado de rizo", [&] { rippleDeleteGap(*doc_->seq(), doc_->seq()->trackById(tid), f); });
                } catch (const std::exception &ex) {
                    emit status(QString::fromUtf8(ex.what()));
                }
            });
        }
        m.addAction("Pegar", [this] { emit request("paste"); });
        m.exec(e->globalPos());
        return;
    }
    if (!doc_->selection().contains(clip->id)) {
        QStringList ids = withLinked({clip->id});
        doc_->setSelection(QSet<QString>(ids.begin(), ids.end()));
    }
    auto act = [&](const QString &text, const QString &req, const QString &shortcut = QString()) {
        QAction *a = m.addAction(text, [this, req] { emit request(req); });
        if (!shortcut.isEmpty()) a->setShortcut(QKeySequence(shortcut));
        return a;
    };
    act("Cortar", "cut", "Ctrl+X");
    act("Copiar", "copy", "Ctrl+C");
    act("Pegar atributos…", "paste_attributes", "Ctrl+Alt+V");
    m.addSeparator();
    act("Borrar", "delete", "Del");
    act("Borrado de rizo", "ripple_delete", "Shift+Del");
    m.addSeparator();
    act(clip->enabled ? "Desactivar" : "Activar", "toggle_enabled", "Shift+E");
    act(clip->linkId.isEmpty() ? "Vincular" : "Desvincular", clip->linkId.isEmpty() ? "link" : "unlink");
    act("Agrupar en secuencia anidada…", "nest");
    m.addSeparator();
    act("Velocidad/Duración…", "speed", "Ctrl+R");
    {
        QMenu *ramp = m.addMenu("Rampa de velocidad");
        for (size_t i = 0; i < RAMP_PRESETS.size(); ++i) {
            QString name = RAMP_PRESETS[i].first;
            ramp->addAction(name, [this, i] { emit request(QString("ramp:%1").arg(i)); });
        }
        ramp->addSeparator();
        ramp->addAction("Quitar rampa", [this] { emit request("ramp_clear"); });
    }
    act("Ajustar al tamaño del fotograma", "fit_frame");
    act("Aplicar transición predeterminada", "default_transition", "Ctrl+D");
    {
        QMenu *lab = m.addMenu("Etiqueta");
        for (auto name : {"Violeta", "Iris", "Caribe", "Lavanda", "Cerúleo", "Bosque", "Rosa", "Mango", "Rojo", "Amarillo"}) {
            QString n = QString(name).toLower();
            QPixmap pm(12, 12);
            pm.fill(labelColor(n, Qt::gray));
            lab->addAction(QIcon(pm), name, [this, n] { emit request("label:" + n); });
        }
        lab->addAction("Sin etiqueta", [this] { emit request("label:"); });
    }
    m.addSeparator();
    if (row && row->video && clip->mediaId.size()) act("Generar sonido con IA para este plano…", "ai_sound");
    act("Mostrar en el proyecto", "reveal");
    m.exec(e->globalPos());
}

// ------------------------------------------------------------------ drag and drop
void TimelineCanvas::dragEnterEvent(QDragEnterEvent *e) {
    const QMimeData *md = e->mimeData();
    if (md->hasFormat("application/x-montaje-media") || md->hasFormat("application/x-montaje-effect") ||
        md->hasFormat("application/x-montaje-transition") || md->hasUrls())
        e->acceptProposedAction();
}

void TimelineCanvas::dragMoveEvent(QDragMoveEvent *e) {
    const QMimeData *md = e->mimeData();
    if (md->hasFormat("application/x-montaje-media")) {
        dropIds_ = QString::fromUtf8(md->data("application/x-montaje-media")).split(',', Qt::SkipEmptyParts);
        dropPos_ = e->position().toPoint();
        dropInsert_ = e->modifiers() & Qt::ControlModifier;
        update();
    }
    e->acceptProposedAction();
}

void TimelineCanvas::dragLeaveEvent(QDragLeaveEvent *) {
    dropIds_.clear();
    update();
}

void TimelineCanvas::dropMediaAt(const QStringList &ids, const QPoint &pos, bool insert) {
    auto s = doc_->seq();
    bool isVideo = true;
    auto t = trackAtY(pos.y(), &isVideo);
    long long f = snapped(std::max(0LL, (long long)std::llround(frameAtX(pos.x()))), {});
    try {
        doc_->edit(insert ? "Insertar" : "Sobrescribir", [&] {
            auto sq = doc_->seq();
            auto pr = doc_->project();
            int vi = -1, ai = -1;
            if (t) {
                if (isVideo) vi = sq->indexOf(t);
                else ai = sq->indexOf(t);
            }
            long long at = f;
            QSet<QString> sel;
            for (auto &id : ids) {
                auto m = pr->mediaById(id);
                if (!m) continue;
                auto made = placeMedia(*pr, *sq, *m, at, insert ? "insert" : "overwrite", vi, ai);
                for (auto &c : made) sel.insert(c->id);
                if (!made.empty()) at = made.front()->end();
            }
            doc_->setSelection(sel);
        });
    } catch (const std::exception &ex) {
        QMessageBox::warning(this, "Montaje", QString::fromUtf8(ex.what()));
    }
}

void TimelineCanvas::dropEvent(QDropEvent *e) {
    const QMimeData *md = e->mimeData();
    QPoint pos = e->position().toPoint();
    dropIds_.clear();
    if (md->hasFormat("application/x-montaje-media")) {
        QStringList ids = QString::fromUtf8(md->data("application/x-montaje-media")).split(',', Qt::SkipEmptyParts);
        dropMediaAt(ids, pos, e->modifiers() & Qt::ControlModifier);
    } else if (md->hasFormat("application/x-montaje-effect")) {
        QString type = QString::fromUtf8(md->data("application/x-montaje-effect"));
        auto clip = clipAt(pos);
        if (!clip) return;
        QString cid = clip->id;
        auto def = Schema::instance().effect(type);
        const Row *row = rowAt(pos.y());
        if (def && row && ((def->kind == "audio") != !row->video)) {
            emit status(def->kind == "audio" ? "Ese efecto es de audio: suéltalo en un clip de audio" : "Ese efecto es de vídeo: suéltalo en un clip de vídeo");
            return;
        }
        doc_->edit("Aplicar efecto", [&] {
            auto c = doc_->seq()->find(cid).second;
            c->effects.push_back(std::make_shared<Effect>(type));
        });
        doc_->setSelection({cid});
    } else if (md->hasFormat("application/x-montaje-transition")) {
        QString type = QString::fromUtf8(md->data("application/x-montaje-transition"));
        auto clip = clipAt(pos);
        if (!clip) return;
        double f = frameAtX(pos.x());
        QString edge = (f - clip->start) < (clip->end() - f) ? "head" : "tail";
        QString cid = clip->id;
        try {
            doc_->edit("Aplicar transición", [&] {
                addTransition(*doc_->seq(), cid, edge, type, doc_->project()->defaultTransitionFrames, doc_->project().get());
            });
        } catch (const std::exception &ex) {
            emit status(QString::fromUtf8(ex.what()));
        }
    } else if (md->hasUrls()) {
        emit request("import_drop");
        QStringList files;
        for (auto &u : md->urls())
            if (u.isLocalFile()) files << u.toLocalFile();
        setProperty("dropFiles", files);
        setProperty("dropPos", pos);
        emit request("import_files_at_drop");
    }
    update();
}

// ------------------------------------------------------------------ panel
Timeline::Timeline(Doc *doc, QWidget *parent) : QWidget(parent), doc_(doc) {
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto *bar = new QWidget;
    bar->setObjectName("panelHeader");
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(8, 3, 8, 3);
    tc_ = new QLineEdit("00:00:00:00");
    tc_->setObjectName("timecode");
    tc_->setFixedWidth(150);
    tc_->setStyleSheet("background:transparent;border:none;");
    tc_->setToolTip("Posición del cabezal. Escribe un código de tiempo (o +/- frames) y pulsa Intro.");
    h->addWidget(tc_);
    title_ = new QLabel;
    title_->setStyleSheet("color:#8c8c96; font-weight:600; padding-left:8px;");
    h->addWidget(title_);
    h->addStretch();
    canvas_ = new TimelineCanvas(doc);
    auto tbtn = [&](const QString &icon, const QString &tip, bool checkable, bool checked) {
        auto *b = new QToolButton;
        b->setIcon(theme::icon(icon, theme::text, 16));
        b->setToolTip(tip);
        b->setCheckable(checkable);
        b->setChecked(checked);
        b->setAutoRaise(true);
        h->addWidget(b);
        return b;
    };
    auto *snap = tbtn("magnet", "Ajustar (S)", true, true);
    connect(snap, &QToolButton::toggled, canvas_, &TimelineCanvas::setSnap);
    snap->setObjectName("snapButton");
    auto *link = tbtn("link", "Selección vinculada", true, true);
    connect(link, &QToolButton::toggled, canvas_, &TimelineCanvas::setLinkedSelection);
    auto *mk = tbtn("marker", "Añadir marcador (M)", false, false);
    connect(mk, &QToolButton::clicked, this, [this] { emit canvas_->request("marker"); });
    auto *zo = tbtn("search", "Ajustar la secuencia a la ventana (\\)", false, false);
    connect(zo, &QToolButton::clicked, canvas_, &TimelineCanvas::zoomToFit);
    v->addWidget(bar);
    auto *grid = new QWidget;
    auto *gl = new QHBoxLayout(grid);
    gl->setContentsMargins(0, 0, 0, 0);
    gl->setSpacing(0);
    gl->addWidget(canvas_, 1);
    v_ = new QScrollBar(Qt::Vertical);
    gl->addWidget(v_);
    v->addWidget(grid, 1);
    h_ = new QScrollBar(Qt::Horizontal);
    v->addWidget(h_);
    connect(h_, &QScrollBar::valueChanged, this, [this](int val) { canvas_->setScrollFrame(val); });
    connect(v_, &QScrollBar::valueChanged, this, [this](int val) { canvas_->setScrollY(val); });
    connect(canvas_, &TimelineCanvas::scrolled, this, &Timeline::updateScrollbars);
    connect(doc_, &Doc::changed, this, &Timeline::updateScrollbars);
    connect(doc_, &Doc::sequenceSwitched, this, [this] {
        if (auto s = doc_->seq()) title_->setText(s->name);
        updateScrollbars();
    });
    connect(doc_, &Doc::changed, this, [this] {
        if (auto s = doc_->seq()) title_->setText(s->name);
    });
    connect(doc_, &Doc::playheadMoved, this, &Timeline::setTimecode);
    connect(tc_, &QLineEdit::returnPressed, this, [this] {
        auto s = doc_->seq();
        if (!s) return;
        QString t = tc_->text().trimmed();
        bool ok = true;
        long long f;
        if (t.startsWith('+') || (t.startsWith('-') && t.size() > 1)) f = doc_->playhead() + parseTimecode(t, s->fps(), &ok);
        else f = parseTimecode(t, s->fps(), &ok);
        if (ok) doc_->setPlayhead(std::max(0LL, f));
        canvas_->setFocus();
    });
}

void Timeline::setTimecode(long long f) {
    if (auto s = doc_->seq(); s && !tc_->hasFocus()) tc_->setText(timecode(f, s->fps()));
}

void Timeline::updateScrollbars() {
    auto s = doc_->seq();
    if (!s) return;
    long long dur = s->duration();
    double visible = (canvas_->width() - canvas_->headerWidth()) / canvas_->pxPerFrame();
    QSignalBlocker b1(h_), b2(v_);
    h_->setRange(0, int(std::max(0.0, dur + visible * 0.5 - visible)));
    h_->setPageStep(int(visible));
    h_->setSingleStep(std::max(1, int(visible / 20)));
    h_->setValue(int(canvas_->scrollFrame()));
    int ch = canvas_->contentHeight(), vh = canvas_->height() - 30;
    v_->setRange(0, std::max(0, ch - vh));
    v_->setPageStep(vh);
    v_->setVisible(ch > vh);
}

}  // namespace mj
