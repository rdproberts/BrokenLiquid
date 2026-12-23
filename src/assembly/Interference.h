#pragma once

// Interference detection (PLAN.md 6.8): where components of an assembly run into each other.

#include "assembly/AssemblyModel.h"

#include <TopoDS_Shape.hxx>

#include <QList>
#include <QUuid>

#include <functional>
#include <utility>
#include <vector>

namespace bl::assembly {

struct Interference {
    QUuid first, second; // components
    double volume = 0.0; // mm³ they share
    TopoDS_Shape shape;  // the shared volume, in assembly coordinates
    // Of parts in sub-assemblies: what each is called there ("" for a component that is a part). `first` and
    // `second` are the same for two parts of one sub-assembly.
    std::pair<QString, QString> inside;
};

struct InterferenceResult {
    std::vector<Interference> found;    // the largest volume first
    // Threaded fits: all the volume two components share is where the thread of a tapped hole or nut
    // and that of a screw of its size meet (each at its full diameter, or modelled). Not in `found`.
    std::vector<Interference> threaded;
    int pairs = 0;                      // pairs near enough to each other to be compared
    int failed = 0;                     // pairs the kernel could not compare
    bool cancelled = false;
};

// Compares every two of `components` (none given: all that are shown): first their bounding boxes,
// then the solids that could touch. Parts that only touch, or fit exactly, do not interfere. Pairs
// that sit as another pair does (copies of a pattern) are compared once; pairs are compared on
// several threads at once. `progress` is told how many of how many comparisons are done, on the
// calling thread; returning false stops. `within`: the parts of each sub-assembly are compared with
// each other too.
InterferenceResult findInterferences(const AssemblyModel& model, const QList<QUuid>& components = {},
                                     const std::function<bool(int done, int total)>& progress = {}, bool within = true);

// About how thin the shown solids of a part are where they are thinnest, mm: between faces that look
// away from each other. What moves less than this between two looks cannot pass through a wall unseen.
double thinnest(const doc::PartModel& part);

} // namespace bl::assembly
