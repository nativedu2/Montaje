#include "Monitor.h"
#include "Doc.h"
#include "Theme.h"

#include <QDragEnterEvent>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

namespace mj {

Screen::Screen(QWidget *parent) : QWidget(parent) {
    setAcceptDrops(true);
    setMinimumSize(160, 90);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void Screen::setImage(const QImage &img) {
    img_ = img;
    message_.clear();
    update();
}

void Screen::setAspect(int w, int h) {
    aw_ = std::max(1, w);
    ah_ = std::max(1, h);
    update();
}

QRectF Screen::pictureRect() const {
    QRectF r = rect().adjusted(6, 6, -6, -6);
    double a = double(aw_) / ah_;
    double w = r.width(), h = r.height();
    if (zoom_ > 0) {
        w = aw_ * zoom_ / devicePixelRatioF();
        h = ah_ * zoom_ / devicePixelRatioF();
    } else if (w / h > a) {
        w = h * a;
    } else {
        h = w / a;
    }
    return QRectF(r.center().x() - w / 2, r.center().y() - h / 2, w, h);
}

void Screen::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0x10, 0x10, 0x12));
    QRectF pr = pictureRect();
    p.fillRect(pr, Qt::black);
    if (!img_.isNull()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(pr, img_);
    }
    if (safe_) {
        p.setPen(QPen(QColor(255, 255, 255, 90), 1));
        p.drawRect(pr.adjusted(pr.width() * 0.05, pr.height() * 0.05, -pr.width() * 0.05, -pr.height() * 0.05));
        p.drawRect(pr.adjusted(pr.width() * 0.1, pr.height() * 0.1, -pr.width() * 0.1, -pr.height() * 0.1));
    }
    if (!message_.isEmpty()) {
        p.setPen(theme::dim);
        p.drawText(pr, Qt::AlignCenter | Qt::TextWordWrap, message_);
    }
}

void Screen::dragEnterEvent(QDragEnterEvent *e) {
    if (e->mimeData()->hasFormat("application/x-montaje-media")) e->acceptProposedAction();
}

void Screen::dropEvent(QDropEvent *e) {
    QStringList ids = QString::fromUtf8(e->mimeData()->data("application/x-montaje-media")).split(',', Qt::SkipEmptyParts);
    if (!ids.isEmpty()) emit dropped(ids);
}

// ------------------------------------------------------------------ scrub bar
ScrubBar::ScrubBar(QWidget *parent) : QWidget(parent) {
    setFixedHeight(22);
    setCursor(Qt::PointingHandCursor);
}

void ScrubBar::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QRectF r = rect().adjusted(8, 0, -8, 0);
    p.fillRect(rect(), theme::panel);
    auto x = [&](long long f) { return r.left() + r.width() * double(f) / dur_; };
    p.setPen(QPen(theme::line, 1));
    p.drawLine(QPointF(r.left(), 15.5), QPointF(r.right(), 15.5));
    for (int k = 0; k <= 10; ++k) p.drawLine(QPointF(r.left() + r.width() * k / 10, 12), QPointF(r.left() + r.width() * k / 10, 18));
    if (in_ || out_) {
        double a = x(in_.value_or(0)), b = x(out_.value_or(dur_));
        p.fillRect(QRectF(a, 13, b - a, 5), QColor(0x3d, 0x9b, 0xff, 110));
    }
    double px = x(pos_);
    QPainterPath head;
    head.moveTo(px - 6, 1);
    head.lineTo(px + 6, 1);
    head.lineTo(px + 6, 7);
    head.lineTo(px, 12);
    head.lineTo(px - 6, 7);
    head.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(theme::playhead);
    p.drawPath(head);
    p.fillRect(QRectF(px - 0.75, 11, 1.5, 11), theme::playhead);
}

void ScrubBar::mousePressEvent(QMouseEvent *e) { mouseMoveEvent(e); }
void ScrubBar::mouseMoveEvent(QMouseEvent *e) {
    double w = width() - 16;
    long long f = std::llround(std::clamp((e->position().x() - 8) / w, 0.0, 1.0) * double(dur_));
    emit scrubbed(std::min(f, dur_ - 1));
}

// ------------------------------------------------------------------ monitor
QToolButton *Monitor::btn(const QString &icon, const QString &tip, const char *) {
    auto *b = new QToolButton;
    b->setIcon(theme::icon(icon, theme::text, 18));
    b->setIconSize(QSize(18, 18));
    b->setToolTip(tip);
    b->setAutoRaise(true);
    return b;
}

Monitor::Monitor(const QString &title, bool program, QWidget *parent) : QWidget(parent), program_(program) {
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    title_ = new QLabel(title);
    title_->setStyleSheet("color:#8c8c96; padding:4px 8px; font-weight:600;");
    title_->setVisible(false);
    v->addWidget(title_);
    screen_ = new Screen;
    v->addWidget(screen_, 1);

    auto *info = new QWidget;
    info->setObjectName("monitorBar");
    auto *ih = new QHBoxLayout(info);
    ih->setContentsMargins(8, 2, 8, 2);
    tc_ = new QLineEdit("00:00:00:00");
    tc_->setObjectName("timecode");
    tc_->setFrame(false);
    tc_->setFixedWidth(150);
    tc_->setStyleSheet("background:transparent; border:none;");
    tc_->setToolTip("Tiempo actual. Escribe un código de tiempo y pulsa Intro para ir a él.");
    connect(tc_, &QLineEdit::returnPressed, this, [this] { emit timecodeEntered(tc_->text()); });
    ih->addWidget(tc_);
    zoom_ = new QComboBox;
    zoom_->addItems({"Encajar", "25%", "50%", "75%", "100%", "150%", "200%"});
    zoom_->setToolTip("Nivel de zoom");
    ih->addStretch();
    ih->addWidget(zoom_);
    res_ = new QComboBox;
    res_->addItems({"Completa", "1/2", "1/4"});
    res_->setCurrentIndex(1);
    res_->setToolTip("Resolución de reproducción (más baja = más fluida)");
    ih->addWidget(res_);
    ih->addStretch();
    dur_ = new QLabel("00:00:00:00");
    dur_->setStyleSheet("color:#d6d6dc; font-family:Consolas,'DejaVu Sans Mono',monospace; font-size:11pt;");
    ih->addWidget(dur_);
    v->addWidget(info);
    connect(zoom_, &QComboBox::currentIndexChanged, this, [this](int i) {
        static const double z[] = {0, 0.25, 0.5, 0.75, 1, 1.5, 2};
        screen_->setZoom(z[i]);
    });
    connect(res_, &QComboBox::currentIndexChanged, this, [this] { emit resolutionChanged(resolution()); });

    scrub_ = new ScrubBar;
    v->addWidget(scrub_);
    connect(scrub_, &ScrubBar::scrubbed, this, &Monitor::seek);

    auto *bar = new QWidget;
    bar->setObjectName("monitorBar");
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(6, 2, 6, 4);
    h->setSpacing(1);
    auto add = [&](const QString &ic, const QString &tip) {
        auto *b = btn(ic, tip);
        h->addWidget(b);
        return b;
    };
    h->addStretch();
    auto *bm = add("marker", "Añadir marcador (M)");
    connect(bm, &QToolButton::clicked, this, [this] { emit action("marker"); });
    connect(add("mark_in", "Marcar entrada (I)"), &QToolButton::clicked, this, &Monitor::markIn);
    connect(add("mark_out", "Marcar salida (O)"), &QToolButton::clicked, this, &Monitor::markOut);
    h->addSpacing(8);
    connect(add("go_in", "Ir a la entrada (Mayús+I)"), &QToolButton::clicked, this, &Monitor::goIn);
    connect(add("step_back", "Retroceder un fotograma (Flecha izquierda)"), &QToolButton::clicked, this, [this] { emit stepped(-1); });
    play_ = add("play", "Reproducir / Detener (Espacio)");
    play_->setIconSize(QSize(22, 22));
    connect(play_, &QToolButton::clicked, this, &Monitor::playToggled);
    connect(add("step_fwd", "Avanzar un fotograma (Flecha derecha)"), &QToolButton::clicked, this, [this] { emit stepped(1); });
    connect(add("go_out", "Ir a la salida (Mayús+O)"), &QToolButton::clicked, this, &Monitor::goOut);
    h->addSpacing(8);
    if (program) {
        connect(add("lift", "Levantar (;)"), &QToolButton::clicked, this, [this] { emit action("lift"); });
        connect(add("extract", "Extraer (')"), &QToolButton::clicked, this, [this] { emit action("extract"); });
    } else {
        connect(add("insert", "Insertar (,)"), &QToolButton::clicked, this, [this] { emit action("insert"); });
        connect(add("overwrite", "Sobrescribir (.)"), &QToolButton::clicked, this, [this] { emit action("overwrite"); });
    }
    connect(add("camera", "Exportar fotograma (Ctrl+Mayús+E)"), &QToolButton::clicked, this, [this] { emit action("export_frame"); });
    auto *loop = add("loop", "Reproducción en bucle");
    loop->setCheckable(true);
    connect(loop, &QToolButton::toggled, this, [this](bool on) { emit action(on ? "loop_on" : "loop_off"); });
    h->addStretch();
    v->addWidget(bar);
}

void Monitor::setTitle(const QString &t) {
    title_->setText(t);
    title_->setVisible(!t.isEmpty());
}

void Monitor::setPosition(long long f, long long duration) {
    if (!tc_->hasFocus()) tc_->setText(timecode(f, fps_));
    dur_->setText(timecode(duration, fps_));
    scrub_->setRange(duration);
    scrub_->setPos(f);
}

void Monitor::setInOut(std::optional<long long> a, std::optional<long long> b) { scrub_->setInOut(a, b); }

void Monitor::setPlaying(bool p) { play_->setIcon(theme::icon(p ? "stop" : "play", theme::text, 22)); }

double Monitor::resolution() const {
    static const double r[] = {1.0, 0.5, 0.25};
    return r[std::clamp(res_->currentIndex(), 0, 2)];
}

}  // namespace mj
