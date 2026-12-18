#include "EffectControls.h"
#include "Theme.h"
#include "core/Edit.h"
#include "core/Schema.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace mj {

// ------------------------------------------------------------------ hot number
HotNumber::HotNumber(QWidget *parent) : QWidget(parent) {
    setCursor(Qt::SizeHorCursor);
    setFixedHeight(20);
    setMinimumWidth(60);
}

void HotNumber::setRange(double lo, double hi, double step, int decimals) {
    lo_ = lo, hi_ = hi, step_ = step, dec_ = decimals;
}

void HotNumber::setValue(double v) {
    v_ = v;
    update();
}

void HotNumber::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setPen(isEnabled() ? theme::valueBlue : theme::dim);
    QFont f = font();
    f.setUnderline(true);
    p.setFont(f);
    p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, QString::number(v_, 'f', dec_) + (unit_.isEmpty() ? "" : " " + unit_));
}

void HotNumber::mousePressEvent(QMouseEvent *e) {
    press_ = e->pos();
    pressV_ = v_;
    dragging_ = false;
}

void HotNumber::mouseMoveEvent(QMouseEvent *e) {
    int dx = e->pos().x() - press_.x();
    if (!dragging_ && std::abs(dx) < 3) return;
    dragging_ = true;
    double mult = e->modifiers() & Qt::ShiftModifier ? 10 : e->modifiers() & Qt::ControlModifier ? 0.1 : 1;
    double nv = std::clamp(pressV_ + dx * step_ * mult, lo_, hi_);
    double q = std::pow(10.0, dec_);
    nv = std::round(nv * q) / q;
    if (nv != v_) {
        v_ = nv;
        update();
        emit changed(v_);
    }
}

void HotNumber::mouseReleaseEvent(QMouseEvent *) {
    if (dragging_) emit finished();
    else edit();
    dragging_ = false;
}

void HotNumber::edit() {
    auto *le = new QLineEdit(QString::number(v_, 'f', dec_), this);
    le->setGeometry(rect().adjusted(0, -1, 20, 1));
    le->selectAll();
    le->show();
    le->setFocus();
    connect(le, &QLineEdit::editingFinished, this, [this, le] {
        bool ok = false;
        double nv = le->text().replace(',', '.').toDouble(&ok);
        le->deleteLater();
        if (ok) {
            v_ = std::clamp(nv, lo_, hi_);
            update();
            emit changed(v_);
            emit finished();
        }
    });
}

// ------------------------------------------------------------------ panel
EffectControls::EffectControls(Doc *doc, QWidget *parent) : QWidget(parent), doc_(doc) {
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    header_ = new QLabel;
    header_->setStyleSheet("background:#1b1b1d; color:#c8c8d0; padding:6px 10px; font-weight:600;");
    v->addWidget(header_);
    scroll_ = new QScrollArea;
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    v->addWidget(scroll_, 1);
    connect(doc_, &Doc::selectionChanged, this, &EffectControls::rebuild);
    connect(doc_, &Doc::changed, this, [this] {
        if (signature() != sig_) rebuild();
        else refreshValues();
    });
    connect(doc_, &Doc::playheadMoved, this, &EffectControls::refreshValues);
    rebuild();
}

QString EffectControls::signature() const {
    QString s = doc_->selectedTransition();
    auto seq = doc_->seq();
    if (!seq) return s;
    for (auto &id : doc_->selection()) {
        auto c = seq->find(id).second;
        if (!c) continue;
        s += "|" + c->id;
        if (c->generator) s += ":" + c->generator->type;
        for (auto &e : c->effects) s += "," + e->id + e->type + (e->enabled ? "1" : "0");
    }
    return s;
}

static QFrame *sectionTitle(const QString &t) {
    auto *l = new QLabel(t);
    l->setStyleSheet("color:#8c8c96; font-weight:700; padding:8px 8px 2px 8px; text-transform:uppercase; font-size:8pt;");
    auto *f = new QFrame;
    auto *h = new QHBoxLayout(f);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(l);
    return f;
}

void EffectControls::rebuild() {
    sig_ = signature();
    updaters_.clear();
    body_ = new QWidget;
    lay_ = new QVBoxLayout(body_);
    lay_->setContentsMargins(4, 4, 4, 4);
    lay_->setSpacing(4);
    auto seq = doc_->seq();
    if (!doc_->selectedTransition().isEmpty()) {
        header_->setText("Transición");
        addTransitionBox(doc_->selectedTransition());
    } else {
        ClipP clip;
        if (seq)
            for (auto &id : doc_->selection()) {
                auto c = seq->find(id).second;
                if (c && (!clip || (c->kind == "video" && clip->kind != "video"))) clip = c;
            }
        // With a linked pair selected, show the video clip and then its audio partner.
        std::vector<ClipP> clips;
        if (clip) {
            clips.push_back(clip);
            for (auto &id : doc_->selection()) {
                auto c = seq->find(id).second;
                if (c && c != clip && c->linkId == clip->linkId && !clip->linkId.isEmpty()) clips.push_back(c);
            }
        }
        if (clips.empty()) {
            header_->setText("Sin clip seleccionado");
            auto *l = new QLabel("Selecciona un clip en la línea de tiempo para ver y animar sus parámetros.\n\n"
                                 "Arrastra efectos desde el panel Efectos hasta un clip, o haz doble clic en un efecto "
                                 "con el clip seleccionado.");
            l->setWordWrap(true);
            l->setStyleSheet("color:#8c8c96; padding:16px;");
            lay_->addWidget(l);
        } else {
            header_->setText(clips[0]->name + (doc_->selection().size() > clips.size() ? QString("  (+%1)").arg(doc_->selection().size() - clips.size()) : ""));
            for (auto &c : clips) {
                bool video = c->kind == "video";
                lay_->addWidget(sectionTitle(video ? "Efectos de vídeo" : "Efectos de audio"));
                if (c->generator) addEffectBox(c->id, c->generator->id, true, Schema::instance().effect(c->generator->type)
                                                                              ? Schema::instance().effect(c->generator->type)->name : c->generator->type, false);
                if (video) {
                    addEffectBox(c->id, c->fixed("motion").id, true, "Movimiento", false);
                    addEffectBox(c->id, c->fixed("opacity").id, true, "Opacidad", false);
                } else {
                    addEffectBox(c->id, c->fixed("volume").id, true, "Volumen", false);
                    addEffectBox(c->id, c->fixed("pan").id, true, "Panorámica", false);
                }
                for (auto &e : c->effects) {
                    auto d = e->def();
                    if (d && d->fixed) continue;
                    addEffectBox(c->id, e->id, false, d ? d->name : e->type, true);
                }
            }
        }
    }
    lay_->addStretch();
    scroll_->setWidget(body_);
}

void EffectControls::refreshValues() {
    for (auto &u : updaters_) u();
}

void EffectControls::addEffectBox(const QString &clipId, const QString &effectId, bool fixed, const QString &title, bool canRemove) {
    auto seq = doc_->seq();
    auto c = seq->find(clipId).second;
    if (!c) return;
    Effect *e = nullptr;
    if (c->generator && c->generator->id == effectId) e = c->generator.get();
    else e = c->findEffect(effectId);
    if (!e) return;
    auto def = e->def();
    auto *box = new QFrame;
    box->setStyleSheet("QFrame#fxbox { background:#26262a; border-radius:4px; }");
    box->setObjectName("fxbox");
    auto *bv = new QVBoxLayout(box);
    bv->setContentsMargins(6, 4, 6, 6);
    bv->setSpacing(2);
    auto *head = new QHBoxLayout;
    auto *exp = new QToolButton;
    exp->setAutoRaise(true);
    exp->setIcon(theme::icon("chevron_down", theme::dim, 14));
    exp->setCheckable(true);
    exp->setChecked(true);
    head->addWidget(exp);
    auto *fxIcon = new QLabel;
    fxIcon->setPixmap(theme::icon("fx", e->enabled ? QColor(0xe0, 0xb0, 0x3a) : theme::dim, 16).pixmap(16, 16));
    fxIcon->setToolTip("Activar / desactivar el efecto");
    head->addWidget(fxIcon);
    auto *name = new QLabel(title);
    name->setStyleSheet("font-weight:600;");
    head->addWidget(name, 1);
    if (!fixed || def) {
        auto *en = new QCheckBox;
        en->setChecked(e->enabled);
        en->setToolTip("Activado");
        connect(en, &QCheckBox::toggled, this, [this, clipId, effectId](bool on) {
            doc_->edit(on ? "Activar efecto" : "Desactivar efecto", [&] {
                auto c2 = doc_->seq()->find(clipId).second;
                if (auto *e2 = c2 ? (c2->generator && c2->generator->id == effectId ? c2->generator.get() : c2->findEffect(effectId)) : nullptr)
                    e2->enabled = on;
            });
        });
        head->addWidget(en);
    }
    auto *reset = new QToolButton;
    reset->setAutoRaise(true);
    reset->setIcon(theme::icon("reset", theme::dim, 14));
    reset->setToolTip("Restablecer");
    connect(reset, &QToolButton::clicked, this, [this, clipId, effectId] {
        doc_->edit("Restablecer efecto", [&] {
            auto c2 = doc_->seq()->find(clipId).second;
            Effect *e2 = c2 ? (c2->generator && c2->generator->id == effectId ? c2->generator.get() : c2->findEffect(effectId)) : nullptr;
            if (!e2 || !e2->def()) return;
            for (auto &pd : e2->def()->params) {
                if (pd.kind == "text" || pd.kind == "file") continue;
                auto &prm = e2->p(pd.name);
                prm.keys.clear();
                prm.value = pd.def;
            }
        });
    });
    head->addWidget(reset);
    if (canRemove) {
        auto *menu = new QToolButton;
        menu->setAutoRaise(true);
        menu->setIcon(theme::icon("trash", theme::dim, 14));
        menu->setToolTip("Quitar el efecto");
        connect(menu, &QToolButton::clicked, this, [this, clipId, effectId] {
            doc_->edit("Quitar efecto", [&] {
                auto c2 = doc_->seq()->find(clipId).second;
                if (!c2) return;
                c2->effects.erase(std::remove_if(c2->effects.begin(), c2->effects.end(), [&](const EffectP &x) { return x->id == effectId; }),
                                  c2->effects.end());
            });
        });
        head->addWidget(menu);
        // Order: up / down.
        auto *up = new QToolButton;
        up->setAutoRaise(true);
        up->setText("▲");
        up->setToolTip("Subir (se aplica antes)");
        connect(up, &QToolButton::clicked, this, [this, clipId, effectId] {
            doc_->edit("Reordenar efectos", [&] {
                auto c2 = doc_->seq()->find(clipId).second;
                auto &v = c2->effects;
                for (size_t i = 1; i < v.size(); ++i)
                    if (v[i]->id == effectId) std::swap(v[i], v[i - 1]);
            });
        });
        head->addWidget(up);
    }
    bv->addLayout(head);
    auto *params = new QWidget;
    auto *pv = new QVBoxLayout(params);
    pv->setContentsMargins(18, 0, 0, 0);
    pv->setSpacing(1);
    if (def)
        for (auto &pd : def->params) {
            if (pd.kind == "blob" || pd.kind == "plugin") continue;
            if (auto *row = paramRow(clipId, effectId, pd)) pv->addWidget(row);
        }
    bv->addWidget(params);
    connect(exp, &QToolButton::toggled, this, [params, exp](bool on) {
        params->setVisible(on);
        exp->setIcon(theme::icon(on ? "chevron_down" : "chevron_right", theme::dim, 14));
    });
    lay_->addWidget(box);
}

QWidget *EffectControls::paramRow(const QString &clipId, const QString &effectId, const ParamDef &pd) {
    auto *row = new QWidget;
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(0, 1, 0, 1);
    h->setSpacing(4);
    QString pname = pd.name;
    auto effect = [this, clipId, effectId]() -> Effect * {
        auto seq = doc_->seq();
        auto c = seq ? seq->find(clipId).second : nullptr;
        if (!c) return nullptr;
        if (c->generator && c->generator->id == effectId) return c->generator.get();
        return c->findEffect(effectId);
    };
    auto clipStart = [this, clipId]() -> long long {
        auto c = doc_->seq()->find(clipId).second;
        return c ? c->start : 0;
    };
    auto rel = [this, clipStart] { return int(doc_->playhead() - clipStart()); };
    // Stopwatch (animate) for keyframable params.
    bool animatable = pd.keyframable && (pd.kind == "float" || pd.kind == "int" || pd.kind == "color" || pd.kind == "bool" || pd.kind == "choice");
    QToolButton *watch = nullptr;
    if (animatable) {
        watch = new QToolButton;
        watch->setAutoRaise(true);
        watch->setCheckable(true);
        watch->setToolTip("Activar/desactivar animación");
        h->addWidget(watch);
    } else {
        h->addSpacing(26);
    }
    auto *label = new QLabel(pd.label);
    label->setMinimumWidth(110);
    label->setStyleSheet("color:#c0c0c8;");
    h->addWidget(label);
    // Setting a value: with keyframes, a key at the playhead; otherwise the constant value.
    auto setValue = [this, effect, pname, rel, clipId, effectId](const QJsonValue &v, bool merge) {
        auto fn = [&] {
            Effect *e = effect();
            if (!e) return;
            auto &prm = e->p(pname);
            if (prm.animated()) prm.setKey(rel(), v);
            else prm.value = v;
        };
        if (merge) doc_->editMerge(clipId + effectId + pname, "Cambiar parámetro", fn);
        else doc_->edit("Cambiar parámetro", fn);
    };
    std::function<void()> update;
    if (pd.kind == "float" || pd.kind == "int") {
        auto *num = new HotNumber;
        bool isInt = pd.kind == "int";
        double step = pd.step > 0 ? pd.step : (isInt ? 1 : 0.1);
        int dec = isInt ? 0 : step >= 1 ? 1 : step >= 0.1 ? 1 : step >= 0.01 ? 2 : 3;
        num->setRange(pd.min, pd.max, step, dec);
        num->setUnit(pd.unit);
        h->addWidget(num);
        connect(num, &HotNumber::changed, this, [setValue, isInt](double v) { setValue(isInt ? QJsonValue(int(std::lround(v))) : QJsonValue(v), true); });
        connect(num, &HotNumber::finished, this, [this] { doc_->endMerge(); });
        update = [num, effect, pname, rel] {
            if (Effect *e = effect()) num->setValue(e->num(pname, rel()));
        };
        // A slider for bounded ranges, like the twirl-down sliders.
        if (pd.max - pd.min < 100000 && pd.max > pd.min) {
            auto *sl = new QSlider(Qt::Horizontal);
            sl->setRange(0, 1000);
            sl->setMaximumWidth(140);
            h->addWidget(sl, 1);
            connect(sl, &QSlider::sliderMoved, this, [setValue, pd, isInt](int v) {
                double val = pd.min + (pd.max - pd.min) * v / 1000.0;
                setValue(isInt ? QJsonValue(int(std::lround(val))) : QJsonValue(std::round(val * 1000) / 1000), true);
            });
            connect(sl, &QSlider::sliderReleased, this, [this] { doc_->endMerge(); });
            auto prev = update;
            update = [prev, sl, effect, pname, rel, pd] {
                prev();
                if (Effect *e = effect(); e && !sl->isSliderDown()) {
                    QSignalBlocker b(sl);
                    sl->setValue(int(std::lround((e->num(pname, rel()) - pd.min) / (pd.max - pd.min) * 1000)));
                }
            };
        } else {
            h->addStretch();
        }
    } else if (pd.kind == "choice") {
        auto *cb = new QComboBox;
        for (auto &[val, lab] : pd.choices) cb->addItem(lab, val);
        h->addWidget(cb, 1);
        connect(cb, &QComboBox::activated, this, [setValue, cb](int) { setValue(cb->currentData().toString(), false); });
        update = [cb, effect, pname, rel] {
            if (Effect *e = effect()) {
                QSignalBlocker b(cb);
                int i = cb->findData(e->str(pname, rel()));
                if (i >= 0) cb->setCurrentIndex(i);
            }
        };
    } else if (pd.kind == "bool") {
        auto *ch = new QCheckBox;
        h->addWidget(ch);
        h->addStretch();
        connect(ch, &QCheckBox::toggled, this, [setValue](bool on) { setValue(on, false); });
        update = [ch, effect, pname, rel] {
            if (Effect *e = effect()) {
                QSignalBlocker b(ch);
                ch->setChecked(e->flag(pname, rel()));
            }
        };
    } else if (pd.kind == "color") {
        auto *btn = new QPushButton;
        btn->setFixedSize(46, 18);
        h->addWidget(btn);
        h->addStretch();
        connect(btn, &QPushButton::clicked, this, [this, effect, pname, rel, setValue] {
            Effect *e = effect();
            QColor c(e ? e->str(pname, rel()) : QString("#ffffff"));
            QColor n = QColorDialog::getColor(c, this, "Color", QColorDialog::ShowAlphaChannel);
            if (n.isValid()) setValue(n.alpha() < 255 ? n.name(QColor::HexArgb) : n.name(), false);
        });
        update = [btn, effect, pname, rel] {
            if (Effect *e = effect()) btn->setStyleSheet(QString("background:%1; border:1px solid #55555e; border-radius:3px;").arg(e->str(pname, rel())));
        };
    } else if (pd.kind == "text") {
        auto *te = new QPlainTextEdit;
        te->setMaximumHeight(70);
        te->setPlaceholderText("Escribe el texto…");
        h->addWidget(te, 1);
        connect(te, &QPlainTextEdit::textChanged, this, [this, te, effect, pname, clipId, effectId] {
            doc_->editMerge(clipId + effectId + pname, "Editar texto", [&] {
                if (Effect *e = effect()) e->p(pname).value = te->toPlainText();
            });
        });
        update = [te, effect, pname] {
            if (te->hasFocus()) return;
            if (Effect *e = effect()) {
                QSignalBlocker b(te);
                if (te->toPlainText() != e->str(pname)) te->setPlainText(e->str(pname));
            }
        };
    } else if (pd.kind == "font") {
        auto *fc = new QFontComboBox;
        h->addWidget(fc, 1);
        connect(fc, &QFontComboBox::currentFontChanged, this, [setValue](const QFont &f) { setValue(f.family(), false); });
        update = [fc, effect, pname] {
            if (Effect *e = effect()) {
                QSignalBlocker b(fc);
                fc->setCurrentFont(QFont(e->str(pname)));
            }
        };
    } else if (pd.kind == "file") {
        auto *le = new QLineEdit;
        le->setReadOnly(true);
        auto *br = new QToolButton;
        br->setText("…");
        h->addWidget(le, 1);
        h->addWidget(br);
        connect(br, &QToolButton::clicked, this, [this, setValue] {
            QString f = QFileDialog::getOpenFileName(this, "Elegir archivo", {}, "LUT (*.cube);;Todos (*)");
            if (!f.isEmpty()) setValue(f, false);
        });
        update = [le, effect, pname] {
            if (Effect *e = effect()) le->setText(e->str(pname));
        };
    } else if (pd.kind == "curve") {
        auto *lab = new QLabel;
        lab->setStyleSheet("color:#8c8c96;");
        auto *rs = new QToolButton;
        rs->setText("Recta");
        rs->setToolTip("Dejar la curva recta");
        h->addWidget(lab, 1);
        h->addWidget(rs);
        connect(rs, &QToolButton::clicked, this, [setValue] { setValue(QJsonArray{QJsonArray{0, 0}, QJsonArray{1, 1}}, false); });
        update = [lab, effect, pname] {
            if (Effect *e = effect()) {
                auto *prm = e->param(pname);
                int n = prm ? prm->value.toArray().size() : 0;
                lab->setText(n > 2 ? QString("%1 puntos").arg(n) : "Recta");
            }
        };
    } else {
        return nullptr;
    }
    if (watch) {
        auto *prev = new QToolButton, *key = new QToolButton, *next = new QToolButton;
        for (auto *b : {prev, key, next}) {
            b->setAutoRaise(true);
            b->setFixedSize(16, 18);
        }
        prev->setIcon(theme::icon("prev_key", theme::dim, 10));
        next->setIcon(theme::icon("next_key", theme::dim, 10));
        prev->setToolTip("Ir al fotograma clave anterior");
        next->setToolTip("Ir al fotograma clave siguiente");
        key->setToolTip("Añadir/quitar fotograma clave");
        h->addWidget(prev);
        h->addWidget(key);
        h->addWidget(next);
        connect(watch, &QToolButton::clicked, this, [this, effect, pname, rel](bool on) {
            doc_->edit(on ? "Animar parámetro" : "Quitar animación", [&] {
                Effect *e = effect();
                if (!e) return;
                auto &prm = e->p(pname);
                if (on) {
                    prm.setKey(rel(), prm.at(rel()));
                } else {
                    QJsonValue v = prm.at(rel());
                    prm.keys.clear();
                    prm.value = v;
                }
            });
        });
        connect(key, &QToolButton::clicked, this, [this, effect, pname, rel] {
            doc_->edit("Fotograma clave", [&] {
                Effect *e = effect();
                if (!e) return;
                auto &prm = e->p(pname);
                int f = rel();
                bool has = std::any_of(prm.keys.begin(), prm.keys.end(), [&](const Key &k) { return std::lround(k.frame) == f; });
                if (has) prm.removeKey(f);
                else prm.setKey(f, prm.at(f));
            });
        });
        auto jump = [this, effect, pname, clipStart](int dir) {
            Effect *e = effect();
            if (!e) return;
            auto *prm = e->param(pname);
            if (!prm) return;
            double cur = double(doc_->playhead() - clipStart());
            double best = dir > 0 ? 1e18 : -1e18;
            bool found = false;
            for (auto &k : prm->keys)
                if ((dir > 0 && k.frame > cur + 0.5 && k.frame < best) || (dir < 0 && k.frame < cur - 0.5 && k.frame > best)) best = k.frame, found = true;
            if (found) doc_->setPlayhead(clipStart() + std::llround(best));
        };
        connect(prev, &QToolButton::clicked, this, [jump] { jump(-1); });
        connect(next, &QToolButton::clicked, this, [jump] { jump(1); });
        auto prevUpdate = update;
        update = [prevUpdate, watch, key, prev, next, effect, pname, rel] {
            prevUpdate();
            Effect *e = effect();
            auto *prm = e ? e->param(pname) : nullptr;
            bool anim = prm && prm->animated();
            watch->setChecked(anim);
            watch->setIcon(theme::icon("stopwatch", anim ? theme::accent : theme::dim, 14));
            bool onKey = anim && std::any_of(prm->keys.begin(), prm->keys.end(), [&](const Key &k) { return std::lround(k.frame) == rel(); });
            key->setIcon(theme::icon("key", onKey ? theme::accent : theme::dim, 10));
            for (auto *b : {prev, key, next}) b->setVisible(anim);
        };
    }
    update();
    updaters_.push_back(update);
    return row;
}

void EffectControls::addTransitionBox(const QString &tid) {
    auto seq = doc_->seq();
    TransitionP tr;
    TrackP track;
    for (auto &t : seq->tracks())
        for (auto &x : t->transitions)
            if (x->id == tid) tr = x, track = t;
    if (!tr) return;
    bool video = track->kind == "video";
    auto *box = new QFrame;
    box->setObjectName("fxbox");
    box->setStyleSheet("QFrame#fxbox { background:#26262a; border-radius:4px; }");
    auto *g = new QVBoxLayout(box);
    auto row = [&](const QString &label, QWidget *w) {
        auto *h = new QHBoxLayout;
        auto *l = new QLabel(label);
        l->setMinimumWidth(110);
        h->addWidget(l);
        h->addWidget(w, 1);
        g->addLayout(h);
    };
    auto modify = [this, tid](const QString &name, const std::function<void(Transition &)> &fn) {
        doc_->edit(name, [&] {
            for (auto &t : doc_->seq()->tracks())
                for (auto &x : t->transitions)
                    if (x->id == tid) fn(*x);
        });
    };
    auto *type = new QComboBox;
    const auto &list = video ? Schema::instance().videoTransitions() : Schema::instance().audioTransitions();
    for (auto &d : list) type->addItem(d.name, d.type);
    type->setCurrentIndex(type->findData(tr->type));
    connect(type, &QComboBox::activated, this, [modify, type](int) { modify("Cambiar transición", [&](Transition &t) { t.type = type->currentData().toString(); }); });
    row("Transición", type);
    auto *dur = new QSpinBox;
    dur->setRange(2, 100000);
    dur->setValue(int(tr->duration));
    dur->setSuffix(" fotogramas");
    connect(dur, &QSpinBox::editingFinished, this, [this, tid, dur] {
        doc_->edit("Duración de transición", [&] {
            auto s = doc_->seq();
            for (auto &t : s->tracks())
                for (auto &x : t->transitions)
                    if (x->id == tid) {
                        QString clip = !x->clipB.isEmpty() ? x->clipB : x->clipA;
                        QString edge = !x->clipB.isEmpty() ? "head" : "tail";
                        QString type = x->type;
                        edit::addTransition(*s, clip, edge, type, dur->value(), doc_->project().get());
                        return;
                    }
        });
    });
    row("Duración", dur);
    auto *align = new QComboBox;
    align->addItem("Centrar en el corte", "center");
    align->addItem("Empezar en el corte", "start");
    align->addItem("Terminar en el corte", "end");
    align->setCurrentIndex(std::max(0, align->findData(tr->align)));
    connect(align, &QComboBox::activated, this, [modify, align](int) { modify("Alineación", [&](Transition &t) { t.align = align->currentData().toString(); }); });
    row("Alineación", align);
    auto *def = video ? Schema::instance().videoTransition(tr->type) : nullptr;
    if (def && def->directional) {
        auto *dir = new QComboBox;
        for (auto &[k, n] : Schema::instance().directions) dir->addItem(n, k);
        dir->setCurrentIndex(std::max(0, dir->findData(tr->direction)));
        connect(dir, &QComboBox::activated, this, [modify, dir](int) { modify("Dirección", [&](Transition &t) { t.direction = dir->currentData().toString(); }); });
        row("Dirección", dir);
    }
    lay_->addWidget(box);
}

}  // namespace mj
