#pragma once

#include "doc/PartModel.h"

#include <gp_Ax1.hxx>
#include <gp_Trsf.hxx>

#include <optional>
#include <utility>
#include <vector>

namespace bl::doc {

// Regenerates the part (PLAN.md 6.4): runs the history in order, honouring suppression and the
// rollback bar, and leaves the result in `model.bodies` (keeping the user's body names, visibility
// and colours) and each feature's state. Sketches on faces follow their face. Features before the
// first one that differs from `previous` reuse their cached results, so most edits only rebuild
// the tail of the history.
void rebuild(PartModel& model, const PartModel* previous = nullptr);

// The key a feature's faces are named with (its id, stable across renames).
std::string namingKey(const QUuid& id);

// The default planes: 0 Front (XY), 1 Top (XZ), 2 Right (YZ), with the axes sketches on them use.
gp_Ax3 standardPlane(int which);
// The plane `ref` stands for at a point of the history (`state`: everything built before the
// feature asking). A face gives the axes a sketch on it would get. Null, with `why`, if the
// reference plane or face is gone; `status` says whether a face was found exactly.
std::optional<gp_Ax3> resolvePlane(const PlaneRef& ref, const BuildState& state, QString* why = nullptr,
                                   kernel::RefStatus* status = nullptr);

// The solid an extrude sweeps before it is merged or cut (also the command's preview). `before`:
// the bodies before the feature (Through All goes through them). Null with `error` on failure.
kernel::NamedShape extrudeTool(const SketchFeature& sketch, const ExtrudeParams& params, const BuildState& before,
                               const std::string& featureKey, QString* error = nullptr);

// The solid a revolve sweeps from its sketch (before it is merged or cut).
kernel::NamedShape revolveTool(const SketchFeature& sketch, const RevolveParams& params, const std::string& featureKey,
                               QString* error = nullptr);
// The line of `sketch` a revolve turns about: `axis` if set, else the first centerline (0: none).
sketch::Id revolveAxis(const sketch::Sketch& sketch, sketch::Id axis);

// The line `ref` stands for in `state` (direction as given, before any reversing). Null, with
// `why`, if its edge or face is gone or gives no direction (a curved edge that is not round).
std::optional<gp_Ax1> resolveAxis(const AxisRef& ref, const BuildState& state, QString* why = nullptr);

// Where each copy of a pattern goes: instance number and the move from the original, the
// original (number 0) and skipped instances left out. Null, with `why`, if a direction is missing
// or the counts make no sense.
std::optional<std::vector<std::pair<int, gp_Trsf>>> patternMoves(const PatternParams& params, const BuildState& state,
                                                                 QString* why = nullptr);


} // namespace bl::doc
