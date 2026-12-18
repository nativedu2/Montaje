// Effect Controls: every parameter of the selected clip (motion, opacity, volume, pan, generator and effects) or of
// the selected transition, with keyframes at the playhead. Built from the effect catalogue, so every effect gets
// its controls without hand-written panels.
#pragma once
#include "Doc.h"
#include <QWidget>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QListWidget>
#include <functional>

class QVBoxLayout;
class QScrollArea;

namespace mj {

struct ParamDef;

// A number you can drag left/right or click to type, like the blue values in editing suites.
class HotNumber : public QWidget {
    Q_OBJECT
public:
    HotNumber(QWidget *parent = nullptr);
    void setRange(double lo, double hi, double step, int decimals);
    void setValue(double v);
    double value() const { return v_; }
    void setUnit(const QString &u) { unit_ = u; update(); }
    QSize sizeHint() const override { return QSize(70, 20); }
signals:
    void changed(double v);  // while dragging
    void finished();         // drag released or value typed

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;

private:
    void edit();
    double v_ = 0, lo_ = -1e9, hi_ = 1e9, step_ = 1, pressV_ = 0;
    int dec_ = 1;
    QPoint press_;
    bool dragging_ = false;
    QString unit_;
};

class EffectControls : public QWidget {
    Q_OBJECT
public:
    EffectControls(Doc *doc, QWidget *parent = nullptr);
    void rebuild();
    void refreshValues();

signals:
    void status(const QString &);

private:
    QString signature() const;
    void addEffectBox(const QString &clipId, const QString &effectId, bool fixed, const QString &title, bool canRemove);
    QWidget *paramRow(const QString &clipId, const QString &effectId, const ParamDef &pd);
    void addTransitionBox(const QString &transitionId);

    Doc *doc_;
    QScrollArea *scroll_;
    QWidget *body_ = nullptr;
    QVBoxLayout *lay_ = nullptr;
    QLabel *header_;
    QString sig_;
    std::vector<std::function<void()>> updaters_;
};

}  // namespace mj
