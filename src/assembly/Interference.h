#pragma once

// Interference detection (PLAN.md 6.8): where components of an assembly run into each other.

#include "assembly/AssemblyModel.h"

#include <TopoDS_Shape.hxx>

#include <QList>
#include <QUuid>

#include <functional>
#include <vector>

namespace bl::assembly {

struct Interference {
    QUuid first, second; // components
    double volume = 0.0; // mm³ they share
    TopoDS_Shape shape;  // the shared volume, in assembly coordinates
};

struct InterferenceResult {
    std::vector<Interference> found;    // the largest volume first
    // Threaded fits: all the volume two components share is inside the thread of a tapped hole of one
    // of them (a screw's thread in its hole, modelled at its full diameter). Not in `found`.
    std::vector<Interference> threaded;
    int pairs = 0;                      // pairs near enough to each other to be compared
    int failed = 0;                     // pairs the kernel could not compare
    bool cancelled = false;
};

// Compares every two of `components` (none given: all that are shown): first their bounding boxes,
// then the solids that could touch. Parts that only touch, or fit exactly, do not interfere. Pairs
// that sit as another pair does (copies of a pattern) are compared once; pairs are compared on
// several threads at once. `progress` is told how many of how many comparisons are done, on the
// calling thread; returning false stops.
InterferenceResult findInterferences(const AssemblyModel& model, const QList<QUuid>& components = {},
                                     const std::function<bool(int done, int total)>& progress = {});

} // namespace bl::assembly
