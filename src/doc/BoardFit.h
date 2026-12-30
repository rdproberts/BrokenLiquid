#pragma once

#include "doc/PartModel.h"
#include "planar/Area.h"

#include <nlohmann/json_fwd.hpp>

namespace bl::doc {

// Only the selected places are kept with the housing. This snapshot is also
// what a frozen or broken link uses when the board is not available.
struct BoardFit {
    enum class Profile { Rectangle, Round, Outline };
    struct Place {
        std::string key, label;
        std::array<double, 3> at{}, axis{}, across{};
        double width = 0, depth = 0, reach = 0;
        std::vector<planar::Ring> outline;
        bool missing = false;
        bool operator==(const Place&) const = default;
    };
    std::vector<Place> places;
    Profile profile = Profile::Rectangle;
    double clearance = 0.3, radius = 0, step = 0, chamfer = 0;
    int direction = 0; // automatic, or signed local axis 1, 2, 3
    bool keepMissing = true;
    bool operator==(const BoardFit&) const = default;
};

QString updateBoardFit(Feature& feature, const Feature& board, const gp_Trsf& placement,
                       const PartModel& housing);
void buildOpenings(Feature& f, BuildState& state);
nlohmann::json boardFitJson(const BoardFit& fit);
std::shared_ptr<const BoardFit> readBoardFit(const nlohmann::json& data);

} // namespace bl::doc
