#pragma once

#include "assembly/Context.h"
#include "doc/Route.h"
#include "electrical/WireTypes.h"
#include "route/Path.h"

namespace bl::electrical {
doc::RouteWire routeWire(const QString& name, std::optional<WireColour> colour = {});
doc::RouteWire routeWire(const SheetData& sheet, std::optional<WireColour> colour);

// The picked guides are in the edited part's coordinates. Keep the
// occurrence alongside the pick until OK, when the link gets an owner.
struct RoutePick {
    doc::RouteNode node;
    std::optional<doc::ExternalReference> source;
    TopoDS_Shape face; // drag constraint for this edit
    QString label;
    QString group; // the connector on a board that the pin belongs to, "J1"
};

struct RouteDraft {
    std::vector<RoutePick> points;
    std::vector<doc::RouteWire> wires;
    doc::RouteSegment run;
    bool individual = false;
    QUuid editing;
    std::shared_ptr<const doc::RouteDefaults> defaults; // of the part, which say whether the cable moves

    void open(const doc::PartModel& part, const doc::Feature& feature);
    void choose(const QString& type, int count = 1);
    void colour(const QString& code);
    void insert(int index, RoutePick pick);
    void remove(int index);
    void reorder(int from, int to);
    bool drag(int index, gp_Pnt at);
    int split(int after, gp_Pnt at);
    QString problem() const;
    double diameter() const { return m_diameter; }
    double radius() const;
    route::Path preview() const;
    // Apply to a transaction's working copy. Return the feature id.
    QUuid apply(doc::PartModel& part, const assembly::AssemblyModel* context = nullptr,
                const assembly::Component* owner = nullptr) const;

    void measureBundle();

private:
    double m_diameter = 0, m_minimum = 0;
};

std::vector<RoutePick> routeTargets(const doc::PartModel* part, const assembly::AssemblyModel* assembly,
                                    const assembly::Component* owner = nullptr);

QString saveHarness(assembly::AssemblyDocument& assembly, const RouteDraft& draft, const QString& file);
} // namespace bl::electrical
