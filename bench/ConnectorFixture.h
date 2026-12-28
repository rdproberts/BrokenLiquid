#pragma once

// A pin header as a supplier's file gives it: a block with square pins in rows, for tests and benchmarks.

#include "doc/Connection.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

namespace bl::bench {

struct Header {
    int perRow = 8, rows = 2;
    double pitch = 2.54, wide = 0.64, high = 8.5, block = 2.5;
    gp_Pnt first{1, 2, 3}; // the middle of the end of the first pin

    gp_Pnt end(int row, int column) const { return first.Translated(gp_Vec(column * pitch, row * pitch, 0)); }

    // The block and its pins side by side, the pins standing up along Z.
    TopoDS_Shape shape() const {
        TopoDS_Compound all;
        BRep_Builder builder;
        builder.MakeCompound(all);
        const gp_Pnt low = first.Translated(gp_Vec(-pitch / 2, -pitch / 2, -high));
        builder.Add(all, BRepPrimAPI_MakeBox(low, perRow * pitch, rows * pitch, block).Shape());
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < perRow; ++c) {
                builder.Add(all, BRepPrimAPI_MakeBox(end(r, c).Translated(gp_Vec(-wide / 2, -wide / 2, block - high)), wide, wide, high - block).Shape());
            }
        }
        return all;
    }

    // The feature for it, by numbers.
    doc::Feature connection() const {
        doc::Feature f;
        f.type = doc::FeatureType::Connection;
        f.name = QStringLiteral("Connection1");
        const gp_Pnt last = end(rows - 1, perRow - 1);
        f.connection.at = {doc::PointKind::Coordinates, {}, first.X(), first.Y(), first.Z()};
        f.connection.corner = {doc::PointKind::Coordinates, {}, last.X(), last.Y(), last.Z()};
        f.connection.perRow = perRow;
        f.connection.rows = rows;
        return f;
    }
};

} // namespace bl::bench
