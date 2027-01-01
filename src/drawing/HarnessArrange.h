#pragma once

#include "drawing/HarnessView.h"

#include <span>

namespace bl::drawing {

enum class HarnessAction { Turn, Move, Bend, Rotate, Flip, Again };
struct HarnessEdit {
    HarnessAction action;
    std::string id;
    double degrees = 0, fraction = .5;
    std::optional<P2> target; // paper mm
    bool snap = true;
};

// Input edits. Rebuild the drawing afterwards, rejecting a layout which cannot fit.
void arrangeHarness(View& view, const HarnessEdit& edit);
std::optional<double> harnessDistance(const HarnessPicture& picture, std::string from, std::string to);
// Between two nodes, or along every run and, with `overall`, from end to end: the length of the harness, in every
// style. What `there` has between the same nodes is not made again.
std::vector<Annotation> harnessDimensions(const View& view, const std::string& from, const std::string& to,
                                          double tolerance, bool overall, std::span<const Annotation> there = {});
// Those of the view.
std::vector<QUuid> lengthsOf(const Sheet& sheet, const QUuid& view);
// Dimensions keep to their side of a run that turned between the two layouts.
void turnDimensions(Sheet& sheet, const QUuid& view, const HarnessPicture& before, const HarnessPicture& after);
void keepHarnessNames(HarnessDiagram& diagram, const HarnessPicture& before);
nlohmann::json editsJson(const HarnessEdits& edits);
std::shared_ptr<const HarnessEdits> readEdits(const nlohmann::json& data);

} // namespace bl::drawing
