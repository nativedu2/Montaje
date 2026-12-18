// The open document: project, undo history (whole-project snapshots), selection and playhead.
#pragma once
#include "core/Model.h"
#include <QObject>
#include <QSet>
#include <functional>

namespace mj {

class Doc : public QObject {
    Q_OBJECT
public:
    explicit Doc(QObject *parent = nullptr);
    ProjectP project() const { return project_; }
    SequenceP seq() const { return project_->sequence(); }
    QString path() const { return path_; }
    bool dirty() const { return dirty_; }
    quint64 version() const { return version_; }

    // Runs `fn` as one undoable step. Exceptions (EditError and others) roll back and are rethrown.
    void edit(const QString &name, const std::function<void()> &fn);
    // Same, but for continuous gestures (dragging a slider): consecutive calls with the same key merge.
    void editMerge(const QString &key, const QString &name, const std::function<void()> &fn);
    void endMerge() { mergeKey_.clear(); }
    // Live gestures (dragging clips, trimming): every update starts again from the state at begin, so the result
    // is always "begin + total change"; end() keeps it as one undo step, cancel() puts everything back.
    void beginGesture(const QString &name);
    bool gestureActive() const { return !gestureName_.isEmpty(); }
    void updateGesture(const std::function<void()> &fn);  // exceptions leave the state at begin and are rethrown
    void endGesture();
    void cancelGesture();
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    QString undoName() const { return undo_.empty() ? QString() : undo_.back().first; }
    QString redoName() const { return redo_.empty() ? QString() : redo_.back().first; }
    void undo();
    void redo();

    void newProject();
    void open(const QString &path);  // throws
    void save(const QString &path);  // throws
    void setActiveSequence(const QString &id);
    void touch();  // something changed outside edit() (e.g. playhead stored in the sequence)

    long long playhead() const { return playhead_; }
    void setPlayhead(long long f);
    QSet<QString> selection() const { return selection_; }
    void setSelection(const QSet<QString> &ids);
    QString selectedEffect() const { return selEffect_; }
    void setSelectedEffect(const QString &id) { selEffect_ = id; }
    QString selectedMedia() const { return selMedia_; }
    void setSelectedMedia(const QString &id);
    QString selectedTransition() const { return selTransition_; }
    void setSelectedTransition(const QString &id);

signals:
    void changed();             // project content changed
    void sequenceSwitched();
    void playheadMoved(long long frame);
    void selectionChanged();
    void mediaSelected(const QString &id);
    void dirtyChanged(bool);
    void undoChanged();

private:
    void restore(const QJsonObject &o);
    void setDirty(bool d);
    ProjectP project_;
    QString gestureName_;
    QJsonObject gestureStart_;
    bool gestureChanged_ = false;
    QString path_, mergeKey_, selEffect_, selMedia_, selTransition_;
    std::vector<std::pair<QString, QJsonObject>> undo_, redo_;
    bool dirty_ = false;
    quint64 version_ = 1;
    long long playhead_ = 0;
    QSet<QString> selection_;
};

QString timecode(long long frame, double fps, bool dropMs = false);
long long parseTimecode(const QString &s, double fps, bool *ok = nullptr);

}  // namespace mj
