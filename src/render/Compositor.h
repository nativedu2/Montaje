// Renders one sequence frame. Used by both preview and export so that they always match.
#pragma once
#include "../core/Model.h"
#include "../media/Media.h"
#include "Image.h"

namespace mj {

class Renderer {
public:
    Renderer(ProjectP project, double scale = 1.0, std::shared_ptr<MediaPool> pool = nullptr);
    void setProject(ProjectP p) { project_ = std::move(p); }
    void setScale(double s) { scale_ = s; }
    double scale() const { return scale_; }
    std::pair<int, int> size(const Sequence &s) const;
    QImage render(const Sequence &s, long long frame);         // RGB888, opaque over black
    Img renderPremult(const Sequence &s, long long frame, int depth = 0, int onlyTrack = -1);
    QImage sourcePreview(const MediaItem &m, double seconds);  // raw media, no sequence effects
    std::shared_ptr<MediaPool> pool() const { return pool_; }

private:
    void renderTrack(const Sequence &s, const Track &t, long long frame, Img &canvas, int depth);
    Img clipLayer(const Sequence &s, const Clip &c, long long frame, int depth);
    Img source(const Sequence &s, const Clip &c, double rel, int depth);
    Img motion(const Img &pm, const Clip &c, double rel, const Sequence &s);
    Img offline(int w, int h, const QString &name);

    ProjectP project_;
    double scale_;
    std::shared_ptr<MediaPool> pool_;
};

void blend(Img &dst, const Img &src, const QString &mode, long long frame);

}  // namespace mj
