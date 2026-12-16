#pragma once

#include "doc/PartModel.h"
#include "kernel/Features.h"

#include <map>

namespace bl::doc {

// A local copy keeps offsets and closing lines out of the sketch and its constraints.
// Only the original curve IDs and the roles they play survive in the solid's names.
class ThinProfile {
public:
    bool prepare(const sketch::Sketch& source, const ThinParams& thin, sketch::Id axis, QString* error);
    void nameFaces(kernel::NamedShape& tool, const std::string& key, const std::string& sketchKey) const;
    bool capExtrude(kernel::NamedShape& tool, const gp_Ax3& plane, const gp_Dir& normal, double length,
                    const TopoDS_Face& limit, const std::string& key, QString* error) const;
    bool capRevolve(kernel::NamedShape& tool, const gp_Ax3& plane, const gp_Ax1& axis, double angle,
                    const std::string& key, QString* error) const;

    sketch::Sketch drawing;
    sketch::Contours contours;
    std::vector<int> regions;

private:
    std::map<sketch::Id, std::string> m_roles;
    std::vector<int> m_cores;
    double m_thickness = 0.0;
};

} // namespace bl::doc
