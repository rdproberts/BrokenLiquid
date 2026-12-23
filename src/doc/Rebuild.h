#pragma once

#include "doc/PartModel.h"
#include "sketch/Geometry.h"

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

// Forgets what rebuild made (each feature's built state, the bodies' shapes), keeping what the part
// is made from and what the user set on its bodies; a rebuild makes the rest again. For old undo
// steps, which would otherwise each hold on to the shapes of their time.
void dropBuildResults(PartModel& model);
// Whether every feature has its built state (false after dropBuildResults, or before a rebuild).
bool hasBuildResults(const PartModel& model);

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

// The solid a revolve sweeps from its sketch (before it is merged or cut). `state`: the model
// before it, where an axis not of the sketch (a model edge or face, a reference axis) is found.
kernel::NamedShape revolveTool(const SketchFeature& sketch, const RevolveParams& params, const BuildState* state,
                               const std::string& featureKey, QString* error = nullptr);
// The line of `sketch` a revolve turns about: `axis` if set, else the first centerline (0: none).
sketch::Id revolveAxis(const sketch::Sketch& sketch, sketch::Id axis);

// The solid a sweep moves along its path, and the solid a loft makes through its profiles (also
// the commands' previews). Null, with `error`, on failure.
kernel::NamedShape sweepTool(const SketchFeature& profile, const SketchFeature& path, bool keepNormal,
                             const std::string& featureKey, QString* error = nullptr);
kernel::NamedShape sweepTool(const SketchFeature& profile, const TopoDS_Wire& path, bool keepNormal,
                             const std::string& featureKey, QString* error = nullptr);
kernel::NamedShape loftTool(const std::vector<const SketchFeature*>& profiles, bool ruled,
                            const std::string& featureKey, QString* error = nullptr,
                            const std::vector<TopoDS_Wire>& rails = {});
// The rails of a loft, sketches and curves of `model` as they are in `state`. Empty if one cannot be used, with `error`.
std::vector<TopoDS_Wire> railWires(const PartModel& model, const std::vector<QUuid>& rails, const BuildState& state,
                                   QString* error = nullptr);

// Whether a pattern or a mirror can copy the feature. What a copied pattern or mirror copies is copied with it.
bool canBeCopied(const Feature& feature);
// The solid a sketch-based feature adds or cuts (extrude, revolve, hole, sweep, loft), made again
// for `state` (patterns copy it); `cut` and `merge` say how it applies. Null, with `why`, for
// other features or if it cannot be made.
kernel::NamedShape featureTool(const PartModel& model, const Feature& feature, const BuildState& state, bool* cut,
                               bool* merge, QString* why = nullptr);

// The points of a sketch where a hole feature drills (its standalone points, or with none, its
// circles' centres): point id and position in the sketch.
std::vector<std::pair<sketch::Id, sketch::P2>> holeCentres(const sketch::Sketch& sketch);
// The solids a hole feature removes, one per centre (also the command's preview), each named
// "<featureKey>/<point id>/...". Through All holes with no body ahead are left out and counted in
// `missing`. Empty, with `error`, if the sketch has no centres or the sizes make no hole.
// `axes` (optional) gets each tool's axis (at the sketch plane, pointing down the hole) and
// `lengths` how far each bore goes, in the same order as the tools.
std::vector<kernel::NamedShape> holeTools(const SketchFeature& sketch, const HoleParams& params, const BuildState& before,
                                          const std::string& featureKey, int* missing = nullptr,
                                          QString* error = nullptr, std::vector<gp_Ax1>* axes = nullptr,
                                          std::vector<double>* lengths = nullptr);

// The line `ref` stands for in `state` (direction as given, before any reversing). Null, with
// `why`, if its edge or face is gone or gives no direction (a curved edge that is not round).
std::optional<gp_Ax1> resolveAxis(const AxisRef& ref, const BuildState& state, QString* why = nullptr);
// The point `ref` stands for in `state` (the origin when nothing is set). Null, with `why`, if its
// edge, face or reference point is gone, or the edge has no such point (the centre of a line).
std::optional<gp_Pnt> resolvePoint(const PointRef& ref, const BuildState& state, QString* why = nullptr);
// The point an edge reference stands for (its start, middle or end) and the edge's direction
// there. Null, with `why`, if the edge is gone, `ref` is not on an edge, or it has no direction.
std::optional<gp_Ax1> curveAt(const PointRef& ref, const BuildState& state, QString* why = nullptr);
// What a reference plane feature makes in `state` (also the command's preview). Null, with `why`,
// if a reference is gone or they make no plane (three points in a line, planes not parallel).
std::optional<gp_Ax3> planeOf(const PlaneParams& params, const BuildState& state, QString* why = nullptr);
// What a reference axis or point feature makes in `state`. Null, with `why`, on failure.
std::optional<gp_Ax1> axisOf(const AxisParams& params, const BuildState& state, QString* why = nullptr);
std::optional<gp_Pnt> pointOf(const PointParams& params, const BuildState& state, QString* why = nullptr);
// The axes of a coordinate system, or nullopt (with why) when its references are gone or its X
// and Z directions are parallel.
std::optional<gp_Ax3> csysOf(const CsysParams& params, const BuildState& state, QString* why = nullptr);

// Where each copy of a pattern goes: instance number and the move from the original, the
// original (number 0) and skipped instances left out. Null, with `why`, if a direction is missing
// or the counts make no sense.
std::optional<std::vector<std::pair<std::int64_t, gp_Trsf>>> patternMoves(const PatternParams& params, const BuildState& state,
                                                                 QString* why = nullptr);


} // namespace bl::doc
