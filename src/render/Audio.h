// Audio mixing engine: per-clip gain, pan and effects, track and master buses, transitions (port of render/audio.py).
// Samples are interleaved stereo floats.
#pragma once
#include "../core/Model.h"
#include "../media/Media.h"

#include <QMutex>
#include <map>
#include <memory>

namespace mj {

using Buf = std::vector<float>;  // interleaved L R

struct FxState;  // per effect instance, survives between blocks

double dbToGain(double db);
bool hasAudioEffect(const QString &type);
void transitionGains(const QString &kind, double p, float &ga, float &gb);

class AudioEngine {
public:
    AudioEngine(ProjectP project, std::shared_ptr<MediaPool> pool = nullptr);
    ~AudioEngine();
    void setProject(ProjectP p);
    void reset();
    // `n` stereo samples starting at sample `start` of the sequence.
    Buf mix(const Sequence &s, long long start, long long n, int depth = 0);
    std::map<QString, std::pair<float, float>> meters() const;

private:
    Buf applyChain(Buf x, const std::vector<EffectP> &effects, double frame, int sr, const QString &owner);
    Buf readSource(const Sequence &s, const Clip &c, double relStart, long long n, int depth);
    bool clipAudio(const Sequence &s, const Track &t, const Clip &c, long long start, long long n, int depth, Buf &out,
                   long long &offset);
    FxState &state(const QString &key);

    ProjectP project_;
    std::shared_ptr<MediaPool> pool_;
    std::map<QString, std::unique_ptr<FxState>> states_;
    std::map<QString, long long> expected_;
    mutable QMutex meterLock_;
    std::map<QString, std::pair<float, float>> meters_;
};

}  // namespace mj
