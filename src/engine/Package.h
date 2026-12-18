// Videoclip packages: a ZIP (or folder) with a song, one photo and one prompt per shot and an optional manifest.json.
// Montaje imports it into the project and builds the music video from it, following the song's structure.
#pragma once
#include "MusicVideo.h"
#include "../core/Model.h"
#include <QJsonObject>
#include <QString>
#include <map>

namespace mj {

struct PackageShot {
    QString id, scene, image, prompt;
    double seconds = 5;
    int sings = -1;   // manifest "sings": 1 / 0; -1 = not said (Montaje guesses from the prompt)
    QString mediaId;  // after import
};

struct MusicPackage {
    QString name, root, audio, aspect = "16:9", notes, style;  // style: common AI style for every shot (optional)
    std::vector<PackageShot> shots;
    QString audioMediaId, bin;
};

// Unpacks `zipPath` into `destDir/<name>` (or reads a folder as is) and reads the manifest; throws on errors.
MusicPackage loadPackage(const QString &zipOrFolder, const QString &destDir);
// Adds the song and the photos to the project, in bins "<name>/Audio" and "<name>/Imágenes"; the prompts travel
// with each photo (media extra: prompt, shot_id, scene, seconds).
void importPackage(Project &p, MusicPackage &pkg);
// Rebuilds the package from a project after import (to rebuild the videoclip later).
MusicPackage packageFromProject(const Project &p, const QString &bin);

struct PackageBuildOptions : MusicVideoOptions {
    bool kenBurns = true;   // camera moves on the photos following each prompt ("acercamiento", "desplazamiento"...)
    bool fadeOut = true;    // fade to black at the end
    bool sectionMarkers = true;
};

// The music video: intro, verses, choruses and ending of the song get the shots of the matching scenes, cut on the
// beat. Shots that already have an AI video (media with extra.shot_id and ai_generated) use it instead of the photo.
SequenceP buildFromPackage(Project &p, const MusicPackage &pkg, const SongAnalysis &a, const PackageBuildOptions &o);

// The whole job for a package already in the project: analyse its song and build (or rebuild, replacing the sequence
// `replaceSeqId` in place, same id and name) the videoclip. The sequence remembers its package and options, so it can be
// rebuilt when the AI shots arrive. Throws on errors.
SequenceP buildPackageVideoclip(Project &p, const QString &bin, const PackageBuildOptions &o, const QString &replaceSeqId = {});
QJsonObject optionsToJson(const PackageBuildOptions &o);
PackageBuildOptions optionsFromJson(const QJsonObject &j);

// Song parts for the timeline: [start, end) seconds and the scene kind (intro, estrofa, estribillo, cierre).
// introSeconds / outroSeconds: wished lengths (from the suggested shot durations of the package); 0 = automatic.
std::vector<std::tuple<double, double, QString>> songStructure(const SongAnalysis &a, double introSeconds = 0,
                                                             double outroSeconds = 0);

}  // namespace mj
