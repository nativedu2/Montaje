#include "EffectsPanel.h"
#include "Theme.h"
#include "core/Edit.h"
#include "core/Schema.h"
#include "render/Audio.h"

#include <QHeaderView>
#include <QLineEdit>
#include <QMimeData>
#include <QVBoxLayout>
#include <map>

namespace mj {

enum { TypeRole = Qt::UserRole + 1, WhatRole };

QStringList EffectsTree::mimeTypes() const { return {"application/x-montaje-effect", "application/x-montaje-transition"}; }

QMimeData *EffectsTree::mimeData(const QList<QTreeWidgetItem *> &items) const {
    auto *md = new QMimeData;
    if (items.isEmpty()) return md;
    QString what = items[0]->data(0, WhatRole).toString(), type = items[0]->data(0, TypeRole).toString();
    if (what == "effect") md->setData("application/x-montaje-effect", type.toUtf8());
    else if (what == "transition") md->setData("application/x-montaje-transition", type.toUtf8());
    return md;
}

// Effects whose processing is not in this version yet are not offered (their settings are kept in old projects).
static bool available(const EffectDef &d) {
    if (d.fixed || d.kind == "generator") return false;
    if (d.type == "vst3" || d.type == "stabilize") return false;
    if (d.kind == "audio") return hasAudioEffect(d.type);
    return true;
}

EffectsPanel::EffectsPanel(Doc *doc, QWidget *parent) : QWidget(parent), doc_(doc) {
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto *search = new QLineEdit;
    search->setPlaceholderText("Buscar efectos y transiciones…");
    search->setClearButtonEnabled(true);
    search->setStyleSheet("margin:6px;");
    v->addWidget(search);
    tree_ = new EffectsTree;
    tree_->setHeaderHidden(true);
    tree_->setDragEnabled(true);
    tree_->setDragDropMode(QAbstractItemView::DragOnly);
    v->addWidget(tree_, 1);
    connect(search, &QLineEdit::textChanged, this, &EffectsPanel::fill);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, &EffectsPanel::apply);
    fill({});
}

void EffectsPanel::fill(const QString &filter) {
    tree_->clear();
    auto top = [&](const QString &name, const QString &icon) {
        auto *it = new QTreeWidgetItem(tree_, {name});
        it->setIcon(0, theme::icon(icon, QColor(0xd8, 0xb0, 0x5a), 16));
        it->setFlags(Qt::ItemIsEnabled);
        it->setExpanded(!filter.isEmpty());
        return it;
    };
    auto *ae = top("Efectos de audio", "folder");
    auto *at = top("Transiciones de audio", "folder");
    auto *ve = top("Efectos de vídeo", "folder");
    auto *vt = top("Transiciones de vídeo", "folder");
    std::map<QString, QTreeWidgetItem *> cats;
    auto cat = [&](QTreeWidgetItem *parent, const QString &name) {
        QString key = parent->text(0) + "/" + name;
        if (!cats.count(key)) {
            auto *it = new QTreeWidgetItem(parent, {name});
            it->setIcon(0, theme::icon("folder", QColor(0xb8, 0x98, 0x50), 16));
            it->setFlags(Qt::ItemIsEnabled);
            it->setExpanded(!filter.isEmpty());
            cats[key] = it;
        }
        return cats[key];
    };
    for (auto &d : Schema::instance().all()) {
        if (!available(d)) continue;
        if (!filter.isEmpty() && !d.name.contains(filter, Qt::CaseInsensitive)) continue;
        auto *parent = cat(d.kind == "audio" ? ae : ve, d.category.isEmpty() ? "Otros" : d.category);
        auto *it = new QTreeWidgetItem(parent, {d.name});
        it->setIcon(0, theme::icon("fx", d.kind == "audio" ? theme::audioClip.lighter(150) : theme::videoClip.lighter(150), 16));
        it->setData(0, TypeRole, d.type);
        it->setData(0, WhatRole, "effect");
        it->setToolTip(0, d.kind == "audio" ? "Efecto de audio: arrástralo a un clip de audio" : "Efecto de vídeo: arrástralo a un clip de vídeo");
    }
    auto addTr = [&](QTreeWidgetItem *parent, const std::vector<TransitionDef> &list) {
        for (auto &d : list) {
            if (!filter.isEmpty() && !d.name.contains(filter, Qt::CaseInsensitive)) continue;
            auto *p = d.category.isEmpty() ? parent : cat(parent, d.category);
            auto *it = new QTreeWidgetItem(p, {d.name});
            it->setIcon(0, theme::icon("sequence", theme::dim, 16));
            it->setData(0, TypeRole, d.type);
            it->setData(0, WhatRole, "transition");
            it->setToolTip(0, "Arrástrala al principio o al final de un clip");
        }
    };
    addTr(at, Schema::instance().audioTransitions());
    addTr(vt, Schema::instance().videoTransitions());
    for (auto *t : {ae, at, ve, vt})
        if (t->childCount() == 0) delete t;
}

void EffectsPanel::apply(QTreeWidgetItem *it) {
    QString what = it->data(0, WhatRole).toString(), type = it->data(0, TypeRole).toString();
    auto seq = doc_->seq();
    if (!seq || what.isEmpty()) return;
    if (what == "effect") {
        auto def = Schema::instance().effect(type);
        QStringList ids;
        for (auto &id : doc_->selection())
            if (auto c = seq->find(id).second; c && def && (c->kind == "audio") == (def->kind == "audio")) ids << id;
        if (ids.isEmpty()) {
            emit status(QString("Selecciona un clip de %1 para aplicar «%2»").arg(def && def->kind == "audio" ? "audio" : "vídeo", it->text(0)));
            return;
        }
        doc_->edit("Aplicar efecto", [&] {
            for (auto &id : ids)
                if (auto c = doc_->seq()->find(id).second) c->effects.push_back(std::make_shared<Effect>(type));
        });
    } else {
        // At the cut nearest to the playhead on the selected clips (or the targeted track).
        QStringList ids(doc_->selection().begin(), doc_->selection().end());
        if (ids.isEmpty()) {
            emit status("Selecciona un clip: la transición se pone en su corte más cercano al cabezal");
            return;
        }
        try {
            doc_->edit("Aplicar transición", [&] {
                auto s = doc_->seq();
                for (auto &id : ids) {
                    auto c = s->find(id).second;
                    if (!c) continue;
                    bool isAudioType = Schema::instance().audioTransition(type) != nullptr;
                    if ((c->kind == "audio") != isAudioType) continue;
                    long long ph = doc_->playhead();
                    QString edge = std::llabs(ph - c->start) <= std::llabs(ph - c->end()) ? "head" : "tail";
                    edit::addTransition(*s, id, edge, type, doc_->project()->defaultTransitionFrames, doc_->project().get());
                }
            });
        } catch (const std::exception &ex) {
            emit status(QString::fromUtf8(ex.what()));
        }
    }
}

}  // namespace mj
