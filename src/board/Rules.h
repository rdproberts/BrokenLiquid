#pragma once

#include "board/Layer.h"
#include "planar/Area.h"

#include <QHash>
#include <QMap>
#include <QStringList>
#include <QUuid>
#include <nlohmann/json_fwd.hpp>

namespace bl::board {

struct Net;
struct Circuit;

struct ClassPattern {
    QString name;
    QStringList patterns; // first matching class wins, * and ? over the whole name
    bool operator==(const ClassPattern&) const = default;
};

struct NetClasses {
    QList<ClassPattern> list{{QStringLiteral("signal"), {}}, {QStringLiteral("supply"), {}},
                             {QStringLiteral("fast"), {}}};
    QMap<QUuid, QString> assigned; // by hand, follows the net through a rename

    static QString fallback() { return QStringLiteral("signal"); }

    QString of(const Net& net) const;
    bool contains(const QString& name) const;
    void follow(const QHash<QUuid, QUuid>& replaced);
    bool operator==(const NetClasses&) const = default;
};

enum class Rule {
    Clearance, TrackMin, TrackWidth, TrackMax, PadClearance, PadTrack, HoleClearance,
    ViaHoleMin, ViaDiameterMin, ViaHole, ViaDiameter, ViaRing,
    HoleMin, HoleMax, UnplatedMin, Ring, Edge, HoleSpacing, ViaSpacing,
    MaskBridge, SilkWidth, SilkToPad, Count
};

const char* keyOf(Rule rule);
bool isMost(Rule rule);        // a largest size; the others are smallest ones, or what is drawn with
bool isBetweenNets(Rule rule); // a distance between two nets; the others are for one net, or the board
Rule ruleFrom(std::string_view key);

struct Scope {
    QString first, second; // unordered pair, either class alone, or neither
    std::optional<Layer> layer;

    bool operator<(const Scope& b) const;
    bool operator==(const Scope&) const = default;
};
using RuleRow = QMap<Rule, planar::Length>;
struct Limit {
    planar::Length value;
    Scope from;
};

class Rules {
public:
    QString source, date, offer;

    // A net has the rule of its class, else the board's; in each, that of the layer before that for all layers.
    // Between two nets a rule for the pair of classes comes first. Without one, the stricter of the two nets' own.
    std::optional<Limit> find(Rule rule, Scope forWhat = {}) const;
    const QMap<Scope, RuleRow>& rows() const { return m_rows; }
    // Change several related sizes together. Refuse an impossible combination before changing anything.
    void set(Scope scope, const RuleRow& values, const QList<Rule>& clear = {});
    void check(const NetClasses* classes = nullptr) const;
    bool operator==(const Rules&) const = default;

private:
    friend Rules rulesFrom(const nlohmann::json& j);
    QMap<Scope, RuleRow> m_rows;
};

Rules startingRules();

// Resolve the names once for a pass over a circuit, then look up by net id.
class RuleLookup {
public:
    RuleLookup(const Rules& rules, const Circuit& circuit);
    // Copper of no net counts as the class that nets have without one.
    std::optional<Limit> find(Rule rule, Layer layer, const QUuid& net) const;
    std::optional<Limit> find(Rule rule, Layer layer, const QUuid& first, const QUuid& second) const;

private:
    QString classOf(const QUuid& net) const;

    Rules m_rules;
    QHash<QUuid, QString> m_classes;
};

struct Difference {
    Scope scope;
    Rule rule;
    std::optional<planar::Length> design, factory;
    bool stricter;
};
QList<Difference> compare(const Rules& design, const Rules& factory);

nlohmann::json toJson(const Rules& rules);
Rules rulesFrom(const nlohmann::json& j);
nlohmann::json toJson(const NetClasses& classes);
NetClasses classesFrom(const nlohmann::json& j);
Rules loadRules(const QString& pathOrName);
void saveRules(const Rules& rules, const QString& path);

} // namespace bl::board
