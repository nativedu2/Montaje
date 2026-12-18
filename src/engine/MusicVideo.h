// "Videoclip automático": analyses a song (tempo, beats, energy) and cuts a set of scenes to its rhythm.
#pragma once
#include "../core/Model.h"
#include <QStringList>
#include <functional>

namespace mj {

struct SongAnalysis {
    double bpm = 0, duration = 0;          // seconds
    double musicStart = 0, musicEnd = 0;   // first and last moment with sound (the file may have silence around)
    std::vector<double> beats;             // seconds
    std::vector<double> beatEnergy;        // 0..1 per beat (loudness around it, normalised)
    std::vector<int> downbeat;             // 1 when the beat starts a bar (every 4 beats, aligned to the strongest phase)
    std::vector<std::pair<double, double>> sections;  // [start, end) seconds of high-energy parts (choruses)
};

SongAnalysis analyseSong(const QString &path, const std::function<void(double)> &progress = nullptr);

struct MusicVideoOptions {
    int beatsPerCut = 4;          // base cut length in beats
    bool adaptive = true;         // faster cuts in loud parts, longer shots in quiet parts
    QString order = "sequence";   // sequence | random
    bool transitions = true;      // dissolves on the soft cuts
    bool beatZoom = false;        // small zoom pulse on every downbeat
    bool flashOnDrops = false;    // white dip on the cut that starts a loud section
    unsigned seed = 1;
    double startOffset = 0;       // seconds of the song to skip
    double length = 0;            // seconds; 0 = whole song
    QString name = "Videoclip";
};

// Builds a new sequence in the project: the song on A1 and the scenes on V1 cut on the beat.
// `scenes` are media ids already in the project (video, images or AI shots). Returns the new sequence.
SequenceP buildMusicVideo(Project &p, const QString &songMediaId, const QStringList &scenes, const SongAnalysis &a,
                          const MusicVideoOptions &o, int width = 1920, int height = 1080, int fpsNum = 25, int fpsDen = 1);

}  // namespace mj
