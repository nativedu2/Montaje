// Catalogue of effects, generators and transitions, loaded from schema.json (generated from the Python catalogue,
// so both versions offer exactly the same effects with the same parameters).
#pragma once
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <map>
#include <vector>

namespace mj {

struct ParamDef {
    QString name, label, kind = "float", unit, group;
    QJsonValue def;
    double min = -1e6, max = 1e6, step = 1.0;
    std::vector<std::pair<QString, QString>> choices;  // value, label
    bool keyframable = true;
};

struct EffectDef {
    QString type, name, category, kind;  // kind: video|audio|generator
    bool fixed = false;
    std::vector<ParamDef> params;
    const ParamDef *param(const QString &n) const {
        for (auto &p : params)
            if (p.name == n) return &p;
        return nullptr;
    }
};

struct TransitionDef {
    QString type, name, category;
    bool directional = false;
};

class Schema {
public:
    static const Schema &instance();
    const EffectDef *effect(const QString &type) const;
    std::vector<const EffectDef *> effectsFor(const QString &kind) const;  // not fixed, in catalogue order
    const std::vector<EffectDef> &all() const { return effects_; }
    const std::vector<TransitionDef> &videoTransitions() const { return vtr_; }
    const std::vector<TransitionDef> &audioTransitions() const { return atr_; }
    const TransitionDef *videoTransition(const QString &t) const;
    const TransitionDef *audioTransition(const QString &t) const;
    std::vector<std::pair<QString, QString>> directions;
    QStringList blendKeys, blendNames;

private:
    Schema();
    std::vector<EffectDef> effects_;
    std::map<QString, size_t> index_;
    std::vector<TransitionDef> vtr_, atr_;
};

}  // namespace mj
