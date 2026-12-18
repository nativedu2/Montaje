#include "AiBridge.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

namespace mj {
namespace ai {

QString appAiDir() { return QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("ai"); }

static QString pythonIn(const QString &home) {
#ifdef _WIN32
    QString p = home + "/runtime/ia/Scripts/python.exe";
#else
    QString p = home + "/runtime/ia/bin/python";
#endif
    return QFile::exists(p) ? p : QString();
}

QStringList candidateHomes() {
    QStringList out;
    QStringList tries{QCoreApplication::applicationDirPath()};
#ifdef _WIN32
    QString local = qEnvironmentVariable("LOCALAPPDATA");
    tries << local + "/Programs/Montaje" << local + "/Montaje";
#else
    tries << QDir::homePath() + "/.local/share/Montaje" << QDir::homePath() + "/Montaje";
#endif
    for (auto &t : tries)
        if (!pythonIn(t).isEmpty() && !out.contains(QDir(t).absolutePath())) out << QDir(t).absolutePath();
    return out;
}

QString home() {
    QSettings s;
    QString h = s.value("ai/home").toString();
    if (!h.isEmpty() && QDir(h).exists()) return h;
    auto c = candidateHomes();
    return c.isEmpty() ? QCoreApplication::applicationDirPath() : c.first();
}

void setHome(const QString &dir) { QSettings().setValue("ai/home", dir); }
QString python() { return pythonIn(home()); }
bool installed() { return !python().isEmpty(); }

QString outputDir() {
    QString d = home() + "/data/ia";
    QDir().mkpath(d);
    return d;
}

void openInstaller(bool soundOnly) {
    QString script = appAiDir() + (soundOnly ? "/instalar_sonido_ia.ps1" : "/install_ia.ps1");
#ifdef _WIN32
    QString ps = qEnvironmentVariable("SystemRoot", "C:\\Windows") + "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    QStringList args{"/c", "start", "Montaje IA", ps, "-NoProfile", "-ExecutionPolicy", "Bypass", "-NoExit", "-File",
                     QDir::toNativeSeparators(script), "-DataRoot", QDir::toNativeSeparators(home())};
    if (!soundOnly) args << "-SinVoces";  // video only: the song is the audio, no voices are made
    QProcess::startDetached("cmd", args, appAiDir());
#else
    QProcess::startDetached("x-terminal-emulator", {"-e", "pwsh", "-File", script, "-DataRoot", home()}, appAiDir());
#endif
}

}  // namespace ai

AiJob::AiJob(QObject *parent) : QObject(parent) {}

AiJob::~AiJob() {
    if (running()) {
        proc_->kill();
        proc_->waitForFinished(3000);
    }
    if (!jobPath_.isEmpty()) QFile::remove(jobPath_);
}

void AiJob::start(const QString &module, const QString &task, const QJsonObject &job) {
    QString py = ai::python();
    if (py.isEmpty()) {
        emit failed("El Estudio IA no está instalado. Ve a IA → Instalar o reparar la IA.");
        return;
    }
    QString home = ai::home();
    QString tmp = home + "/data/tmp";
    QDir().mkpath(tmp);
    jobPath_ = tmp + "/job_" + QUuid::createUuid().toString(QUuid::Id128).left(12) + ".json";
    QFile f(jobPath_);
    if (!f.open(QIODevice::WriteOnly)) {
        emit failed("No se pudo escribir el trabajo de IA en " + tmp);
        return;
    }
    f.write(QJsonDocument(job).toJson(QJsonDocument::Compact));
    f.close();
    proc_ = new QProcess(this);
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONPATH", ai::appAiDir());
    env.insert("MONTAJE_HOME", home);
    env.insert("PYTHONUTF8", "1");
    env.insert("PYTHONIOENCODING", "utf-8");
    env.insert("PYTHONNOUSERSITE", "1");
    env.insert("HF_HOME", home + "/models/huggingface");
    env.insert("TEMP", tmp);
    env.insert("TMP", tmp);
    env.remove("PYTHONHOME");
    proc_->setProcessEnvironment(env);
    proc_->setWorkingDirectory(ai::appAiDir());
    proc_->setProcessChannelMode(QProcess::MergedChannels);
#ifdef _WIN32
    proc_->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= 0x08000000; });  // no console
#endif
    connect(proc_, &QProcess::readyReadStandardOutput, this, [this] {
        buffer_ += proc_->readAllStandardOutput();
        int nl;
        while ((nl = buffer_.indexOf('\n')) >= 0) {
            QByteArray line = buffer_.left(nl).trimmed();
            buffer_.remove(0, nl + 1);
            QJsonParseError e{};
            QJsonObject o = QJsonDocument::fromJson(line, &e).object();
            if (e.error != QJsonParseError::NoError || !o.contains("type")) {
                log_ += QString::fromUtf8(line) + "\n";
                continue;
            }
            QString t = o.value("type").toString();
            if (t == "progress") emit progress(o.value("value").toDouble(), o.value("message").toString());
            else if (t == "done") result_ = o.value("result").toObject(), done_ = true;
            else if (t == "error") error_ = o.value("message").toString();
        }
    });
    connect(proc_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        QFile::remove(jobPath_);
        if (cancelled_) emit failed("Cancelado");
        else if (done_) emit finished(result_);
        else if (!error_.isEmpty()) emit failed(error_);
        else {
            QStringList tail = log_.split('\n', Qt::SkipEmptyParts);
            while (tail.size() > 6) tail.removeFirst();
            emit failed(QString("El proceso de IA se cerró inesperadamente (código %1).\n%2").arg(code).arg(tail.join('\n')));
        }
    });
    connect(proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) emit failed("No se pudo arrancar Python de la IA: " + ai::python());
    });
    QString mod = module == "cli" ? "montaje.ai.cli" : "montaje.ai.worker";
    proc_->start(py, {"-s", "-m", mod, task, jobPath_});
}

void AiJob::cancel() {
    if (!running()) return;
    cancelled_ = true;
    proc_->kill();
}

}  // namespace mj
