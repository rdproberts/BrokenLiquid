// Compiled both into the native tests and into a small Node test executable.
#include "Model.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace bl::web {

void checkGeometry() {
    const auto require = [](bool ok, const char* what) {
        if (!ok) {
            throw std::runtime_error(what);
        }
    };
    Model m;
    m.units.system = UnitSystem::Centimetre;
    const auto box = BRepPrimAPI_MakeBox(20, 30, 40).Shape();
    m.bodies.push_back({box, {}, {}});
    m.nodes.push_back({"Block", -1, 0, {}});
    auto loaded = decode(encode(m));
    const auto shape = loaded.placed(0);
    require(std::abs(kernel::describe(shape).volume - 24000) < 1e-5, "Round trip volume");
    TopoDS_Shape bottom, top, side;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = it.Current();
        const auto info = kernel::describe(face);
        if (std::abs(info.axis->Direction().Z()) < 0.5) {
            side = face;
        } else if (info.axis->Location().Z() > 20) {
            top = face;
        } else {
            bottom = face;
        }
    }
    require(measure(bottom, top, loaded.units).find("4.00 cm") != std::string::npos, "Distance in cm");
    require(measure(top, {}, m.units).find("6.00 cm") != std::string::npos, "Area in square cm");
    require(measure(side, top, m.units).find("90.00") != std::string::npos, "Angle in degrees");
    require(std::abs(sectionPlane(-1, top, 0).Location().Z() - 40) < 1e-6, "Face section");
    const auto profile = section(shape, sectionPlane(2, {}, 15));
    double perimeter = 0;
    for (TopExp_Explorer it(profile, TopAbs_EDGE); it.More(); it.Next()) {
        perimeter += kernel::describe(it.Current()).length;
    }
    require(std::abs(perimeter - 100) < 1e-6, "Section perimeter");
    auto cylinder = BRepPrimAPI_MakeCylinder(5, 10).Shape();
    bool found = false;
    for (TopExp_Explorer it(cylinder, TopAbs_EDGE); it.More(); it.Next()) {
        const auto text = measure(it.Current(), {}, m.units);
        if (text.find("0.50 cm") != std::string::npos && text.find("3.14 cm") != std::string::npos) {
            found = true;
        }
    }
    require(found, "Circle radius and circumference");
}

} // namespace bl::web

#ifdef __EMSCRIPTEN__
int main() {
    try {
        bl::web::checkGeometry();
        std::cout << "WebAssembly geometry checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
