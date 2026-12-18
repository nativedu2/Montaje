#include "Theme.h"
#include <QApplication>
#include <QFont>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QStyleFactory>
#include <cmath>

namespace mj::theme {

QString styleSheet() {
    return QStringLiteral(R"(
QWidget { color: #d6d6dc; font-size: 9pt; }
QMainWindow, QDialog { background: #1b1b1d; }
QMainWindow::separator { background: #1b1b1d; width: 4px; height: 4px; }
QMainWindow::separator:hover { background: #3d9bff; }
QDockWidget { titlebar-close-icon: none; color: #c8c8d0; }
QDockWidget::title { background: #1b1b1d; padding: 5px 8px; text-align: left; }
QMenuBar { background: #1b1b1d; border-bottom: 1px solid #111; }
QMenuBar::item { padding: 5px 10px; background: transparent; }
QMenuBar::item:selected { background: #2f2f35; border-radius: 3px; }
QMenu { background: #26262a; border: 1px solid #3a3a40; padding: 4px; }
QMenu::item { padding: 5px 26px 5px 22px; border-radius: 3px; }
QMenu::item:selected { background: #3d9bff; color: white; }
QMenu::item:disabled { color: #66666e; }
QMenu::separator { height: 1px; background: #3a3a40; margin: 4px 8px; }
QToolBar { background: #1b1b1d; border: none; spacing: 2px; padding: 2px; }
QToolButton { background: transparent; border: 1px solid transparent; border-radius: 4px; padding: 3px; }
QToolButton:hover { background: #33333a; }
QToolButton:checked { background: #2a3f5c; border: 1px solid #3d9bff; }
QToolButton:pressed { background: #1d2a3d; }
QPushButton { background: #33333a; border: 1px solid #44444c; border-radius: 4px; padding: 5px 14px; }
QPushButton:hover { background: #3c3c44; border-color: #55555e; }
QPushButton:pressed { background: #2a2a30; }
QPushButton:default { background: #2f7fd8; border-color: #3d9bff; color: white; }
QPushButton:default:hover { background: #3d8ee8; }
QPushButton:disabled { color: #66666e; background: #2a2a2e; }
QLineEdit, QPlainTextEdit, QTextEdit, QSpinBox, QDoubleSpinBox, QComboBox {
  background: #151517; border: 1px solid #3a3a40; border-radius: 3px; padding: 3px 5px; selection-background-color: #3d9bff; }
QLineEdit:focus, QPlainTextEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: #3d9bff; }
QComboBox::drop-down { border: none; width: 18px; }
QComboBox QAbstractItemView { background: #26262a; border: 1px solid #3a3a40; selection-background-color: #3d9bff; }
QTabWidget::pane { border: none; background: #232326; }
QTabBar::tab { background: transparent; color: #8c8c96; padding: 6px 12px; border: none; }
QTabBar::tab:selected { color: #ffffff; border-bottom: 2px solid #3d9bff; }
QTabBar::tab:hover { color: #d6d6dc; }
QTreeView, QListView, QTableView, QTreeWidget, QListWidget {
  background: #1f1f22; alternate-background-color: #242428; border: none; outline: none; }
QTreeView::item, QListView::item { padding: 3px; }
QTreeView::item:selected, QListView::item:selected, QTableView::item:selected { background: #2f5f99; color: white; }
QTreeView::item:hover, QListView::item:hover { background: #2c2c32; }
QHeaderView::section { background: #232326; color: #8c8c96; border: none; border-right: 1px solid #2f2f35; padding: 4px; }
QScrollBar:vertical { background: #1b1b1d; width: 11px; margin: 0; }
QScrollBar:horizontal { background: #1b1b1d; height: 11px; margin: 0; }
QScrollBar::handle { background: #44444c; border-radius: 4px; min-height: 24px; min-width: 24px; margin: 2px; }
QScrollBar::handle:hover { background: #5a5a64; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }
QSlider::groove:horizontal { height: 4px; background: #3a3a40; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #3d9bff; border-radius: 2px; }
QSlider::handle:horizontal { background: #e6e6ea; width: 12px; margin: -5px 0; border-radius: 6px; }
QSlider::groove:vertical { width: 4px; background: #3a3a40; border-radius: 2px; }
QSlider::handle:vertical { background: #e6e6ea; height: 12px; margin: 0 -5px; border-radius: 6px; }
QProgressBar { background: #151517; border: 1px solid #3a3a40; border-radius: 3px; text-align: center; height: 16px; }
QProgressBar::chunk { background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #3d9bff, stop:1 #7c5cff); border-radius: 2px; }
QCheckBox::indicator, QRadioButton::indicator { width: 14px; height: 14px; }
QCheckBox::indicator:unchecked { border: 1px solid #55555e; background: #151517; border-radius: 3px; }
QCheckBox::indicator:checked { border: 1px solid #3d9bff; background: #3d9bff; border-radius: 3px; image: none; }
QGroupBox { border: 1px solid #33333a; border-radius: 5px; margin-top: 12px; padding-top: 6px; }
QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; color: #8c8c96; }
QToolTip { background: #2b2b30; color: #e6e6ea; border: 1px solid #44444c; padding: 4px; }
QStatusBar { background: #1b1b1d; color: #8c8c96; }
QSplitter::handle { background: #1b1b1d; }
#workspaceBar QToolButton { color: #8c8c96; padding: 5px 12px; font-weight: 600; border-radius: 0; }
#workspaceBar QToolButton:checked { color: #ffffff; background: transparent; border: none; border-bottom: 2px solid #3d9bff; }
#panelHeader { background: #1b1b1d; }
#timecode { color: #5ab4ff; font-family: "Consolas","DejaVu Sans Mono",monospace; font-size: 13pt; font-weight: 600; }
#monitorBar { background: #232326; }
)");
}

void apply() {
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, panel);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, QColor(0x1f, 0x1f, 0x22));
    p.setColor(QPalette::AlternateBase, panel2);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, panel2);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, panel2);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x66, 0x66, 0x6e));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x66, 0x66, 0x6e));
    p.setColor(QPalette::Link, accent);
    QApplication::setPalette(p);
    QFont f("Segoe UI");
    f.setStyleHint(QFont::SansSerif);
    f.setPointSizeF(9);
    QApplication::setFont(f);
    qApp->setStyleSheet(styleSheet());
}

// ------------------------------------------------------------------ icons, drawn on a 24×24 grid
static void draw(QPainter &p, const QString &n, const QColor &c) {
    QPen pen(c, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    auto fill = [&] { p.setBrush(c); };
    QPainterPath path;
    if (n == "select") {
        path.moveTo(6, 3); path.lineTo(6, 19); path.lineTo(10, 15); path.lineTo(13, 21); path.lineTo(15.5, 20);
        path.lineTo(12.5, 14); path.lineTo(18, 14); path.closeSubpath();
        fill(); p.drawPath(path);
    } else if (n == "track_select") {
        p.drawLine(QPointF(4, 6), QPointF(20, 6)); p.drawLine(QPointF(4, 12), QPointF(20, 12)); p.drawLine(QPointF(4, 18), QPointF(20, 18));
        path.moveTo(9, 3); path.lineTo(15, 6); path.lineTo(9, 9); path.closeSubpath(); fill(); p.drawPath(path);
    } else if (n == "ripple") {
        p.drawLine(QPointF(12, 4), QPointF(12, 20));
        path.moveTo(5, 8); path.lineTo(10, 12); path.lineTo(5, 16); p.drawPath(path);
        p.drawLine(QPointF(15, 7), QPointF(15, 17)); p.drawLine(QPointF(15, 12), QPointF(20, 12));
    } else if (n == "roll") {
        p.drawLine(QPointF(10, 4), QPointF(10, 20)); p.drawLine(QPointF(14, 4), QPointF(14, 20));
        p.drawLine(QPointF(3, 12), QPointF(7, 12)); p.drawLine(QPointF(17, 12), QPointF(21, 12));
        p.drawLine(QPointF(3, 12), QPointF(5, 10)); p.drawLine(QPointF(3, 12), QPointF(5, 14));
        p.drawLine(QPointF(21, 12), QPointF(19, 10)); p.drawLine(QPointF(21, 12), QPointF(19, 14));
    } else if (n == "rate") {
        p.drawRect(QRectF(4, 7, 16, 10));
        p.drawLine(QPointF(8, 12), QPointF(16, 12)); p.drawLine(QPointF(8, 12), QPointF(10, 10)); p.drawLine(QPointF(8, 12), QPointF(10, 14));
        p.drawLine(QPointF(16, 12), QPointF(14, 10)); p.drawLine(QPointF(16, 12), QPointF(14, 14));
    } else if (n == "razor") {
        path.moveTo(5, 19); path.lineTo(16, 8); path.lineTo(19, 5); path.lineTo(20, 9); path.lineTo(9, 20); path.closeSubpath();
        p.drawPath(path); p.drawLine(QPointF(4, 20), QPointF(7, 17));
    } else if (n == "slip") {
        p.drawRect(QRectF(7, 6, 10, 12));
        p.drawLine(QPointF(2, 12), QPointF(5, 12)); p.drawLine(QPointF(19, 12), QPointF(22, 12));
        p.drawLine(QPointF(9, 10), QPointF(15, 10)); p.drawLine(QPointF(9, 14), QPointF(15, 14));
    } else if (n == "slide") {
        p.drawRect(QRectF(8, 7, 8, 10));
        p.drawLine(QPointF(2, 12), QPointF(6, 12)); p.drawLine(QPointF(18, 12), QPointF(22, 12));
        p.drawLine(QPointF(2, 12), QPointF(4, 10)); p.drawLine(QPointF(22, 12), QPointF(20, 10));
    } else if (n == "pen") {
        path.moveTo(12, 3); path.lineTo(18, 13); path.lineTo(12, 21); path.lineTo(6, 13); path.closeSubpath();
        p.drawPath(path); p.drawEllipse(QPointF(12, 13), 1.6, 1.6);
    } else if (n == "hand") {
        path.moveTo(7, 13); path.lineTo(7, 7); path.moveTo(10, 12); path.lineTo(10, 5); path.moveTo(13, 12); path.lineTo(13, 5);
        path.moveTo(16, 12); path.lineTo(16, 7); path.moveTo(7, 13); path.cubicTo(7, 20, 9, 21, 12, 21); path.cubicTo(16, 21, 18, 18, 18, 14);
        path.lineTo(18, 10); path.moveTo(16, 12); path.lineTo(18, 10); path.moveTo(7, 13); path.lineTo(4, 11);
        p.drawPath(path);
    } else if (n == "zoom") {
        p.drawEllipse(QPointF(10, 10), 6, 6); p.drawLine(QPointF(14.5, 14.5), QPointF(20, 20));
        p.drawLine(QPointF(7, 10), QPointF(13, 10)); p.drawLine(QPointF(10, 7), QPointF(10, 13));
    } else if (n == "type") {
        p.drawLine(QPointF(5, 5), QPointF(19, 5)); p.drawLine(QPointF(12, 5), QPointF(12, 20)); p.drawLine(QPointF(9, 20), QPointF(15, 20));
        p.drawLine(QPointF(5, 5), QPointF(5, 7)); p.drawLine(QPointF(19, 5), QPointF(19, 7));
    } else if (n == "play") {
        path.moveTo(7, 4); path.lineTo(19, 12); path.lineTo(7, 20); path.closeSubpath(); fill(); p.drawPath(path);
    } else if (n == "pause") {
        fill(); p.drawRoundedRect(QRectF(6, 5, 4, 14), 1, 1); p.drawRoundedRect(QRectF(14, 5, 4, 14), 1, 1);
    } else if (n == "stop") {
        fill(); p.drawRoundedRect(QRectF(6, 6, 12, 12), 1.5, 1.5);
    } else if (n == "step_back" || n == "step_fwd") {
        bool f = n == "step_fwd";
        p.save();
        if (!f) { p.translate(24, 0); p.scale(-1, 1); }
        path.moveTo(6, 6); path.lineTo(15, 12); path.lineTo(6, 18); path.closeSubpath(); p.setBrush(c); p.drawPath(path);
        p.drawLine(QPointF(18, 6), QPointF(18, 18));
        p.restore();
    } else if (n == "go_in" || n == "go_out") {
        bool out = n == "go_out";
        p.save();
        if (out) { p.translate(24, 0); p.scale(-1, 1); }
        p.drawLine(QPointF(5, 5), QPointF(5, 19)); p.drawLine(QPointF(5, 5), QPointF(8, 5)); p.drawLine(QPointF(5, 19), QPointF(8, 19));
        path.moveTo(19, 7); path.lineTo(10, 12); path.lineTo(19, 17); path.closeSubpath(); p.setBrush(c); p.drawPath(path);
        p.restore();
    } else if (n == "mark_in" || n == "mark_out") {
        bool out = n == "mark_out";
        p.save();
        if (out) { p.translate(24, 0); p.scale(-1, 1); }
        p.drawLine(QPointF(9, 4), QPointF(9, 20)); p.drawLine(QPointF(9, 4), QPointF(15, 4)); p.drawLine(QPointF(9, 20), QPointF(15, 20));
        p.restore();
    } else if (n == "marker") {
        path.moveTo(7, 4); path.lineTo(17, 4); path.lineTo(17, 15); path.lineTo(12, 20); path.lineTo(7, 15); path.closeSubpath();
        p.drawPath(path);
    } else if (n == "insert") {
        p.drawRect(QRectF(3, 8, 6, 9)); p.drawRect(QRectF(15, 8, 6, 9));
        p.drawLine(QPointF(12, 3), QPointF(12, 14)); p.drawLine(QPointF(12, 14), QPointF(9.5, 11.5)); p.drawLine(QPointF(12, 14), QPointF(14.5, 11.5));
    } else if (n == "overwrite") {
        p.drawRect(QRectF(4, 11, 16, 8));
        p.drawLine(QPointF(12, 3), QPointF(12, 14)); p.drawLine(QPointF(12, 14), QPointF(9.5, 11.5)); p.drawLine(QPointF(12, 14), QPointF(14.5, 11.5));
    } else if (n == "lift") {
        p.drawRect(QRectF(4, 13, 16, 7));
        p.drawLine(QPointF(12, 15), QPointF(12, 3)); p.drawLine(QPointF(12, 3), QPointF(9.5, 5.5)); p.drawLine(QPointF(12, 3), QPointF(14.5, 5.5));
    } else if (n == "extract") {
        p.drawRect(QRectF(3, 13, 6, 7)); p.drawRect(QRectF(15, 13, 6, 7));
        p.drawLine(QPointF(12, 15), QPointF(12, 3)); p.drawLine(QPointF(12, 3), QPointF(9.5, 5.5)); p.drawLine(QPointF(12, 3), QPointF(14.5, 5.5));
    } else if (n == "camera") {
        p.drawRoundedRect(QRectF(3, 7, 18, 12), 2, 2); p.drawEllipse(QPointF(12, 13), 3.5, 3.5); p.drawLine(QPointF(8, 7), QPointF(10, 4.5));
        p.drawLine(QPointF(10, 4.5), QPointF(14, 4.5)); p.drawLine(QPointF(14, 4.5), QPointF(16, 7));
    } else if (n == "undo" || n == "redo") {
        p.save();
        if (n == "redo") { p.translate(24, 0); p.scale(-1, 1); }
        path.moveTo(9, 6); path.lineTo(4, 10); path.lineTo(9, 14); p.drawPath(path);
        QPainterPath arc; arc.moveTo(4, 10); arc.lineTo(14, 10); arc.cubicTo(18, 10, 20, 13, 20, 15.5); arc.cubicTo(20, 18, 18, 20, 15, 20); arc.lineTo(11, 20);
        p.drawPath(arc);
        p.restore();
    } else if (n == "lock") {
        p.drawRoundedRect(QRectF(6, 11, 12, 9), 1.5, 1.5); path.moveTo(8.5, 11); path.lineTo(8.5, 8); path.cubicTo(8.5, 3.5, 15.5, 3.5, 15.5, 8); path.lineTo(15.5, 11);
        p.drawPath(path);
    } else if (n == "unlock") {
        p.drawRoundedRect(QRectF(6, 11, 12, 9), 1.5, 1.5); path.moveTo(8.5, 11); path.lineTo(8.5, 8); path.cubicTo(8.5, 3.5, 15.5, 3.5, 15.5, 7);
        p.drawPath(path);
    } else if (n == "eye") {
        path.moveTo(2.5, 12); path.cubicTo(6, 5.5, 18, 5.5, 21.5, 12); path.cubicTo(18, 18.5, 6, 18.5, 2.5, 12); p.drawPath(path);
        fill(); p.drawEllipse(QPointF(12, 12), 2.8, 2.8);
    } else if (n == "eye_off") {
        path.moveTo(2.5, 12); path.cubicTo(6, 5.5, 18, 5.5, 21.5, 12); path.cubicTo(18, 18.5, 6, 18.5, 2.5, 12); p.drawPath(path);
        p.drawLine(QPointF(4, 20), QPointF(20, 4));
    } else if (n == "speaker" || n == "mute") {
        path.moveTo(4, 9); path.lineTo(8, 9); path.lineTo(13, 5); path.lineTo(13, 19); path.lineTo(8, 15); path.lineTo(4, 15); path.closeSubpath();
        p.drawPath(path);
        if (n == "speaker") {
            QPainterPath w; w.moveTo(16, 9); w.cubicTo(18, 10.5, 18, 13.5, 16, 15); w.moveTo(18.5, 6.5); w.cubicTo(22, 9.5, 22, 14.5, 18.5, 17.5); p.drawPath(w);
        } else {
            p.drawLine(QPointF(16, 9), QPointF(21, 15)); p.drawLine(QPointF(21, 9), QPointF(16, 15));
        }
    } else if (n == "magnet") {
        path.moveTo(6, 4); path.lineTo(6, 12); path.cubicTo(6, 21, 18, 21, 18, 12); path.lineTo(18, 4); path.lineTo(14, 4); path.lineTo(14, 12);
        path.cubicTo(14, 15.5, 10, 15.5, 10, 12); path.lineTo(10, 4); path.closeSubpath(); p.drawPath(path);
        p.drawLine(QPointF(6, 8), QPointF(10, 8)); p.drawLine(QPointF(14, 8), QPointF(18, 8));
    } else if (n == "link") {
        p.drawRoundedRect(QRectF(3, 9, 10, 6), 3, 3); p.drawRoundedRect(QRectF(11, 9, 10, 6), 3, 3);
    } else if (n == "plus" || n == "new") {
        p.drawLine(QPointF(12, 5), QPointF(12, 19)); p.drawLine(QPointF(5, 12), QPointF(19, 12));
    } else if (n == "folder" || n == "bin") {
        path.moveTo(3, 7); path.lineTo(9, 7); path.lineTo(11, 9); path.lineTo(21, 9); path.lineTo(21, 19); path.lineTo(3, 19); path.closeSubpath();
        p.drawPath(path);
    } else if (n == "import") {
        p.drawLine(QPointF(12, 3), QPointF(12, 14)); p.drawLine(QPointF(12, 14), QPointF(8, 10)); p.drawLine(QPointF(12, 14), QPointF(16, 10));
        path.moveTo(4, 13); path.lineTo(4, 20); path.lineTo(20, 20); path.lineTo(20, 13); p.drawPath(path);
    } else if (n == "export") {
        p.drawLine(QPointF(12, 14), QPointF(12, 3)); p.drawLine(QPointF(12, 3), QPointF(8, 7)); p.drawLine(QPointF(12, 3), QPointF(16, 7));
        path.moveTo(4, 13); path.lineTo(4, 20); path.lineTo(20, 20); path.lineTo(20, 13); p.drawPath(path);
    } else if (n == "list") {
        for (int y : {6, 12, 18}) { p.drawLine(QPointF(9, y), QPointF(20, y)); p.drawPoint(QPointF(5, y)); }
    } else if (n == "grid") {
        p.drawRect(QRectF(4, 4, 7, 7)); p.drawRect(QRectF(13, 4, 7, 7)); p.drawRect(QRectF(4, 13, 7, 7)); p.drawRect(QRectF(13, 13, 7, 7));
    } else if (n == "search") {
        p.drawEllipse(QPointF(10.5, 10.5), 6, 6); p.drawLine(QPointF(15, 15), QPointF(20, 20));
    } else if (n == "ai" || n == "sparkle") {
        auto star = [&](double cx, double cy, double r) {
            QPainterPath s; s.moveTo(cx, cy - r); s.quadTo(cx, cy, cx + r, cy); s.quadTo(cx, cy, cx, cy + r); s.quadTo(cx, cy, cx - r, cy);
            s.quadTo(cx, cy, cx, cy - r); p.setBrush(c); p.drawPath(s);
        };
        star(10, 13, 7.5); star(18, 6, 3.5);
    } else if (n == "music") {
        p.drawLine(QPointF(9, 17), QPointF(9, 5)); p.drawLine(QPointF(9, 5), QPointF(19, 3)); p.drawLine(QPointF(19, 3), QPointF(19, 15));
        fill(); p.drawEllipse(QPointF(6.5, 17.5), 2.8, 2.3); p.drawEllipse(QPointF(16.5, 15.5), 2.8, 2.3);
    } else if (n == "fx") {
        QFont f("Segoe UI"); f.setPixelSize(13); f.setItalic(true); f.setBold(true); p.setFont(f); p.drawText(QRectF(0, 0, 24, 24), Qt::AlignCenter, "fx");
    } else if (n == "wrench" || n == "settings") {
        p.drawEllipse(QPointF(12, 12), 3, 3);
        for (int k = 0; k < 8; ++k) {
            double a = k * M_PI / 4;
            p.drawLine(QPointF(12 + 6 * std::cos(a), 12 + 6 * std::sin(a)), QPointF(12 + 8.5 * std::cos(a), 12 + 8.5 * std::sin(a)));
        }
        p.drawEllipse(QPointF(12, 12), 6, 6);
    } else if (n == "trash") {
        p.drawLine(QPointF(4, 6), QPointF(20, 6)); p.drawLine(QPointF(9, 6), QPointF(10, 3.5)); p.drawLine(QPointF(10, 3.5), QPointF(14, 3.5));
        p.drawLine(QPointF(14, 3.5), QPointF(15, 6)); path.moveTo(6, 6); path.lineTo(7, 20); path.lineTo(17, 20); path.lineTo(18, 6); p.drawPath(path);
    } else if (n == "stopwatch") {
        p.drawEllipse(QPointF(12, 13.5), 7, 7); p.drawLine(QPointF(12, 13.5), QPointF(12, 9)); p.drawLine(QPointF(10, 3.5), QPointF(14, 3.5));
        p.drawLine(QPointF(12, 3.5), QPointF(12, 6.5));
    } else if (n == "key") {
        path.moveTo(12, 5); path.lineTo(19, 12); path.lineTo(12, 19); path.lineTo(5, 12); path.closeSubpath(); fill(); p.drawPath(path);
    } else if (n == "prev_key" || n == "next_key") {
        p.save(); if (n == "next_key") { p.translate(24, 0); p.scale(-1, 1); }
        path.moveTo(15, 6); path.lineTo(8, 12); path.lineTo(15, 18); path.closeSubpath(); fill(); p.drawPath(path); p.restore();
    } else if (n == "reset") {
        path.moveTo(19, 12); path.cubicTo(19, 16, 16, 19, 12, 19); path.cubicTo(8, 19, 5, 16, 5, 12); path.cubicTo(5, 8, 8, 5, 12, 5); path.lineTo(16, 5);
        p.drawPath(path); p.drawLine(QPointF(16, 5), QPointF(13.5, 2.5)); p.drawLine(QPointF(16, 5), QPointF(13.5, 7.5));
    } else if (n == "loop") {
        path.moveTo(5, 12); path.cubicTo(5, 7, 8, 6, 12, 6); path.lineTo(18, 6); path.moveTo(19, 12); path.cubicTo(19, 17, 16, 18, 12, 18); path.lineTo(6, 18);
        p.drawPath(path); p.drawLine(QPointF(18, 6), QPointF(15.5, 3.5)); p.drawLine(QPointF(18, 6), QPointF(15.5, 8.5));
        p.drawLine(QPointF(6, 18), QPointF(8.5, 15.5)); p.drawLine(QPointF(6, 18), QPointF(8.5, 20.5));
    } else if (n == "help") {
        p.drawEllipse(QPointF(12, 12), 9, 9); path.moveTo(9.5, 9.5); path.cubicTo(9.5, 6, 14.5, 6, 14.5, 9.5); path.cubicTo(14.5, 12, 12, 11.5, 12, 14.5);
        p.drawPath(path); fill(); p.drawEllipse(QPointF(12, 17.5), 1, 1);
    } else if (n == "film") {
        p.drawRoundedRect(QRectF(4, 3, 16, 18), 2, 2); p.drawLine(QPointF(8, 3), QPointF(8, 21)); p.drawLine(QPointF(16, 3), QPointF(16, 21));
        for (int y : {7, 12, 17}) { p.drawLine(QPointF(4, y), QPointF(8, y)); p.drawLine(QPointF(16, y), QPointF(20, y)); }
    } else if (n == "image") {
        p.drawRoundedRect(QRectF(3, 5, 18, 14), 2, 2); path.moveTo(5, 17); path.lineTo(10, 11); path.lineTo(13, 14); path.lineTo(16, 10); path.lineTo(19, 17);
        p.drawPath(path); p.drawEllipse(QPointF(8, 9), 1.3, 1.3);
    } else if (n == "sequence") {
        p.drawRoundedRect(QRectF(3, 5, 18, 14), 2, 2); p.drawLine(QPointF(3, 10), QPointF(21, 10)); p.drawLine(QPointF(3, 14), QPointF(21, 14));
        p.drawLine(QPointF(9, 5), QPointF(9, 10)); p.drawLine(QPointF(15, 10), QPointF(15, 14)); p.drawLine(QPointF(11, 14), QPointF(11, 19));
    } else if (n == "wave") {
        for (int k = 0; k < 9; ++k) { double h = 3 + 6 * std::abs(std::sin(k * 1.3)); p.drawLine(QPointF(4 + k * 2, 12 - h / 2), QPointF(4 + k * 2, 12 + h / 2)); }
    } else if (n == "close") {
        p.drawLine(QPointF(6, 6), QPointF(18, 18)); p.drawLine(QPointF(18, 6), QPointF(6, 18));
    } else if (n == "chevron_down") {
        path.moveTo(7, 10); path.lineTo(12, 15); path.lineTo(17, 10); p.drawPath(path);
    } else if (n == "chevron_right") {
        path.moveTo(10, 7); path.lineTo(15, 12); path.lineTo(10, 17); p.drawPath(path);
    } else if (n == "fullscreen") {
        p.drawLine(QPointF(4, 9), QPointF(4, 4)); p.drawLine(QPointF(4, 4), QPointF(9, 4)); p.drawLine(QPointF(15, 4), QPointF(20, 4)); p.drawLine(QPointF(20, 4), QPointF(20, 9));
        p.drawLine(QPointF(4, 15), QPointF(4, 20)); p.drawLine(QPointF(4, 20), QPointF(9, 20)); p.drawLine(QPointF(15, 20), QPointF(20, 20)); p.drawLine(QPointF(20, 20), QPointF(20, 15));
    } else if (n == "mic") {
        p.drawRoundedRect(QRectF(9, 3, 6, 11), 3, 3); path.moveTo(6, 11); path.cubicTo(6, 18, 18, 18, 18, 11); p.drawPath(path);
        p.drawLine(QPointF(12, 17), QPointF(12, 21));
    } else if (n == "captions") {
        p.drawRoundedRect(QRectF(3, 5, 18, 14), 2, 2); p.drawLine(QPointF(6, 12), QPointF(11, 12)); p.drawLine(QPointF(13, 12), QPointF(18, 12));
        p.drawLine(QPointF(6, 15.5), QPointF(15, 15.5));
    } else {
        p.drawEllipse(QPointF(12, 12), 6, 6);
    }
}

QIcon icon(const QString &name, QColor color, int size) {
    static QHash<QString, QIcon> cache;
    QString key = name + color.name(QColor::HexArgb) + QString::number(size);
    auto it = cache.find(key);
    if (it != cache.end()) return *it;
    QIcon ic;
    for (int scale : {1, 2}) {
        QPixmap pm(size * scale, size * scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(size * scale / 24.0, size * scale / 24.0);
        draw(p, name, color);
        p.end();
        pm.setDevicePixelRatio(scale);
        ic.addPixmap(pm, QIcon::Normal);
        QPixmap dis(pm.size());
        dis.fill(Qt::transparent);
        QPainter q(&dis);
        q.setOpacity(0.35);
        q.drawPixmap(0, 0, pm);
        q.end();
        dis.setDevicePixelRatio(scale);
        ic.addPixmap(dis, QIcon::Disabled);
    }
    cache.insert(key, ic);
    return ic;
}

}  // namespace mj::theme
