#include "ProjectPanel.h"
#include "MediaCache.h"
#include "Theme.h"
#include "core/Edit.h"

#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace mj {

enum Role { IdRole = Qt::UserRole + 1, KindRole, BinRole };

QStringList MediaTree::mimeTypes() const { return {"application/x-montaje-media"}; }

QMimeData *MediaTree::mimeData(const QList<QTreeWidgetItem *> &items) const {
    QStringList ids;
    for (auto *it : items)
        if (it->data(0, KindRole).toString() != "bin") ids << it->data(0, IdRole).toString();
    auto *md = new QMimeData;
    md->setData("application/x-montaje-media", ids.join(',').toUtf8());
    return md;
}

void MediaTree::dragEnterEvent(QDragEnterEvent *e) {
    if (e->mimeData()->hasUrls() || e->mimeData()->hasFormat("application/x-montaje-media")) e->acceptProposedAction();
}
void MediaTree::dragMoveEvent(QDragMoveEvent *e) { e->acceptProposedAction(); }

void MediaTree::dropEvent(QDropEvent *e) {
    QString bin;
    if (auto *it = itemAt(e->position().toPoint())) {
        bin = it->data(0, KindRole).toString() == "bin" ? it->data(0, BinRole).toString() : it->data(0, BinRole).toString();
    }
    if (e->mimeData()->hasUrls()) {
        QStringList files;
        for (auto &u : e->mimeData()->urls())
            if (u.isLocalFile()) files << u.toLocalFile();
        emit filesDropped(files, bin);
    } else if (e->mimeData()->hasFormat("application/x-montaje-media")) {
        emit movedToBin(QString::fromUtf8(e->mimeData()->data("application/x-montaje-media")).split(',', Qt::SkipEmptyParts), bin);
    }
    e->acceptProposedAction();
}

ProjectPanel::ProjectPanel(Doc *doc, QWidget *parent) : QWidget(parent), doc_(doc) {
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto *top = new QWidget;
    top->setObjectName("panelHeader");
    auto *th = new QHBoxLayout(top);
    th->setContentsMargins(6, 4, 6, 4);
    search_ = new QLineEdit;
    search_->setPlaceholderText("Buscar…");
    search_->setClearButtonEnabled(true);
    th->addWidget(search_, 1);
    count_ = new QLabel;
    count_->setStyleSheet("color:#8c8c96; padding-left:6px;");
    th->addWidget(count_);
    v->addWidget(top);

    tree_ = new MediaTree;
    tree_->setColumnCount(5);
    tree_->setHeaderLabels({"Nombre", "Tipo", "Duración", "Resolución", "Velocidad"});
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree_->setDragEnabled(true);
    tree_->setAcceptDrops(true);
    tree_->setDragDropMode(QAbstractItemView::DragDrop);
    tree_->setDefaultDropAction(Qt::CopyAction);
    tree_->setAlternatingRowColors(true);
    tree_->setIconSize(QSize(48, 27));
    tree_->setUniformRowHeights(false);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->setColumnWidth(1, 64);
    tree_->setColumnWidth(2, 80);
    tree_->setColumnHidden(3, true);
    tree_->setColumnHidden(4, true);
    tree_->header()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree_->header(), &QHeaderView::customContextMenuRequested, this, [this](const QPoint &p) {
        QMenu m;
        for (int c = 1; c < 5; ++c) {
            auto *a = m.addAction(tree_->headerItem()->text(c));
            a->setCheckable(true);
            a->setChecked(!tree_->isColumnHidden(c));
            connect(a, &QAction::toggled, this, [this, c](bool on) { tree_->setColumnHidden(c, !on); });
        }
        m.exec(tree_->header()->mapToGlobal(p));
    });
    v->addWidget(tree_, 1);

    auto *bottom = new QWidget;
    bottom->setObjectName("panelHeader");
    auto *bh = new QHBoxLayout(bottom);
    bh->setContentsMargins(4, 2, 4, 2);
    bh->setSpacing(1);
    auto add = [&](const QString &icon, const QString &tip, const QString &action) {
        auto *b = new QToolButton;
        b->setIcon(theme::icon(icon, theme::text, 16));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, [this, action] { emit request(action); });
        bh->addWidget(b);
        return b;
    };
    auto *viewList = new QToolButton;
    viewList->setIcon(theme::icon("list", theme::text, 16));
    viewList->setToolTip("Vista de lista / miniaturas");
    viewList->setAutoRaise(true);
    connect(viewList, &QToolButton::clicked, this, [this, viewList] {
        icons_ = !icons_;
        viewList->setIcon(theme::icon(icons_ ? "grid" : "list", theme::text, 16));
        tree_->setIconSize(icons_ ? QSize(128, 72) : QSize(48, 27));
        refresh();
    });
    bh->addWidget(viewList);
    bh->addStretch();
    add("import", "Importar medios (Ctrl+I)", "import");
    add("music", "Importar paquete de videoclip (.zip)", "import_package");
    add("bin", "Nueva carpeta", "new_bin");
    auto *nw = add("new", "Nuevo elemento", "");
    disconnect(nw, nullptr, nullptr, nullptr);
    connect(nw, &QToolButton::clicked, this, [this, nw] {
        QMenu m;
        m.addAction("Secuencia…", [this] { emit request("new_sequence"); });
        m.addAction("Título", [this] { emit request("new_title"); });
        m.addAction("Mate de color", [this] { emit request("new_color"); });
        m.addAction("Degradado", [this] { emit request("new_gradient"); });
        m.addAction("Barras y tono", [this] { emit request("new_bars"); });
        m.exec(nw->mapToGlobal(QPoint(0, nw->height())));
    });
    add("trash", "Eliminar (Supr)", "delete_media");
    v->addWidget(bottom);

    connect(search_, &QLineEdit::textChanged, this, &ProjectPanel::refresh);
    connect(doc_, &Doc::changed, this, &ProjectPanel::refresh);
    connect(&MediaCache::instance(), &MediaCache::ready, this, [this] {
        // Only icons change: update them in place.
        auto proj = doc_->project();
        for (QTreeWidgetItemIterator it(tree_); *it; ++it) {
            if ((*it)->data(0, KindRole).toString() == "bin" || !(*it)->icon(0).isNull()) continue;
            if (auto m = proj->mediaById((*it)->data(0, IdRole).toString()); m && (m->hasVideo || m->kind == "image")) {
                QImage th = MediaCache::instance().thumb(m->path, m->kind == "image" ? 0.0 : std::min(1.0, m->duration / 3));
                if (!th.isNull() && th.width() > 1) (*it)->setIcon(0, QIcon(QPixmap::fromImage(th)));
            }
        }
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        QString kind = it->data(0, KindRole).toString(), id = it->data(0, IdRole).toString();
        if (kind == "sequence") emit openSequence(id);
        else if (kind != "bin") emit openInSource(id);
    });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        auto sel = selectedMedia();
        if (sel.size() == 1) doc_->setSelectedMedia(sel[0]);
    });
    connect(tree_, &QTreeWidget::customContextMenuRequested, this, &ProjectPanel::contextMenu);
    connect(tree_, &MediaTree::filesDropped, this, &ProjectPanel::importFiles);
    connect(tree_, &MediaTree::movedToBin, this, [this](const QStringList &ids, const QString &bin) {
        doc_->edit("Mover a carpeta", [&] {
            for (auto &id : ids)
                if (auto m = doc_->project()->mediaById(id)) m->bin = bin;
        });
    });
    connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int col) {
        if (col != 0) return;
        QString kind = it->data(0, KindRole).toString(), id = it->data(0, IdRole).toString(), name = it->text(0);
        if (kind == "sequence") {
            auto s = doc_->project()->sequenceById(id);
            if (s && s->name != name) doc_->edit("Renombrar", [&] { doc_->project()->sequenceById(id)->name = name; });
        } else if (kind != "bin") {
            auto m = doc_->project()->mediaById(id);
            if (m && m->name != name) doc_->edit("Renombrar", [&] { doc_->project()->mediaById(id)->name = name; });
        }
    });
    refresh();
}

QStringList ProjectPanel::selectedMedia() const {
    QStringList out;
    for (auto *it : tree_->selectedItems())
        if (it->data(0, KindRole).toString() != "bin") out << it->data(0, IdRole).toString();
    return out;
}

QString ProjectPanel::currentBin() const {
    auto *it = tree_->currentItem();
    if (!it) return {};
    return it->data(0, BinRole).toString();
}

void ProjectPanel::refresh() {
    auto proj = doc_->project();
    QSignalBlocker block(tree_);
    // Keep expansion and selection.
    QSet<QString> expanded, selected;
    for (QTreeWidgetItemIterator it(tree_); *it; ++it) {
        if ((*it)->isExpanded()) expanded.insert((*it)->data(0, BinRole).toString());
        if ((*it)->isSelected()) selected.insert((*it)->data(0, IdRole).toString());
    }
    bool first = tree_->topLevelItemCount() == 0;
    tree_->clear();
    QString filter = search_->text().trimmed();
    std::map<QString, QTreeWidgetItem *> bins;
    std::function<QTreeWidgetItem *(const QString &)> binItem = [&](const QString &path) -> QTreeWidgetItem * {
        if (path.isEmpty()) return nullptr;
        auto it = bins.find(path);
        if (it != bins.end()) return it->second;
        int slash = path.lastIndexOf('/');
        QTreeWidgetItem *parent = slash > 0 ? binItem(path.left(slash)) : nullptr;
        auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        item->setText(0, slash > 0 ? path.mid(slash + 1) : path);
        item->setIcon(0, theme::icon("folder", QColor(0xd8, 0xb0, 0x5a), 18));
        item->setData(0, KindRole, "bin");
        item->setData(0, IdRole, path);
        item->setData(0, BinRole, path);
        item->setExpanded(first || expanded.contains(path));
        bins[path] = item;
        return item;
    };
    if (filter.isEmpty())
        for (auto &b : proj->bins) binItem(b);
    int n = 0;
    auto fpsOf = [&] { auto s = proj->sequence(); return s ? s->fps() : 25.0; };
    for (auto &s : proj->sequences) {
        if (!filter.isEmpty() && !s->name.contains(filter, Qt::CaseInsensitive)) continue;
        auto *parent = binItem(s->extra.value("bin").toString());
        auto *it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        it->setText(0, s->name);
        it->setIcon(0, theme::icon("sequence", theme::seqClip.lighter(130), 18));
        it->setText(1, "Secuencia");
        it->setText(2, timecode(s->duration(), s->fps()));
        it->setText(3, QString("%1×%2").arg(s->width).arg(s->height));
        it->setText(4, QString::number(s->fps(), 'g', 4));
        it->setData(0, KindRole, "sequence");
        it->setData(0, IdRole, s->id);
        it->setFlags(it->flags() | Qt::ItemIsEditable);
        if (s->id == proj->activeSequence) {
            QFont f = it->font(0);
            f.setBold(true);
            it->setFont(0, f);
        }
        ++n;
    }
    for (auto &m : proj->media) {
        if (m->kind == "sequence") continue;
        if (!filter.isEmpty() && !m->name.contains(filter, Qt::CaseInsensitive) &&
            !m->extra.value("prompt").toString().contains(filter, Qt::CaseInsensitive))
            continue;
        auto *parent = filter.isEmpty() ? binItem(m->bin) : nullptr;
        auto *it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        it->setText(0, m->name);
        QString kind = m->kind == "image" ? "Imagen" : m->hasVideo ? (m->aiGenerated ? "Vídeo IA" : "Vídeo") : "Audio";
        it->setText(1, kind);
        if (m->kind != "image") it->setText(2, timecode(std::llround(m->duration * fpsOf()), fpsOf()));
        if (m->width) it->setText(3, QString("%1×%2").arg(m->width).arg(m->height));
        if (m->fps > 0) it->setText(4, QString::number(m->fps, 'g', 4));
        else if (m->hasAudio && !m->hasVideo) it->setText(4, QString("%1 Hz").arg(m->sampleRate));
        QIcon icon = theme::icon(m->kind == "image" ? "image" : m->hasVideo ? "film" : "wave",
                                 m->hasVideo || m->kind == "image" ? theme::videoClip.lighter(140) : theme::audioClip.lighter(140), 18);
        if (m->hasVideo || m->kind == "image") {
            QImage th = MediaCache::instance().thumb(m->path, m->kind == "image" ? 0.0 : std::min(1.0, m->duration / 3));
            if (!th.isNull() && th.width() > 1) icon = QIcon(QPixmap::fromImage(th));
        }
        it->setIcon(0, icon);
        QString tip = m->path;
        if (!m->extra.value("prompt").toString().isEmpty())
            tip = QString("<b>%1</b> · %2<br><br>%3<br><br><span style='color:#8c8c96'>%4</span>")
                      .arg(m->extra.value("shot_id").toString(), m->extra.value("scene").toString(),
                           m->extra.value("prompt").toString().toHtmlEscaped().replace("\n", "<br>"), m->path.toHtmlEscaped());
        it->setToolTip(0, tip);
        it->setData(0, KindRole, m->kind);
        it->setData(0, IdRole, m->id);
        it->setData(0, BinRole, m->bin);
        it->setFlags(it->flags() | Qt::ItemIsEditable);
        if (!QFileInfo::exists(m->path)) it->setForeground(0, theme::unrendered);
        if (selected.contains(m->id)) it->setSelected(true);
        ++n;
    }
    count_->setText(QString("%1 elementos").arg(n));
}

void ProjectPanel::contextMenu(const QPoint &p) {
    QMenu m(this);
    auto sel = selectedMedia();
    auto *it = tree_->itemAt(p);
    QString kind = it ? it->data(0, KindRole).toString() : QString();
    if (it && kind == "bin") {
        QString bin = it->data(0, BinRole).toString();
        m.addAction("Cambiar nombre…", [this, bin] {
            bool ok = false;
            QString n = QInputDialog::getText(this, "Carpeta", "Nombre:", QLineEdit::Normal, bin.section('/', -1), &ok);
            if (!ok || n.trimmed().isEmpty()) return;
            QString parent = bin.contains('/') ? bin.section('/', 0, -2) + "/" : QString();
            QString nb = parent + n.trimmed();
            doc_->edit("Renombrar carpeta", [&] {
                auto p2 = doc_->project();
                for (auto &b : p2->bins)
                    if (b == bin || b.startsWith(bin + "/")) b = nb + b.mid(bin.size());
                for (auto &md : p2->media)
                    if (md->bin == bin || md->bin.startsWith(bin + "/")) md->bin = nb + md->bin.mid(bin.size());
            });
        });
        m.addAction("Eliminar carpeta (los medios pasan a la raíz)", [this, bin] {
            doc_->edit("Eliminar carpeta", [&] {
                auto p2 = doc_->project();
                p2->bins.erase(std::remove_if(p2->bins.begin(), p2->bins.end(), [&](const QString &b) { return b == bin || b.startsWith(bin + "/"); }),
                               p2->bins.end());
                for (auto &md : p2->media)
                    if (md->bin == bin || md->bin.startsWith(bin + "/")) md->bin.clear();
            });
        });
        bool package = false;
        for (auto &md : doc_->project()->media)
            if (md->extra.value("package").toString() == bin) package = true;
        if (package) {
            m.addSeparator();
            m.addAction(theme::icon("music"), "Montar el videoclip de este paquete…", [this, bin] { emit request("package_build:" + bin); });
            m.addAction(theme::icon("ai"), "Crear el videoclip con IA (todos los planos)…", [this, bin] { emit request("package_ai:" + bin); });
            m.addAction(theme::icon("mic"), "Sincronizar labios con la canción…", [this, bin] { emit request("package_lips:" + bin); });
        }
        m.exec(tree_->viewport()->mapToGlobal(p));
        return;
    }
    if (!sel.isEmpty()) {
        if (sel.size() == 1 && kind == "sequence") m.addAction("Abrir en la línea de tiempo", [this, sel] { emit openSequence(sel[0]); });
        else if (sel.size() == 1) m.addAction("Abrir en el monitor de origen", [this, sel] { emit openInSource(sel[0]); });
        m.addAction("Nueva secuencia a partir del clip", [this] { emit request("sequence_from_clip"); });
        m.addAction("Insertar en la línea de tiempo (,)", [this] { emit request("insert_selected"); });
        m.addAction("Sobrescribir en la línea de tiempo (.)", [this] { emit request("overwrite_selected"); });
        bool hasPhotos = false;
        for (auto &id : sel)
            if (auto md = doc_->project()->mediaById(id); md && md->kind == "image") hasPhotos = true;
        if (hasPhotos) m.addAction(theme::icon("ai"), "Animar con IA (con su prompt)…", [this] { emit request("ai_animate_selected"); });
        bool hasVideo = false;
        for (auto &id : sel)
            if (auto md = doc_->project()->mediaById(id); md && md->hasVideo) hasVideo = true;
        if (hasVideo) m.addAction(theme::icon("ai"), "Generar sonido con IA…", [this] { emit request("ai_sound_media"); });
        m.addSeparator();
        if (sel.size() == 1 && kind != "sequence")
            m.addAction("Mostrar en el explorador", [this, sel] {
                if (auto md = doc_->project()->mediaById(sel[0])) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(md->path).path()));
            });
        if (sel.size() == 1 && kind != "sequence") m.addAction("Volver a vincular el medio…", [this] { emit request("relink"); });
        m.addAction("Eliminar", [this] { emit request("delete_media"); });
    } else {
        m.addAction("Importar…", [this] { emit request("import"); });
        m.addAction("Importar paquete de videoclip (.zip)…", [this] { emit request("import_package"); });
        m.addAction("Nueva carpeta", [this] { emit request("new_bin"); });
        m.addAction("Nueva secuencia…", [this] { emit request("new_sequence"); });
    }
    m.exec(tree_->viewport()->mapToGlobal(p));
}

}  // namespace mj
