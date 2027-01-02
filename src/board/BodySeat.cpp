#include "board/BodySeat.h"

#include "electrical/Json.h"

#include <algorithm>
#include <cmath>

namespace bl::board {
using namespace electrical::files;

json toJson(const BodySeat& seat) {
    json data{{"source", text(seat.source)}, {"copy", text(seat.file)},     {"out", seat.out},
              {"height", seat.height},       {"generated", seat.generated}, {"density", seat.density}};
    for (const auto& p : seat.pins)
        data["pins"].push_back({{"number", text(p.number)},
                                {"at", p.at},
                                {"along", p.along},
                                {"width", p.width},
                                {"length", p.length},
                                {"round", p.round},
                                {"flat", p.flat},
                                {"peg", p.peg}});
    for (const auto& p : seat.shadow)
        data["shadow"].push_back(p);
    for (const auto& p : seat.under)
        data["under"].push_back(p);
    return data;
}

BodySeat seatFrom(const json& data) {
    auto number = [](const json& obj, const char* key, double low, double high) {
        auto n = value(obj, key, -1.);
        if (!(n >= low && n <= high))
            refuse("Check the model dimensions.");
        return n;
    };
    auto vector = [](const json& v, bool direction = false) {
        if (!v.is_array() || v.size() != 3 || !std::ranges::all_of(v, [](const auto& x) {
                return x.is_number() && std::abs(x.template get<double>()) < 1.e6;
            }))
            refuse("The body needs three coordinates.");
        const auto a = v.get<SeatPoint>();
        if (direction && std::abs(std::hypot(a[0], a[1], a[2]) - 1) > 1.e-6)
            refuse("The pin direction has no unit length.");
        return a;
    };
    BodySeat seat;
    seat.source = string(data, "source");
    seat.file = string(data, "copy");
    seat.out = vector(need(data, "out"), true);
    seat.height = number(data, "height", 0., 1000.);
    seat.generated = value(data, "generated", false);
    seat.density = value(data, "density", 1);
    if (seat.density < 0 || seat.density > 2)
        refuse("Choose a known pad density.");
    each(data, "pins", [&](const json& p) {
        SeatPin pin{
            string(p, "number"),          vector(need(p, "at")),         vector(need(p, "along"), true),
            number(p, "width", 0., 500.), number(p, "length", 0., 500.), value(p, "round", false),
            value(p, "flat", false),      value(p, "peg", false)};
        if (pin.width <= 0 || pin.length <= 0 || pin.peg != pin.number.isEmpty() || seat.pins.size() >= 5000)
            refuse("Check the pin numbers, count and sizes.");
        seat.pins.append(pin);
    });
    each(data, "shadow", [&](const json& p) { seat.shadow.append(vector(p)); });
    each(data, "under", [&](const json& p) { seat.under.append(vector(p)); });
    if (seat.pins.size() < 2 || seat.shadow.size() < 3)
        refuse("The body needs two pins and an outline.");
    return seat;
}
} // namespace bl::board
