// Dialogs: export, sequence settings, speed/duration, automatic videoclip, AI shots and AI sound.
#pragma once
#include "Doc.h"
#include "engine/Package.h"
#include <QDialog>
#include <QListWidget>
#include <atomic>

class QComboBox;
class QLineEdit;
class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QProgressBar;
class QLabel;
class QPushButton;
class QTableWidget;
class QPlainTextEdit;

namespace mj {

class AiJob;

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(Doc *doc, QWidget *parent = nullptr, bool stillFrame = false);

private:
    void start();
    void updateName();
    Doc *doc_;
    QComboBox *preset_, *range_, *size_;
    QLineEdit *out_;
    QSpinBox *quality_;
    QCheckBox *video_, *audio_;
    QProgressBar *bar_;
    QLabel *info_;
    QPushButton *go_, *cancel_;
    std::atomic<bool> stop_{false};
    bool running_ = false;
};

class SequenceDialog : public QDialog {
    Q_OBJECT
public:
    SequenceDialog(QWidget *parent, const Sequence *existing = nullptr);
    void applyTo(Sequence &s) const;

private:
    QLineEdit *name_;
    QComboBox *preset_, *rate_;
    QSpinBox *w_, *h_;
    QComboBox *fps_;
};

class SpeedDialog : public QDialog {
    Q_OBJECT
public:
    SpeedDialog(QWidget *parent, double speed, bool reverse, long long duration, double fps);
    double speed() const;
    bool reverse() const;
    bool ripple() const;

private:
    QDoubleSpinBox *speed_;
    QCheckBox *reverse_, *ripple_;
};

// Videoclip from a song and several scenes (free choice), or from an imported package.
class VideoclipDialog : public QDialog {
    Q_OBJECT
public:
    VideoclipDialog(Doc *doc, QWidget *parent = nullptr, const QString &packageBin = QString());

private:
    void build();
    Doc *doc_;
    QString package_;
    QComboBox *song_, *pace_, *order_;
    QListWidget *scenes_;
    QCheckBox *adaptive_, *transitions_, *zoom_, *flash_, *kenBurns_;
    QLineEdit *name_;
    QProgressBar *bar_;
    QLabel *info_;
    QPushButton *go_;
};

// Turns photos (with their prompts) into AI video shots, then puts them in the project (and in the videoclip).
class AiShotsDialog : public QDialog {
    Q_OBJECT
public:
    // autoStart: begins generating as soon as it opens (the one-click "videoclip con IA" after importing a package).
    // lipsOnly: skips the shots and only syncs the singing clips of the package videoclips with the song's voice.
    AiShotsDialog(Doc *doc, const QStringList &mediaIds, QWidget *parent = nullptr, bool autoStart = false, bool lipsOnly = false);

private:
    void run();
    void runLips();  // second phase: lips of the singing clips follow the vocals of the song
    void failed(const QString &m);
    Doc *doc_;
    QStringList ids_;
    QTableWidget *table_;
    QComboBox *profile_;
    QLineEdit *style_;
    QCheckBox *replace_, *lips_;
    bool lipsOnly_ = false;
    QProgressBar *bar_;
    QLabel *info_;
    QPushButton *go_, *close_;
    AiJob *job_ = nullptr;
};

// Sound for a video with MMAudio.
class AiSoundDialog : public QDialog {
    Q_OBJECT
public:
    AiSoundDialog(Doc *doc, const QString &mediaId, const QString &clipId, QWidget *parent = nullptr);

private:
    void run();
    Doc *doc_;
    QString media_, clip_;
    QPlainTextEdit *prompt_;
    QLineEdit *negative_;
    QProgressBar *bar_;
    QLabel *info_;
    QPushButton *go_;
    AiJob *job_ = nullptr;
};

}  // namespace mj
