#pragma once

// The same features can anchor a mate or a sketch on a neighbouring part.
#include "assembly/AssemblyModel.h"
#include "ui/DocumentView.h"

#include <AIS_Shape.hxx>
#include <QInputDialog>

namespace bl::ui {

struct DatumPick {
    Handle(AIS_InteractiveObject) object;
    QUuid component;
    doc::DatumRef datum;
    std::vector<doc::ExternalReference::Step> inside;
};

inline QStringList frameChoices() {
    return {QObject::tr("Whole frame"), QObject::tr("Origin"), QObject::tr("X axis"), QObject::tr("Y axis"),
            QObject::tr("Z axis"), QObject::tr("XY plane"), QObject::tr("YZ plane"), QObject::tr("ZX plane")};
}

inline constexpr const char* frameElements[]{"frame", "origin", "x", "y", "z", "xy", "yz", "zx"};

inline bool chooseElement(doc::DatumRef& ref, QWidget* parent) {
    if (ref.element != "frame") {
        return true;
    }
    const auto choices = frameChoices();
    bool ok = false;
    const auto result = QInputDialog::getItem(parent, QObject::tr("Coordinate System"),
                                              QObject::tr("Use"), choices, 0, false, &ok);
    if (ok) {
        ref.element = frameElements[choices.indexOf(result)];
    }
    return ok;
}

inline void appendDatums(std::vector<DatumPick>& picks, const assembly::Component& c, const gp_Trsf& at,
                         const Bnd_Box& box, QUuid outer = {},
                         const std::vector<doc::ExternalReference::Step>& path = {}) {
    if (!c.part || c.hidden || c.suppressed) {
        return;
    }
    if (outer.isNull()) outer = c.id;
    if (c.assembly) {
        for (const auto& child : c.assembly->components) {
            auto inside = path;
            inside.push_back({child.id, child.fileId});
            appendDatums(picks, child, at * child.shown(), box, outer, inside);
        }
        return;
    }
    for (const auto& p : c.part->points) {
        picks.push_back({pointMarker(p.point.Transformed(at), Quantity_NOC_ORANGE), outer, {p.id, "point"}, path});
    }
    for (const auto& frame : c.part->csystems) {
        picks.push_back({csysMarker(frame.axes.Transformed(at), box), outer, {frame.id, "frame"}, path});
    }
    for (const auto& connection : c.part->connections) {
        picks.push_back({csysMarker(connection.axes.Transformed(at), box), outer, {connection.id, "frame"}, path});
    }
}

} // namespace bl::ui
