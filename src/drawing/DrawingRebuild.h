#pragma once

// Rebuilding a drawing: open the models its views show, project the views whose model or direction
// changed (on several threads), and find again what the annotations hold on to.

#include "assembly/AssemblyRebuild.h"
#include "drawing/DrawingModel.h"

namespace bl::drawing {

// `folder`: the drawing's folder; a model that is not where the view says is searched for there by
// its file id.
void rebuild(DrawingModel& model, assembly::PartCache& cache, const QString& folder = {});

// Makes `view.part` its assembly (`view.assembly`, `assembled` as one part) with the exploded view
// `view.exploded` shown, and its explode lines; with none, `assembled` as it is. Made again only when
// one of them changed. False if the assembly has no such exploded view (it is shown as assembled).
bool showExploded(View& view, const std::shared_ptr<const doc::PartModel>& assembled);

// Works out the views (directions, alignment, scales) and annotations again with the models already
// loaded: after a view moved or an annotation changed. Projects only what it must.
void refresh(DrawingModel& model);

// Whether a view shows the part or assembly file at `path`, itself or as part of an assembly.
bool usesFile(const DrawingModel& model, const QString& path);
// The part's visible bodies with their names, as views project them; or without what is fitted on circuit boards.
std::vector<kernel::NamedShape> visibleBodies(const doc::PartModel& part, bool withFitted = true);

// Which way a view made from `parent` looks, for drawings with the given projection angle.
ViewAxes projectedAxes(const ViewAxes& parent, Side side, bool firstAngle);
ViewAxes sectionAxes(const ViewAxes& parent, P2 from, P2 to);
// The cutting plane; its normal points at what is taken away.
gp_Pln sectionPlane(const ViewAxes& parent, P2 from, P2 to);
// The side of the parent a section view belongs on.
Side sectionSide(P2 from, P2 to, bool firstAngle);

} // namespace bl::drawing
