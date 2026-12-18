// Project panel: media and sequences organised in bins, list or thumbnail view, search, drag to the timeline.
#pragma once
#include "Doc.h"
#include <QTreeWidget>
#include <QWidget>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QListWidget>

namespace mj {

class MediaTree : public QTreeWidget {
    Q_OBJECT
public:
    using QTreeWidget::QTreeWidget;

protected:
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override;
    void dropEvent(QDropEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
signals:
    void filesDropped(const QStringList &files, const QString &bin);
    void movedToBin(const QStringList &mediaIds, const QString &bin);
};

class ProjectPanel : public QWidget {
    Q_OBJECT
public:
    ProjectPanel(Doc *doc, QWidget *parent = nullptr);
    QStringList selectedMedia() const;
    QString currentBin() const;
    void refresh();

signals:
    void request(const QString &action);  // import, import_package, new_sequence, new_title, ...
    void importFiles(const QStringList &files, const QString &bin);
    void openInSource(const QString &mediaId);
    void openSequence(const QString &sequenceId);

private:
    void contextMenu(const QPoint &p);
    Doc *doc_;
    MediaTree *tree_;
    QLineEdit *search_;
    QLabel *count_;
    bool icons_ = false;
};

}  // namespace mj
