// The editor window: Premiere-style workspace with Project, Source, Program, Timeline, Tools, Effect Controls,
// Effects, Audio Mixer, meters and the AI studio, all dockable; menus and keyboard shortcuts.
#pragma once
#include "Doc.h"
#include "Timeline.h"
#include <QMainWindow>
#include <QTimer>

class QDockWidget;
class QActionGroup;
class QLabel;

namespace mj {

class Player;
class Monitor;
class ProjectPanel;
class EffectControls;
class EffectsPanel;
class Mixer;
class Meter;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    void openFile(const QString &path);

protected:
    void closeEvent(QCloseEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    void buildDocks();
    void buildMenus();
    void buildToolbar();
    void workspace(const QString &name);
    QAction *act(QMenu *m, const QString &text, const QString &shortcut, const std::function<void()> &fn, const QString &icon = {});
    void status(const QString &msg);
    void updateTitle();
    void refreshProgram();
    void showSource(const QString &mediaId);
    // actions
    void newProject();
    void openProject();
    bool save(bool as = false);
    bool maybeSave();
    void importMedia(const QStringList &files = {}, const QString &bin = {});
    void importPackage();
    void exportMedia(bool still = false);
    void newSequence();
    void sequenceSettings();
    void handle(const QString &action);
    void togglePlay(bool source = false);
    void shuttle(int dir);
    void step(long long d);
    void goToEdit(int dir);
    void markIn(bool source);
    void markOut(bool source);
    void sourceEdit(bool insert);
    void liftExtract(bool extract);
    void deleteSelection(bool ripple);
    void copySelection(bool cut);
    void paste(bool insert);
    void addMarker();
    void setTool(Tool t);
    void autosave();
    void openHelp();
    void shortcutsHelp();
    void aiMenuAnimate(const QStringList &ids = {});
    void makeAiVideoclip(const QString &packageBin);
    void aiSoundFor(const QString &mediaId, const QString &clipId);

    Doc *doc_;
    Player *program_, *source_;
    Monitor *programMon_, *sourceMon_;
    Timeline *timeline_;
    ProjectPanel *project_;
    EffectControls *controls_;
    EffectsPanel *effects_;
    Mixer *mixer_;
    Meter *meter_;
    QWidget *aiPanel_;
    std::map<QString, QDockWidget *> docks_;
    QActionGroup *tools_;
    std::map<Tool, QAction *> toolActions_;
    QAction *undo_, *redo_;
    QMenu *recent_;
    QTimer refresh_, meters_, autosave_;
    QString sourceMedia_;
    ProjectP sourceProject_;
    long long sourceFrame_ = 0;
    QJsonObject clipboard_;
    int shuttleSpeed_ = 0;
    bool loop_ = false;
    QLabel *statusLabel_;
};

}  // namespace mj
