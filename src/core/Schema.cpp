#include "Schema.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

static void mjInitResources() { Q_INIT_RESOURCE(resources); }

namespace mj {

const Schema &Schema::instance() {
    static Schema s;
    return s;
}

Schema::Schema() {
    mjInitResources();
    QFile f(":/schema.json");
    f.open(QIODevice::ReadOnly);
    auto root = QJsonDocument::fromJson(f.readAll()).object();
    for (auto ev : root.value("effects").toArray()) {
        auto e = ev.toObject();
        EffectDef d;
        d.type = e.value("type").toString();
        d.name = e.value("name").toString();
        d.category = e.value("category").toString();
        d.kind = e.value("kind").toString();
        d.fixed = e.value("fixed").toBool();
        for (auto pv : e.value("params").toArray()) {
            auto p = pv.toObject();
            ParamDef pd;
            pd.name = p.value("name").toString();
            pd.label = p.value("label").toString();
            pd.kind = p.value("kind").toString("float");
            pd.def = p.value("default");
            pd.min = p.value("min").toDouble(-1e6);
            pd.max = p.value("max").toDouble(1e6);
            pd.step = p.value("step").toDouble(1.0);
            pd.unit = p.value("unit").toString();
            pd.group = p.value("group").toString();
            pd.keyframable = p.value("keyframable").toBool(true);
            for (auto c : p.value("choices").toArray()) {
                auto a = c.toArray();
                if (a.isEmpty()) pd.choices.push_back({c.toString(), c.toString()});
                else pd.choices.push_back({a.at(0).toString(), a.at(1).toString()});
            }
            d.params.push_back(pd);
        }
        index_[d.type] = effects_.size();
        effects_.push_back(d);
    }
    auto vt = root.value("video_transitions").toObject();
    // QJsonObject sorts keys; keep the catalogue order from the "video_order" list when present.
    QStringList order;
    for (auto k : root.value("video_order").toArray()) order << k.toString();
    if (order.isEmpty()) order = vt.keys();
    for (auto &k : order) {
        auto a = vt.value(k).toArray();
        vtr_.push_back({k, a.at(0).toString(), a.at(1).toString(), a.at(2).toBool()});
    }
    auto at = root.value("audio_transitions").toObject();
    QStringList aorder;
    for (auto k : root.value("audio_order").toArray()) aorder << k.toString();
    if (aorder.isEmpty()) aorder = at.keys();
    for (auto &k : aorder) {
        auto a = at.value(k).toArray();
        atr_.push_back({k, a.at(0).toString(), a.at(1).toString(), false});
    }
    for (auto d : root.value("directions").toArray()) {
        auto a = d.toArray();
        directions.push_back({a.at(0).toString(), a.at(1).toString()});
    }
    for (auto k : root.value("blend_keys").toArray()) blendKeys << k.toString();
    for (auto k : root.value("blend_names").toArray()) blendNames << k.toString();
}

const EffectDef *Schema::effect(const QString &type) const {
    auto it = index_.find(type);
    return it == index_.end() ? nullptr : &effects_[it->second];
}

std::vector<const EffectDef *> Schema::effectsFor(const QString &kind) const {
    std::vector<const EffectDef *> out;
    for (auto &e : effects_)
        if (e.kind == kind && !e.fixed) out.push_back(&e);
    return out;
}

const TransitionDef *Schema::videoTransition(const QString &t) const {
    for (auto &d : vtr_)
        if (d.type == t) return &d;
    return nullptr;
}
const TransitionDef *Schema::audioTransition(const QString &t) const {
    for (auto &d : atr_)
        if (d.type == t) return &d;
    return nullptr;
}

}  // namespace mj
