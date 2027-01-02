#pragma once

#include "planar/Triangles.h"

#include <QColor>

#include <functional>
#include <vector>

namespace bl::doc {

// What is etched and printed on the faces of a circuit board: flat shapes a hair above them. They are for looking at. Nothing
// picks, measures or cuts them, and they are never in a file.
struct PrintLayer {
    enum class Kind { Copper, Openings, Print }; // Openings: where the solder mask is left out, and drilled holes it covers
    Kind kind = Kind::Copper;
    QColor color;
    double z = 0.0; // mm, as the board lies
    bool bottom = false;
    planar::Triangles shape;
};

// Worked out when somebody looks for the first time: a drawing, a parts list or a script never does.
class BoardPrint {
public:
    using Make = std::function<std::vector<PrintLayer>()>;
    explicit BoardPrint(Make make) : m_make(std::move(make)) {}
    virtual ~BoardPrint() = default;

    const std::vector<PrintLayer>& layers() const {
        if (m_make) {
            m_layers = m_make();
            m_make = {};
        }
        return m_layers;
    }

private:
    mutable Make m_make;
    mutable std::vector<PrintLayer> m_layers;
};

} // namespace bl::doc
