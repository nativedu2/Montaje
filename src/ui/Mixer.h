// Audio meters and the audio track mixer (faders, pan, mute/solo per track and the master).
#pragma once
#include "Doc.h"
#include <QWidget>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QListWidget>
#include <map>

namespace mj {

class Meter : public QWidget {
    Q_OBJECT
public:
    explicit Meter(QWidget *parent = nullptr, bool scale = false);
    void setLevels(float l, float r);  // linear peaks
    QSize sizeHint() const override { return QSize(scale_ ? 46 : 18, 160); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    float l_ = 0, r_ = 0, holdL_ = 0, holdR_ = 0;
    int holdTicks_ = 0;
    bool scale_;
};

class Mixer : public QWidget {
    Q_OBJECT
public:
    Mixer(Doc *doc, QWidget *parent = nullptr);
    void setMeters(const std::map<QString, std::pair<float, float>> &m);
    void rebuild();

private:
    Doc *doc_;
    QHBoxLayout *strips_;
    QWidget *box_;
    std::map<QString, Meter *> meters_;
    std::vector<std::function<void()>> updaters_;
    QString sig_;
};

}  // namespace mj
