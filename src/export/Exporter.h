// Exports a sequence to a media file with FFmpeg (port of export/exporter.py). GUI-free.
#pragma once
#include "../core/Model.h"
#include <QString>
#include <functional>
#include <optional>
#include <stdexcept>

namespace mj {

struct Preset {
    QString key, label, ext, container;
    QStringList vcodecs;  // first one that exists in this FFmpeg build is used
    QString pixFmt = "yuv420p";
    QStringList acodecs{"aac"};
    QString kind = "av";  // av | audio | images | still
    int crf = -1;
    long long audioBitrate = 320000;
    QString profile;
};

struct ExportSettings {
    QString preset = "h264", output;
    std::optional<long long> start, end, stillFrame;
    int width = 0, height = 0;
    int crf = -1;
    long long videoBitrate = 0, audioBitrate = 0;
    bool includeVideo = true, includeAudio = true;
};

struct ExportCancelled : std::runtime_error {
    ExportCancelled() : std::runtime_error("Exportación cancelada") {}
};

const std::vector<Preset> &allPresets();
std::vector<Preset> availablePresets();  // only those whose encoders exist (and open) in this build
const Preset *presetByKey(const QString &key);
std::pair<long long, long long> exportRange(const Sequence &s, const ExportSettings &e);

using Progress = std::function<void(double, const QString &)>;
using Cancelled = std::function<bool()>;
QString runExport(ProjectP project, const Sequence &seq, const ExportSettings &s, Progress progress = nullptr,
                  Cancelled cancelled = nullptr);

}  // namespace mj
