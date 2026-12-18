// Non-linear editing operations: pure functions over the model (port of core/edit.py).
// Every function leaves the sequence normalised. Locked tracks are never modified. Ripple-type edits move
// sync-locked tracks along.
#pragma once
#include <QSet>
#include "Model.h"

#include <functional>
#include <stdexcept>

namespace mj::edit {

struct EditError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

long long mediaLengthFrames(const Project &p, const Sequence &s, const MediaItem *m);
std::pair<long long, long long> sourceRoom(const Project &p, const Sequence &s, const Clip &c);
double fitScale(int mw, int mh, const Sequence &s);

ClipP razor(Sequence &s, const QString &clipId, long long frame);
std::vector<ClipP> razorLinked(Sequence &s, const QString &clipId, long long frame);
int addEdit(Sequence &s, long long frame, const std::vector<TrackP> *tracks = nullptr);
void clearRange(Sequence &s, Track &t, long long a, long long b);
void insertSpace(Sequence &s, long long at, long long duration, const std::vector<TrackP> *tracks = nullptr);

std::pair<ClipP, ClipP> makeClipsForMedia(const Project &p, const Sequence &s, const MediaItem &m, long long at,
                                          long long srcIn = 0, long long duration = -1);
std::vector<ClipP> placeMedia(Project &p, Sequence &s, const MediaItem &m, long long at, const QString &mode = "overwrite",
                              int vIndex = -1, int aIndex = -1, long long srcIn = -1, long long srcOut = -1);
ClipP addGenerator(Sequence &s, const QString &type, long long at, long long duration, int trackIndex = -1,
                   const QString &name = QString());

void deleteClips(Sequence &s, const QStringList &ids);
long long rippleDelete(Sequence &s, const QStringList &ids);
long long rippleDeleteGap(Sequence &s, const TrackP &t, long long frame);
void liftRange(Sequence &s, long long a, long long b, const std::vector<TrackP> *tracks = nullptr);
long long extractRange(Sequence &s, long long a, long long b, const std::vector<TrackP> *tracks = nullptr);

long long trimEdge(const Project &p, Sequence &s, const QString &clipId, const QString &edge, long long delta);
long long rippleTrim(const Project &p, Sequence &s, const QString &clipId, const QString &edge, long long delta);
long long rollTrim(const Project &p, Sequence &s, const QString &clipId, const QString &edge, long long delta);
long long slip(const Project &p, Sequence &s, const QString &clipId, long long delta);
long long slide(const Project &p, Sequence &s, const QString &clipId, long long delta);
long long rateStretch(const Project &p, Sequence &s, const QString &clipId, const QString &edge, long long delta);
void setSpeed(const Project &p, Sequence &s, const QString &clipId, double speed, bool reverse = false,
              bool ripple = false, bool keepDuration = false);
long long setRamp(const Project &p, Sequence &s, const QString &clipId,
                  const std::vector<std::pair<double, double>> &points, bool fit = false);
void clearRamp(Sequence &s, const QString &clipId);
extern const std::vector<std::pair<QString, std::vector<std::pair<double, double>>>> RAMP_PRESETS;
long long rippleTrimToPlayhead(Sequence &s, long long frame, const QString &edge, const std::vector<TrackP> *tracks = nullptr);

using SingleEdit = std::function<long long(const Project &, Sequence &, const QString &, long long)>;
long long linkedEdit(const SingleEdit &fn, const Project &p, Sequence &s, const QString &clipId, long long delta);

QStringList moveClips(Sequence &s, const QStringList &ids, long long delta, int dv = 0, int da = 0, bool insert = false);
QStringList duplicateClips(Sequence &s, const QStringList &ids, long long delta = 0, int dv = 0, int da = 0);
QString linkClips(Sequence &s, const QStringList &ids);
void unlinkClips(Sequence &s, const QStringList &ids);
QJsonObject copyPayload(const Sequence &s, const QStringList &ids);
QStringList paste(Sequence &s, const QJsonObject &payload, long long at, bool insert = false);
void pasteAttributes(Sequence &s, const Clip &source, const QStringList &ids, bool keyframes = true);
MediaP nest(Project &p, Sequence &s, const QStringList &ids, const QString &name = QString());

TransitionP addTransition(Sequence &s, const QString &clipId, const QString &edge, const QString &type,
                          long long duration, const Project *p = nullptr);
void removeTransition(Sequence &s, const QString &transitionId);
int addDefaultTransitions(const Project &p, Sequence &s, long long frame, const QString &kind, int trackIndex = -1,
                          const QStringList &clipIds = {});

TrackP addTrack(Sequence &s, const QString &kind, const QString &name = QString());
void deleteTrack(Sequence &s, const QString &trackId);
QJsonObject addMarker(Sequence &s, long long frame, const QString &name = QString(), const QString &comment = QString(),
                      const QString &color = "#3fb950", long long duration = 0);
std::vector<long long> editPoints(const Sequence &s, const std::vector<TrackP> *tracks = nullptr);
std::vector<long long> snapPoints(const Sequence &s, const QSet<QString> &exclude = {}, bool playhead = true);

}  // namespace mj::edit
