#pragma once

#include <QList>
#include <QString>
#include <array>
#include <nlohmann/json_fwd.hpp>

namespace bl::board {

// Measurements in the model's own frame, in mm. A snapshot so that
// checking a pad never needs to open the original file.
using SeatPoint = std::array<double, 3>;
struct SeatPin {
    QString number;
    SeatPoint at, along;
    double width = 0, length = 0; // of what goes into the hole, which can be thicker than its end
    bool round = false, flat = false, peg = false;
    bool operator==(const SeatPin&) const = default;
};
struct BodySeat {
    QString source; // opened only on an explicit refresh
    QString file;   // name of the copy
    QList<SeatPin> pins;
    SeatPoint out;
    QList<SeatPoint> shadow; // on the seating plane
    QList<SeatPoint> under;  // the lowest points of what else reaches below that plane
    double height = 0;
    bool generated = false;
    int density = 1;
    bool operator==(const BodySeat&) const = default;
};
nlohmann::json toJson(const BodySeat& seat);
BodySeat seatFrom(const nlohmann::json& data);

} // namespace bl::board
