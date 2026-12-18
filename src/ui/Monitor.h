// Source and Program monitors: the picture, a scrub bar with in/out, timecodes and the transport buttons.
#pragma once
#include <QComboBox>
#include <QImage>
#include <QLabel>
#include <QToolButton>
#include <QWidget>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QListWidget>
#include <optional>

namespace mj {

class Screen : public QWidget {
    Q_OBJECT
public:
    explicit Screen(QWidget *parent = nullptr);
    void setImage(const QImage &img);
    void setAspect(int w, int h);
    void setZoom(double z) { zoom_ = z; update(); }  // 0 = fit
    void setSafeMargins(bool on) { safe_ = on; update(); }
    void setMessage(const QString &m) { message_ = m; update(); }
    QRectF pictureRect() const;

signals:
    void dropped(const QStringList &mediaIds);
    void doubleClicked();

protected:
    void paintEvent(QPaintEvent *) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *) override { emit doubleClicked(); }

private:
    QImage img_;
    int aw_ = 16, ah_ = 9;
    double zoom_ = 0;
    bool safe_ = false;
    QString message_;
};

class ScrubBar : public QWidget {
    Q_OBJECT
public:
    explicit ScrubBar(QWidget *parent = nullptr);
    void setRange(long long duration) { dur_ = std::max(1LL, duration); update(); }
    void setPos(long long f) { pos_ = f; update(); }
    void setInOut(std::optional<long long> a, std::optional<long long> b) { in_ = a; out_ = b; update(); }
signals:
    void scrubbed(long long frame);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;

private:
    long long dur_ = 1, pos_ = 0;
    std::optional<long long> in_, out_;
};

class Monitor : public QWidget {
    Q_OBJECT
public:
    Monitor(const QString &title, bool program, QWidget *parent = nullptr);
    Screen *screen() const { return screen_; }
    void setFps(double fps) { fps_ = fps; }
    void setPosition(long long f, long long duration);
    void setInOut(std::optional<long long> a, std::optional<long long> b);
    void setPlaying(bool p);
    void setTitle(const QString &t);
    double resolution() const;  // 1, 0.5, 0.25

signals:
    void playToggled();
    void stepped(int delta);
    void seek(long long frame);
    void markIn();
    void markOut();
    void goIn();
    void goOut();
    void action(const QString &name);  // insert, overwrite, lift, extract, export_frame, loop, marker
    void resolutionChanged(double scale);
    void timecodeEntered(const QString &tc);

private:
    QToolButton *btn(const QString &icon, const QString &tip, const char *slotName = nullptr);
    Screen *screen_;
    ScrubBar *scrub_;
    QLabel *title_, *dur_;
    QLineEdit *tc_;
    QToolButton *play_;
    QComboBox *zoom_, *res_;
    double fps_ = 25;
    bool program_;
};

}  // namespace mj
