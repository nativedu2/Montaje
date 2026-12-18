// Effects panel: video and audio effects and transitions by category, with search. Drag onto a clip or a cut,
// or double-click to apply to the selection.
#pragma once
#include "Doc.h"
#include <QTreeWidget>
#include <QWidget>

namespace mj {

class EffectsTree : public QTreeWidget {
    Q_OBJECT
public:
    using QTreeWidget::QTreeWidget;

protected:
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override;
    QStringList mimeTypes() const override;
};

class EffectsPanel : public QWidget {
    Q_OBJECT
public:
    EffectsPanel(Doc *doc, QWidget *parent = nullptr);
signals:
    void status(const QString &);

private:
    void fill(const QString &filter);
    void apply(QTreeWidgetItem *it);
    Doc *doc_;
    EffectsTree *tree_;
};

}  // namespace mj
