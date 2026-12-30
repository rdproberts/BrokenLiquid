#pragma once

#include "board/BoardImport.h"
#include "kernel/StepAssembly.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <algorithm>

namespace bl::bench {

inline gp_Trsf boardPosition(double x, double y, double z) {
    gp_Trsf at;
    at.SetTranslation(gp_Vec(x, y, z));
    return at;
}

inline void writeStepBoard(const QString& file) {
    std::vector<kernel::ExportPart> parts{
        {"Plate", {{"Plate", BRepPrimAPI_MakeBox(130, 100, 1.6).Shape()}}},
        {"Resistor", {{"Resistor", BRepPrimAPI_MakeBox(gp_Pnt(-1, -0.5, 0), 2, 1, 1).Shape()}}}};
    std::vector<kernel::StepInstance> instances{{0, "Board", {}}};
    for (int i = 0; i < 300; ++i)
        instances.push_back({1, "R" + std::to_string(i + 1), boardPosition(6 + 6 * (i % 20), 6 + 6 * (i / 20), 1.6)});
    const auto result = kernel::exportAssembly("Card", parts, instances, file.toStdWString(), kernel::ExportFormat::Step);
    if (!result.ok) throw std::runtime_error(result.error);
}

inline bool stepBoardCorrect(const doc::PartModel& part) {
    if (part.bodies.size() != 301 || part.features.empty()) return false;
    const auto& b = *part.features.front().board;
    return b.thickness == 1'600'000 && b.outline.size() == 4 && b.placements.size() == 300 &&
           std::ranges::any_of(b.placements, [](const auto& p) {
               return p.reference == "R300" && p.at == planar::Point{120'000'000, 90'000'000} && !p.guessed;
           });
}

} // namespace bl::bench
