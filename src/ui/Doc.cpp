#include "Doc.h"
#include <QRegularExpression>
#include <cmath>

namespace mj {

static constexpr size_t MAX_UNDO = 200;

Doc::Doc(QObject *parent) : QObject(parent) { newProject(); }

void Doc::newProject() {
    project_ = std::make_shared<Project>();
    auto s = project_->addSequence(std::make_shared<Sequence>(true));
    project_->activeSequence = s->id;
    path_.clear();
    undo_.clear();
    redo_.clear();
    selection_.clear();
    playhead_ = 0;
    ++version_;
    setDirty(false);
    emit sequenceSwitched();
    emit changed();
    emit undoChanged();
    emit selectionChanged();
}

void Doc::open(const QString &path) {
    auto p = Project::load(path);
    if (!p->sequence()) {
        auto s = p->addSequence(std::make_shared<Sequence>(true));
        p->activeSequence = s->id;
    }
    project_ = p;
    path_ = path;
    undo_.clear();
    redo_.clear();
    selection_.clear();
    playhead_ = project_->sequence()->playhead;
    ++version_;
    setDirty(false);
    emit sequenceSwitched();
    emit changed();
    emit undoChanged();
    emit selectionChanged();
    emit playheadMoved(playhead_);
}

void Doc::save(const QString &path) {
    if (auto s = seq()) s->playhead = playhead_;
    project_->save(path);
    path_ = path;
    setDirty(false);
}

void Doc::setDirty(bool d) {
    if (d != dirty_) {
        dirty_ = d;
        emit dirtyChanged(d);
    }
}

void Doc::edit(const QString &name, const std::function<void()> &fn) {
    mergeKey_.clear();
    QJsonObject before = project_->toJson();
    try {
        fn();
    } catch (...) {
        restore(before);
        throw;
    }
    undo_.push_back({name, before});
    if (undo_.size() > MAX_UNDO) undo_.erase(undo_.begin());
    redo_.clear();
    ++version_;
    setDirty(true);
    emit changed();
    emit undoChanged();
}

void Doc::editMerge(const QString &key, const QString &name, const std::function<void()> &fn) {
    if (key.isEmpty() || key != mergeKey_ || undo_.empty()) {
        edit(name, fn);
        mergeKey_ = key;
        return;
    }
    fn();  // the snapshot taken by the first step of the gesture stays the undo point
    ++version_;
    setDirty(true);
    emit changed();
}

void Doc::beginGesture(const QString &name) {
    mergeKey_.clear();
    gestureName_ = name;
    gestureStart_ = project_->toJson();
    gestureChanged_ = false;
}

void Doc::updateGesture(const std::function<void()> &fn) {
    if (gestureName_.isEmpty()) return;
    if (gestureChanged_) restore(gestureStart_);
    gestureChanged_ = true;
    try {
        fn();
    } catch (...) {
        restore(gestureStart_);
        ++version_;
        emit changed();
        throw;
    }
    ++version_;
    emit changed();
}

void Doc::endGesture() {
    if (gestureName_.isEmpty()) return;
    if (gestureChanged_ && jsonToString(gestureStart_) != jsonToString(project_->toJson())) {
        undo_.push_back({gestureName_, gestureStart_});
        if (undo_.size() > MAX_UNDO) undo_.erase(undo_.begin());
        redo_.clear();
        setDirty(true);
        emit undoChanged();
    }
    gestureName_.clear();
    gestureStart_ = {};
}

void Doc::cancelGesture() {
    if (gestureName_.isEmpty()) return;
    if (gestureChanged_) {
        restore(gestureStart_);
        emit changed();
    }
    gestureName_.clear();
    gestureStart_ = {};
}

void Doc::restore(const QJsonObject &o) {
    QString active = project_->activeSequence;
    auto p = Project::fromJson(o);
    project_ = p;
    if (!project_->sequenceById(active) && project_->sequence()) project_->activeSequence = project_->sequence()->id;
    ++version_;
}

void Doc::undo() {
    if (undo_.empty()) return;
    mergeKey_.clear();
    auto [name, snap] = undo_.back();
    undo_.pop_back();
    redo_.push_back({name, project_->toJson()});
    QString seqBefore = project_->activeSequence;
    restore(snap);
    setDirty(true);
    if (project_->activeSequence != seqBefore) emit sequenceSwitched();
    emit changed();
    emit undoChanged();
    setSelection({});
}

void Doc::redo() {
    if (redo_.empty()) return;
    mergeKey_.clear();
    auto [name, snap] = redo_.back();
    redo_.pop_back();
    undo_.push_back({name, project_->toJson()});
    restore(snap);
    setDirty(true);
    emit changed();
    emit undoChanged();
    setSelection({});
}

void Doc::setActiveSequence(const QString &id) {
    if (!project_->sequenceById(id) || project_->activeSequence == id) return;
    if (auto s = seq()) s->playhead = playhead_;
    project_->activeSequence = id;
    playhead_ = seq()->playhead;
    selection_.clear();
    ++version_;
    emit sequenceSwitched();
    emit changed();
    emit selectionChanged();
    emit playheadMoved(playhead_);
}

void Doc::touch() {
    ++version_;
    setDirty(true);
    emit changed();
}

void Doc::setPlayhead(long long f) {
    f = std::max(0LL, f);
    if (f == playhead_) return;
    playhead_ = f;
    emit playheadMoved(f);
}

void Doc::setSelection(const QSet<QString> &ids) {
    if (ids == selection_) return;
    selection_ = ids;
    selTransition_.clear();
    emit selectionChanged();
}

void Doc::setSelectedMedia(const QString &id) {
    selMedia_ = id;
    emit mediaSelected(id);
}

void Doc::setSelectedTransition(const QString &id) {
    selTransition_ = id;
    selection_.clear();
    emit selectionChanged();
}

QString timecode(long long frame, double fps, bool) {
    bool neg = frame < 0;
    frame = std::llabs(frame);
    long long base = std::max(1LL, (long long)std::llround(fps));
    long long ff = frame % base, total = frame / base;
    return QString("%1%2:%3:%4:%5")
        .arg(neg ? "-" : "")
        .arg(total / 3600, 2, 10, QChar('0'))
        .arg(total / 60 % 60, 2, 10, QChar('0'))
        .arg(total % 60, 2, 10, QChar('0'))
        .arg(ff, 2, 10, QChar('0'));
}

long long parseTimecode(const QString &s, double fps, bool *ok) {
    long long base = std::max(1LL, (long long)std::llround(fps));
    QString t = s.trimmed();
    if (ok) *ok = true;
    if (QRegularExpression("^[+-]?\\d+$").match(t).hasMatch()) {
        // Premiere style: a bare number is read as timecode digits (1015 = 10 s 15 f).
        QString d = t;
        bool neg = d.startsWith('-');
        d.remove('-').remove('+');
        d = d.rightJustified(8, '0');
        long long h = d.left(d.size() - 6).toLongLong(), m = d.mid(d.size() - 6, 2).toLongLong(),
                  sec = d.mid(d.size() - 4, 2).toLongLong(), f = d.right(2).toLongLong();
        long long v = ((h * 60 + m) * 60 + sec) * base + f;
        return neg ? -v : v;
    }
    QStringList parts = t.split(QRegularExpression("[:;.]"));
    if (parts.isEmpty() || parts.size() > 4) {
        if (ok) *ok = false;
        return 0;
    }
    long long v = 0;
    std::vector<long long> n;
    for (auto &p : parts) n.push_back(p.toLongLong());
    while (n.size() < 4) n.insert(n.begin(), 0);
    v = ((n[0] * 60 + n[1]) * 60 + n[2]) * base + n[3];
    return v;
}

}  // namespace mj
