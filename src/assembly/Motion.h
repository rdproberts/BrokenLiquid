#pragma once

#include "assembly/AssemblyModel.h"

#include <functional>

namespace bl::assembly {

const MotionStudy* studyOf(const AssemblyModel& model, const QUuid& id);
// Whether another study than `id` has this name.
bool studyNameTaken(const AssemblyModel& model, const QUuid& id, const QString& name);
QString motorError(const AssemblyModel& model, const Motor& motor);
QString studyError(const AssemblyModel& model, const MotionStudy& study);

// The input assembly stays at its design position. A failed step leaves
// every frame up to it available, with a diagnostic in Recording::stopped.
std::shared_ptr<const Recording> recordMotion(const AssemblyModel& model, const MotionStudy& study,
                                               const std::function<bool(int, int)>& progress = {});
// Whether the assembly is not what the recording was made from any more: a part or mate added, changed or
// deleted, or a component moved. False when the recording does not say what that was.
bool outOfDate(const AssemblyModel& model, const Recording& recording);
bool placeFrame(AssemblyModel& model, const Recording& recording, int frame); // placements only
bool restoreFrame(AssemblyModel& model, const Recording& recording, int frame);

enum class MotionQuantity { X, Y, Z, Angle, Speed, Distance };
struct MotionPlot {
    MotionQuantity quantity = MotionQuantity::X;
    QUuid component, other;
    gp_Pnt point, otherPoint; // local coordinates, or world coordinates without a component
    int axis = 2; // signed angular travel about world X, Y or Z
};

std::vector<double> motionValues(const Recording& recording, const MotionPlot& plot);
// The columns are named after the components of `model`.
bool exportMotionCsv(const AssemblyModel& model, const Recording& recording, const QString& file, QString* error = nullptr);

} // namespace bl::assembly
