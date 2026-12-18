// Runs the AI (the Python worker that drives ComfyUI, Wan, MMAudio…) in its own process and reports progress.
// Each job is a separate process: when it ends, Windows gives all the VRAM back.
#pragma once
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>

namespace mj {

namespace ai {
QString appAiDir();             // <app>/ai: the Python package shipped with Montaje
QString home();                 // where runtime\ia, models and data live (setting, or an existing Montaje install)
void setHome(const QString &dir);
QString python();               // the AI environment's interpreter ("" when not installed)
bool installed();
QStringList candidateHomes();   // existing installs found on this computer
void openInstaller(bool soundOnly = false);  // opens a console running the installer script
QString outputDir();            // where generated files go
}

class AiJob : public QObject {
    Q_OBJECT
public:
    explicit AiJob(QObject *parent = nullptr);
    ~AiJob() override;
    // module: "worker" (tasks like video_photo, sound, lipsync) or "cli" (shots).
    void start(const QString &module, const QString &task, const QJsonObject &job);
    void cancel();
    bool running() const { return proc_ && proc_->state() != QProcess::NotRunning; }
    QString log() const { return log_; }

signals:
    void progress(double value, const QString &message);
    void finished(const QJsonObject &result);
    void failed(const QString &message);

private:
    QProcess *proc_ = nullptr;
    QString jobPath_, log_, error_;
    QJsonObject result_;
    bool done_ = false, cancelled_ = false;
    QByteArray buffer_;
};

}  // namespace mj
