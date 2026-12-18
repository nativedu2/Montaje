// The timeline panel: track headers, time ruler, clips with thumbnails and waveforms, transitions, markers, and the
// editing tools (selection, track select, ripple, rolling, rate stretch, razor, slip, slide, pen, hand, zoom, type).
#pragma once
#include "Doc.h"
#include <QPointer>
#include <QScrollBar>
#include <QWidget>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QListWidget>
#include <optional>
#include <set>

namespace mj {

class Player;

enum class Tool { Select, TrackSelect, Ripple, Roll, Rate, Razor, Slip, Slide, Pen, Hand, Zoom, Type };

class TimelineCanvas : public QWidget {
    Q_OBJECT
public:
    TimelineCanvas(Doc *doc, QWidget *parent = nullptr);
    void setTool(Tool t);
    Tool tool() const { return tool_; }
    void setSnap(bool on) { snap_ = on; }
    bool snap() const { return snap_; }
    void setLinkedSelection(bool on) { linked_ = on; }
    bool linkedSelection() const { return linked_; }
    void setPlayer(Player *p) { player_ = p; }
    double pxPerFrame() const { return ppf_; }
    void setZoom(double ppf, double anchorFrame = -1);
    void zoomBy(double factor);
    void zoomToFit();
    void setScrollFrame(double f);
    double scrollFrame() const { return x0_; }
    void ensurePlayheadVisible(bool page);
    void setScrollY(int y);
    int contentHeight() const;
    void setTrackHeight(int h);
    int trackHeight() const { return trackH_; }
    QStringList selectedIds() const;
    TrackP trackAtY(int y, bool *isVideo = nullptr) const;
    int headerWidth() const { return headerW_; }

signals:
    void scrolled();
    void openSequence(const QString &id);
    void openInSource(const QString &mediaId);
    void request(const QString &action);   // MainWindow handles dialogs: speed, nest, etc.
    void status(const QString &message);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dragLeaveEvent(QDragLeaveEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void leaveEvent(QEvent *) override;

private:
    struct Row {
        TrackP track;
        bool video;
        int y, h, index;
    };
    std::vector<Row> rows() const;
    const Row *rowAt(int y) const;
    double frameAtX(double x) const { return x0_ + (x - headerW_) / ppf_; }
    double xAt(double f) const { return headerW_ + (f - x0_) * ppf_; }
    ClipP clipAt(const QPoint &p, const Row **row = nullptr) const;
    QString edgeAt(const QPoint &p, ClipP &clip) const;  // "head" | "tail" | ""
    TransitionP transitionAt(const QPoint &p) const;
    long long snapped(long long f, const QSet<QString> &exclude, bool *hit = nullptr) const;
    void paintHeader(QPainter &p, const Row &r);
    void paintClip(QPainter &p, const Row &r, const Clip &c);
    void paintRuler(QPainter &p);
    void headerClick(const Row &r, const QPoint &pos, QMouseEvent *e);
    void applyDrag(const QPoint &pos, Qt::KeyboardModifiers mods);
    QStringList withLinked(const QStringList &ids) const;
    void setCursorFor(const QPoint &pos, Qt::KeyboardModifiers mods);
    void dropMediaAt(const QStringList &ids, const QPoint &pos, bool insert);

    Doc *doc_;
    Player *player_ = nullptr;
    Tool tool_ = Tool::Select;
    bool snap_ = true, linked_ = true;
    double ppf_ = 4.0, x0_ = 0;
    int y0_ = 0, headerW_ = 176, rulerH_ = 30, trackH_ = 46, gapH_ = 8;

    enum class Drag { None, Playhead, Move, Trim, Marquee, Slip, Slide, Hand, Volume, TransitionEdge } drag_ = Drag::None;
    QPoint pressPos_, lastPos_;
    double pressFrame_ = 0, pressX0_ = 0;
    int pressY0_ = 0;
    ClipP pressClip_;
    QString pressEdge_;
    QStringList dragIds_;
    long long dragDelta_ = 0, dragMin_ = -1, dragMax_ = 0;
    int dragTracks_ = 0;
    bool dragCopy_ = false, dragInsert_ = false, dragStarted_ = false;
    QRect marquee_;
    long long snapLine_ = -1;
    // drag & drop preview
    QStringList dropIds_;
    QPoint dropPos_;
    bool dropInsert_ = false;
    std::set<long long> cached_;
    long long hoverFrame_ = -1;
};

class Timeline : public QWidget {
    Q_OBJECT
public:
    Timeline(Doc *doc, QWidget *parent = nullptr);
    TimelineCanvas *canvas() const { return canvas_; }
    void updateScrollbars();
    void setTimecode(long long f);

private:
    Doc *doc_;
    TimelineCanvas *canvas_;
    QScrollBar *h_, *v_;
    QLabel *title_;
    QLineEdit *tc_;
};

}  // namespace mj
