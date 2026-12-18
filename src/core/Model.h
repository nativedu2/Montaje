// Project data model: plain objects with a JSON round trip, compatible with the .mtj files of the Python version.
// Every object keeps the JSON keys it does not know in `extra`, so a project saved by a newer Montaje keeps them.
#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVariant>
#include <QVector>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace mj {

constexpr int FORMAT_VERSION = 1;
constexpr long long UNLIMITED = 1000000000LL;

QString newId();
double smoothstep(double t);

struct Key {
    double frame = 0;
    QJsonValue value;
    QString interp = "linear";
};

// A value with optional keyframes. Key frames are relative to the clip start.
struct Param {
    QJsonValue value;
    std::vector<Key> keys;
    Param() = default;
    explicit Param(QJsonValue v) : value(std::move(v)) {}
    bool animated() const { return !keys.empty(); }
    QJsonValue at(double frame) const;
    double num(double frame) const { return at(frame).toDouble(); }
    void setKey(int frame, const QJsonValue &v, const QString &interp = QString());
    void removeKey(int frame);
    void set(int frame, const QJsonValue &v);
    void shifted(double delta);
    QJsonObject toJson() const;
    static Param fromJson(const QJsonObject &o);
};

struct EffectDef;

struct Effect {
    QString id, type;
    bool enabled = true;
    std::map<QString, Param> params;
    Effect() = default;
    explicit Effect(const QString &type, const QString &id = QString());
    const EffectDef *def() const;
    Param &p(const QString &name);
    const Param *param(const QString &name) const;
    double num(const QString &name, double frame) const;
    QString str(const QString &name, double frame = 0) const;
    bool flag(const QString &name, double frame = 0) const;
    QJsonObject toJson() const;
    static std::shared_ptr<Effect> fromJson(const QJsonObject &o);
    std::shared_ptr<Effect> clone(bool newIds) const;
};
using EffectP = std::shared_ptr<Effect>;

struct Clip {
    QString id, kind = "video", mediaId, name, linkId;
    QJsonValue label;  // null or string
    long long start = 0, duration = 1, sourceIn = 0;
    double speed = 1.0;
    bool reverse = false, enabled = true;
    EffectP generator;
    QJsonArray markers;
    std::optional<int> angle;
    std::vector<std::pair<double, double>> remap;  // [clip frame, speed %]
    std::vector<EffectP> effects;
    QJsonObject extra;

    Clip();
    static std::shared_ptr<Clip> make(const QString &kind, const QString &mediaId, long long start, long long duration,
                                      long long sourceIn, const QString &name, const QString &linkId = QString());
    long long end() const { return start + duration; }
    Effect &fixed(const QString &type);
    const Effect *fixedC(const QString &type) const;
    Effect *findEffect(const QString &effectId);
    std::vector<EffectP> allEffects() const;
    double rampDistance(double rel) const;
    double sourceFrame(double rel) const;
    double speedAt(double rel) const;
    long long sourceLengthUsed() const;
    std::vector<std::pair<double, double>> cutRamp(double rel) const;
    QJsonObject toJson() const;
    static std::shared_ptr<Clip> fromJson(const QJsonObject &o);
    std::shared_ptr<Clip> clone() const;  // same ids
};
using ClipP = std::shared_ptr<Clip>;

struct Transition {
    QString id, type = "cross_dissolve", clipA, clipB, align = "center", direction = "left";
    long long duration = 25;
    QJsonObject extra;
    QJsonObject toJson() const;
    static std::shared_ptr<Transition> fromJson(const QJsonObject &o);
};
using TransitionP = std::shared_ptr<Transition>;

struct Track {
    QString id, kind = "video", name;
    std::vector<ClipP> clips;
    std::vector<TransitionP> transitions;
    bool muted = false, solo = false, locked = false, sync = true;
    Param volume{QJsonValue(0.0)}, pan{QJsonValue(0.0)};
    std::vector<EffectP> effects;
    QJsonObject surround, extra;

    Track();
    Track(const QString &kind, const QString &name);
    void sort();
    ClipP clipAt(long long frame) const;
    ClipP clipById(const QString &id) const;
    std::optional<std::pair<long long, long long>> transitionRange(const Transition &tr) const;
    QJsonObject toJson() const;
    static std::shared_ptr<Track> fromJson(const QJsonObject &o);
};
using TrackP = std::shared_ptr<Track>;

struct Sequence {
    QString id, name = "Secuencia 1", audioLayout = "stereo";
    int width = 1920, height = 1080, fpsNum = 25, fpsDen = 1, sampleRate = 48000;
    std::vector<TrackP> videoTracks, audioTracks;
    QJsonArray markers;
    std::optional<long long> inPoint, outPoint;
    long long playhead = 0, startTc = 0;
    Param masterDb{QJsonValue(0.0)};
    std::vector<EffectP> masterEffects;
    int videoTarget = 0, audioTarget = 0;
    QJsonArray captions, transcript;
    QJsonObject captionStyle, extra;

    Sequence(bool defaultTracks = true);
    double fps() const { return double(fpsNum) / double(fpsDen); }
    std::vector<TrackP> tracks() const;
    long long duration() const;
    std::vector<ClipP> allClips() const;
    std::pair<TrackP, ClipP> find(const QString &clipId) const;
    TrackP trackOf(const QString &clipId) const { return find(clipId).first; }
    TrackP trackById(const QString &id) const;
    std::vector<ClipP> linked(const ClipP &c) const;
    std::vector<TrackP> &listFor(const QString &kind) { return kind == "video" ? videoTracks : audioTracks; }
    int indexOf(const TrackP &t) const;
    void normalize();
    QJsonObject toJson() const;
    static std::shared_ptr<Sequence> fromJson(const QJsonObject &o);
};
using SequenceP = std::shared_ptr<Sequence>;

struct MediaItem {
    QString id, kind = "video", path, name, sequenceId, bin, codec;
    QJsonValue label;
    int width = 0, height = 0, channels = 0, sampleRate = 0;
    double fps = 0, duration = 0;
    bool hasVideo = false, hasAudio = false, aiGenerated = false;
    std::optional<double> inPoint, outPoint;
    QJsonObject extra;
    MediaItem();
    QJsonObject toJson() const;
    static std::shared_ptr<MediaItem> fromJson(const QJsonObject &o);
};
using MediaP = std::shared_ptr<MediaItem>;

struct Project {
    QString id, name = QStringLiteral("Sin título"), activeSequence;
    std::vector<MediaP> media;
    std::vector<SequenceP> sequences;
    QStringList bins;
    QString defaultVideoTransition = "cross_dissolve", defaultAudioTransition = "constant_power";
    int defaultTransitionFrames = 25;
    double defaultStillSeconds = 5.0;
    QJsonValue aiScript;
    QJsonObject extra;

    Project();
    SequenceP sequence() const;
    MediaP mediaById(const QString &id) const;
    SequenceP sequenceById(const QString &id) const;
    SequenceP addSequence(SequenceP seq);
    QJsonObject toJson() const;
    static std::shared_ptr<Project> fromJson(const QJsonObject &o);  // throws std::runtime_error
    void save(const QString &path) const;
    static std::shared_ptr<Project> load(const QString &path);
    std::shared_ptr<Project> clone() const;
};
using ProjectP = std::shared_ptr<Project>;

QString jsonToString(const QJsonObject &o, bool indented = false);
QJsonObject stringToJson(const QString &s);

}  // namespace mj
