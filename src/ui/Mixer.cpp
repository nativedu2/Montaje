#include "Mixer.h"
#include "Theme.h"

#include <QDial>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace mj {

static double toDb(float v) { return v <= 1e-6f ? -96.0 : 20.0 * std::log10(v); }
static double meterPos(double db) { return std::clamp((db + 60.0) / 66.0, 0.0, 1.0); }  // -60 … +6 dB

Meter::Meter(QWidget *parent, bool scale) : QWidget(parent), scale_(scale) { setMinimumWidth(scale ? 46 : 18); }

void Meter::setLevels(float l, float r) {
    // Fast attack, smooth fall, 1.5 s peak hold.
    l_ = std::max(l, l_ * 0.82f);
    r_ = std::max(r, r_ * 0.82f);
    if (l >= holdL_ || r >= holdR_ || ++holdTicks_ > 45) {
        holdL_ = std::max(l, holdTicks_ > 45 ? l : holdL_);
        holdR_ = std::max(r, holdTicks_ > 45 ? r : holdR_);
        holdTicks_ = 0;
    }
    update();
}

void Meter::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0x16, 0x16, 0x18));
    int barW = scale_ ? 8 : (width() - 6) / 2;
    int x0 = 2, top = 4, h = height() - 8;
    auto bar = [&](int x, float v, float hold) {
        QRect r(x, top, barW, h);
        p.fillRect(r, QColor(0x22, 0x22, 0x26));
        double pos = meterPos(toDb(v));
        QLinearGradient g(r.bottomLeft(), r.topLeft());
        g.setColorAt(0, QColor(0x2f, 0xb8, 0x5a));
        g.setColorAt(meterPos(-18), QColor(0x3c, 0xc8, 0x5a));
        g.setColorAt(meterPos(-6), QColor(0xe0, 0xc8, 0x3a));
        g.setColorAt(meterPos(0), QColor(0xe0, 0x4a, 0x3a));
        g.setColorAt(1, QColor(0xe0, 0x4a, 0x3a));
        int fh = int(h * pos);
        p.fillRect(QRect(x, top + h - fh, barW, fh), g);
        int hy = top + h - int(h * meterPos(toDb(hold)));
        p.fillRect(QRect(x, hy, barW, 2), hold >= 1.0f ? QColor(0xff, 0x40, 0x40) : QColor(0xe6, 0xe6, 0xea));
    };
    bar(x0, l_, holdL_);
    bar(x0 + barW + 2, r_, holdR_);
    if (scale_) {
        p.setPen(theme::dim);
        p.setFont(QFont(font().family(), 7));
        for (int db : {6, 0, -6, -12, -18, -24, -36, -48, -60}) {
            int y = top + h - int(h * meterPos(db));
            p.drawText(QRect(x0 + 2 * barW + 6, y - 6, 30, 12), Qt::AlignLeft | Qt::AlignVCenter, QString::number(db));
        }
    }
}

Mixer::Mixer(Doc *doc, QWidget *parent) : QWidget(parent), doc_(doc) {
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    box_ = new QWidget;
    strips_ = new QHBoxLayout(box_);
    strips_->setContentsMargins(6, 6, 6, 6);
    strips_->setSpacing(6);
    scroll->setWidget(box_);
    v->addWidget(scroll);
    connect(doc_, &Doc::changed, this, [this] {
        QString sig;
        if (auto s = doc_->seq())
            for (auto &t : s->audioTracks) sig += t->id + t->name;
        if (sig != sig_) rebuild();
        else
            for (auto &u : updaters_) u();
    });
    connect(doc_, &Doc::sequenceSwitched, this, &Mixer::rebuild);
    rebuild();
}

void Mixer::rebuild() {
    QLayoutItem *it;
    while ((it = strips_->takeAt(0))) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    meters_.clear();
    updaters_.clear();
    auto s = doc_->seq();
    if (!s) return;
    sig_.clear();
    for (auto &t : s->audioTracks) sig_ += t->id + t->name;
    auto strip = [&](const QString &id, const QString &name, bool master) {
        auto *w = new QFrame;
        w->setStyleSheet("QFrame { background:#26262a; border-radius:4px; }");
        w->setFixedWidth(master ? 92 : 78);
        auto *l = new QVBoxLayout(w);
        l->setContentsMargins(4, 6, 4, 6);
        l->setSpacing(4);
        auto *dial = new QDial;
        dial->setRange(-100, 100);
        dial->setFixedSize(38, 38);
        dial->setNotchesVisible(true);
        dial->setToolTip("Panorámica");
        if (!master) l->addWidget(dial, 0, Qt::AlignHCenter);
        else dial->hide();
        auto *btns = new QHBoxLayout;
        auto *mute = new QToolButton, *solo = new QToolButton;
        mute->setText("M");
        solo->setText("S");
        mute->setCheckable(true);
        solo->setCheckable(true);
        mute->setStyleSheet("QToolButton:checked{background:#3da05a;color:white;}");
        solo->setStyleSheet("QToolButton:checked{background:#d8b03a;color:black;}");
        if (!master) {
            btns->addWidget(mute);
            btns->addWidget(solo);
            l->addLayout(btns);
        }
        auto *mid = new QHBoxLayout;
        auto *fader = new QSlider(Qt::Vertical);
        fader->setRange(-600, 60);
        fader->setToolTip("Volumen (dB)");
        auto *meter = new Meter(nullptr, master);
        mid->addWidget(fader);
        mid->addWidget(meter);
        l->addLayout(mid, 1);
        auto *val = new QLabel("0.0");
        val->setAlignment(Qt::AlignCenter);
        val->setStyleSheet("color:#5ab4ff; font-family:Consolas,monospace;");
        l->addWidget(val);
        auto *nm = new QLabel(name);
        nm->setAlignment(Qt::AlignCenter);
        nm->setStyleSheet(master ? "font-weight:700;" : "color:#c0c0c8;");
        l->addWidget(nm);
        meters_[id] = meter;
        QString tid = id;
        auto param = [this, tid, master]() -> Param * {
            auto s2 = doc_->seq();
            if (!s2) return nullptr;
            if (master) return &s2->masterDb;
            auto t = s2->trackById(tid);
            return t ? &t->volume : nullptr;
        };
        connect(fader, &QSlider::valueChanged, this, [this, param, tid, val](int v) {
            val->setText(QString::number(v / 10.0, 'f', 1));
            doc_->editMerge("fader" + tid, "Volumen de pista", [&] {
                if (auto *p = param()) {
                    if (p->animated()) p->setKey(int(doc_->playhead()), v / 10.0);
                    else p->value = v / 10.0;
                }
            });
        });
        connect(fader, &QSlider::sliderReleased, this, [this] { doc_->endMerge(); });
        connect(dial, &QDial::valueChanged, this, [this, tid](int v) {
            doc_->editMerge("pan" + tid, "Panorámica de pista", [&] {
                if (auto t = doc_->seq()->trackById(tid)) t->pan.value = double(v);
            });
        });
        connect(mute, &QToolButton::toggled, this, [this, tid](bool on) {
            doc_->edit("Silenciar pista", [&] { if (auto t = doc_->seq()->trackById(tid)) t->muted = on; });
        });
        connect(solo, &QToolButton::toggled, this, [this, tid](bool on) {
            doc_->edit("Solo", [&] { if (auto t = doc_->seq()->trackById(tid)) t->solo = on; });
        });
        auto upd = [this, param, fader, val, dial, mute, solo, tid, master] {
            if (auto *p = param(); p && !fader->isSliderDown()) {
                QSignalBlocker b(fader);
                double v = p->num(double(doc_->playhead()));
                fader->setValue(int(std::lround(v * 10)));
                val->setText(QString::number(v, 'f', 1));
            }
            if (master) return;
            if (auto t = doc_->seq()->trackById(tid)) {
                QSignalBlocker b1(dial), b2(mute), b3(solo);
                dial->setValue(int(t->pan.num(0)));
                mute->setChecked(t->muted);
                solo->setChecked(t->solo);
            }
        };
        upd();
        updaters_.push_back(upd);
        strips_->addWidget(w);
    };
    for (size_t i = 0; i < s->audioTracks.size(); ++i) {
        auto &t = s->audioTracks[i];
        strip(t->id, t->name.isEmpty() ? QString("Audio %1").arg(i + 1) : t->name, false);
    }
    strip("master", "Principal", true);
    strips_->addStretch();
}

void Mixer::setMeters(const std::map<QString, std::pair<float, float>> &m) {
    for (auto &[id, meter] : meters_) {
        auto it = m.find(id);
        if (it != m.end()) meter->setLevels(it->second.first, it->second.second);
        else meter->setLevels(0, 0);
    }
}

}  // namespace mj
