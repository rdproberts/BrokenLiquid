#pragma once
#include "route/Path.h"

#include <string>

namespace bl::route {
enum class Use { Normal, Preferred, Forbidden, Locked };
struct Stretch {
    Guide from, to;
    double limit = 0; // clear diameter in mm
    Use use = Use::Normal;
};
struct Passage {
    size_t edge = 0;
    double from = 0, to = 1; // fractions along the stretch
    bool operator==(const Passage&) const = default;
};
struct Lead {
    Guide from, to;
    double diameter = 0, radius = 0;
    Use use = Use::Normal;
    std::vector<Passage> previous;
};
struct Course {
    std::vector<Passage> way;
    double cost = 0, length = 0;
    std::string problem;
};
struct Allocation {
    std::vector<Course> courses;
    std::vector<double> occupied;
};

// Input order breaks ties within a priority. Leaving the network costs 'penalty'
// per mm. A pin already on it stays there. 'reach' bounds each loose end.
// A course without steps or problem goes straight from end to end: the network
// is the longer way even at that price. It is no way out where nothing fits.
Allocation along(std::span<const Stretch> paths, std::span<const Lead> wires, double penalty = 3,
                 double reach = std::numeric_limits<double>::infinity());
Guide on(const Stretch& edge, double at);
} // namespace bl::route
