#pragma once

#include "drawing/DrawingModel.h"
#include "route/Flatten.h"

#include <nlohmann/json_fwd.hpp>

namespace bl::drawing {
struct HarnessEdits {
    std::map<std::string, route::flat::Arrangement> branches;
    std::map<std::string, double> rotations;
};

struct HarnessPicture {
    struct Run {
        std::string from, to;
        double length = 0, drawn = 0;
        bool reverse = false; // laid out from to towards from
    };
    struct Node {
        P2 at;
        route::flat::Node::Kind kind;
        std::string identity;
    };
    std::map<std::string, Run> runs;
    std::vector<std::string> trunk;
    std::map<std::string, Node> nodes;
    struct Line {
        std::string name;
        double length; // original length, also for a shortened run
    };
    struct Label {
        P2 at;
        QString text;
    };
    std::vector<Line> lines; // in projection order
    std::vector<Label> labels;
    std::map<std::string, route::flat::Arrangement> angles;
    P2 origin;
    qint64 modified = 0;
    QString warning; // about what the layout had to do without
    // What it was laid out from. A note that moves on the sheet needs no new layout.
    struct Basis {
        std::shared_ptr<const doc::PartModel> part;
        HarnessOptions options;
        int turns = 0;
        double scale = 0, width = 0, height = 0;
        QString unit; // how a length of 1 mm is written
        bool operator==(const Basis&) const = default;
    } basis;
};

struct HarnessDiagram {
    route::flat::Harness graph;
    std::map<std::string, QString> names;
    std::map<std::string, std::string> identities;
    QString warning;
};

HarnessDiagram harnessDiagram(const doc::Feature& route, const doc::PartModel& part,
                              const HarnessOptions& options);
void layHarness(View& view, const DrawingModel& model, const Sheet& sheet, const HarnessDiagram& diagram);
void rebuildHarness(View& view, const DrawingModel& model, const Sheet& sheet);
nlohmann::json pictureJson(const HarnessPicture& picture);
std::shared_ptr<const HarnessPicture> readPicture(const nlohmann::json& data, size_t lines);
} // namespace bl::drawing
