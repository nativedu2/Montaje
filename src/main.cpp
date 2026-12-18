#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QFileInfo>
#include <QIcon>
#include <QTimer>
#include <QScreen>

int main(int argc, char **argv) {
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    QApplication::setOrganizationName("Montaje");
    QApplication::setApplicationName("Montaje");
    QApplication::setApplicationVersion("2.0.0");
    QApplication::setWindowIcon(QIcon(":/montaje.png"));
    mj::theme::apply();
    mj::MainWindow w;
    w.show();
    for (int i = 1; i < argc; ++i) {
        QString a = QString::fromLocal8Bit(argv[i]);
        if (a.endsWith(".mtj", Qt::CaseInsensitive) && QFileInfo::exists(a)) w.openFile(a);
    }
    // MONTAJE_SNAPSHOT=file.png: saves a picture of the window after a few seconds and quits (for tests).
    QString snap = qEnvironmentVariable("MONTAJE_SNAPSHOT");
    if (!snap.isEmpty()) {
        w.resize(1600, 960);
        QTimer::singleShot(qEnvironmentVariableIntValue("MONTAJE_SNAPSHOT_MS") > 0 ? qEnvironmentVariableIntValue("MONTAJE_SNAPSHOT_MS") : 4000, &w,
                           [&w, snap] {
                               w.grab().save(snap);
                               QApplication::quit();
                           });
    }
    return app.exec();
}
