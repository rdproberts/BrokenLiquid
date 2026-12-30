#pragma once

#include "doc/Route.h"
#include "python/Api.h"

namespace bl::python {

inline route::CutOptions cutOptions(route::CutOptions o, const py::kwargs& args, const Units& units) {
    for (auto [key, value] : args) {
        const auto field = py::cast<std::string>(key);
        if (field == "moving") {
            if (value.is_none())
                o.moving.reset();
            else if (py::isinstance<py::bool_>(value))
                o.moving = py::cast<bool>(value);
            else
                throw Error("Give moving as True, False or None.");
            continue;
        }
        auto* p = field == "start"   ? &o.start
                  : field == "end"   ? &o.end
                  : field == "slack" ? &o.slack
                  : field == "step"  ? &o.step
                                     : nullptr;
        if (!p)
            throw Error("Use start, end, slack, step or moving.");
        if (value.is_none())
            p->reset();
        else if (field != "slack")
            *p = lengthOf(value, units);
        else if (py::isinstance<py::float_>(value) || py::isinstance<py::int_>(value))
            *p = py::cast<double>(value);
        else
            throw Error("Give slack as a percentage.");
    }
    try {
        route::Cut{}.apply(o);
    } catch (const std::invalid_argument& e) {
        throw Error(e.what());
    }
    return o;
}

inline doc::RouteDefaults defaultsOf(const PyPart& part) {
    auto d = part.part().model().routeDefaults;
    return d ? *d : doc::RouteDefaults{};
}

inline void useCuts(const PyPart& p, const doc::RouteDefaults& d) {
    try {
        doc::setRouteCuts(p.part(), d);
    } catch (const std::invalid_argument& e) {
        throw Error(e.what());
    }
}
} // namespace bl::python
